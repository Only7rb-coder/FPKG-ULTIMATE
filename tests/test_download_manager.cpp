#include "test_harness.hpp"

#include "pkgi/core/crypto.hpp"
#include "pkgi/core/fs_utils.hpp"
#include "pkgi/download/download_manager.hpp"
#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/local_database.hpp"
#include "pkgi/storage/settings_manager.hpp"

#include "test_platform.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace pkgi;

namespace {

// Embedded HTTP/1.1 test server supporting Range (206), throttled streaming (for pause/resume),
// and simulated first-attempt network drop (for automatic retry recovery).
class DownloadTestServer {
public:
    explicit DownloadTestServer(std::string payload) : payload_(std::move(payload)) {}
    ~DownloadTestServer() { stop(); }

    uint16_t start() {
        test_socket_init();
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        int yes = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

        if (test_socket_bind_listen(listen_fd_, 0) != 0 || test_socket_get_port(listen_fd_, port_) != 0) {
            test_socket_close(listen_fd_);
            listen_fd_ = kInvalidTestSocket;
            return 0;
        }
        ::listen(listen_fd_, 16);

        running_.store(true);
        accept_thread_ = std::thread([this]() { accept_loop(); });
        return port_;
    }

    void stop() {
        if (!running_.exchange(false)) return;
        if (listen_fd_ != kInvalidTestSocket) {
            ::shutdown(listen_fd_, 2 /* SD_BOTH / SHUT_RDWR */);
            test_socket_close(listen_fd_);
            listen_fd_ = kInvalidTestSocket;
        }
        if (accept_thread_.joinable()) accept_thread_.join();
        for (auto& t : client_threads_) {
            if (t.joinable()) t.join();
        }
        client_threads_.clear();
        test_socket_shutdown();
    }

    std::atomic<int> range_requests_seen{0};
    std::atomic<int> flaky_attempts{0};

private:
    void accept_loop() {
        while (running_.load()) {
            test_socket_t cfd = ::accept(listen_fd_, nullptr, nullptr);
            if (cfd == kInvalidTestSocket) break;
            client_threads_.emplace_back([this, cfd]() { handle_client(cfd); });
        }
    }

    void handle_client(test_socket_t cfd) {
        char buf[2048];
        long n = test_socket_recv(cfd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) {
            test_socket_close(cfd);
            return;
        }
        buf[n] = '\0';
        std::string req(buf, static_cast<std::size_t>(n));

        bool is_slow = req.find("GET /slow.pkg") != std::string::npos;
        bool is_flaky = req.find("GET /flaky.pkg") != std::string::npos;

        // Parse optional Range: bytes=X-
        std::size_t start_off = 0;
        bool has_range = false;
        auto rpos = req.find("Range: bytes=");
        if (rpos == std::string::npos) rpos = req.find("range: bytes=");
        if (rpos != std::string::npos) {
            start_off = static_cast<std::size_t>(std::strtoull(req.c_str() + rpos + 13, nullptr, 10));
            if (start_off < payload_.size()) {
                has_range = true;
                range_requests_seen.fetch_add(1);
            }
        }

        std::size_t remaining = payload_.size() - start_off;
        std::string hdr;
        if (has_range) {
            hdr = "HTTP/1.1 206 Partial Content\r\n"
                  "Accept-Ranges: bytes\r\n"
                  "Content-Range: bytes " + std::to_string(start_off) + "-" +
                  std::to_string(payload_.size() - 1) + "/" + std::to_string(payload_.size()) + "\r\n"
                  "Content-Length: " + std::to_string(remaining) + "\r\n"
                  "Connection: close\r\n\r\n";
        } else {
            hdr = "HTTP/1.1 200 OK\r\n"
                  "Accept-Ranges: bytes\r\n"
                  "Content-Length: " + std::to_string(payload_.size()) + "\r\n"
                  "Connection: close\r\n\r\n";
        }

        if (test_socket_send(cfd, hdr.data(), hdr.size(), MSG_NOSIGNAL) <= 0) {
            test_socket_close(cfd);
            return;
        }

        // Simulate abrupt mid-stream network drop on first flaky attempt
        if (is_flaky && flaky_attempts.fetch_add(1) == 0) {
            std::size_t partial = std::min<std::size_t>(remaining / 3, 65536);
            (void)test_socket_send(cfd, payload_.data() + start_off, partial, MSG_NOSIGNAL);
            test_socket_close(cfd);
            return;
        }

        std::size_t sent = 0;
        const std::size_t chunk = is_slow ? 8192 : 32768;
        while (sent < remaining && running_.load()) {
            std::size_t to_send = std::min(chunk, remaining - sent);
            long w = test_socket_send(cfd, payload_.data() + start_off + sent, to_send, MSG_NOSIGNAL);
            if (w <= 0) break;
            sent += static_cast<std::size_t>(w);
            if (is_slow) {
                std::this_thread::sleep_for(std::chrono::milliseconds(18));
            }
        }
        test_socket_close(cfd);
    }

    std::string payload_;
    test_socket_t listen_fd_ = kInvalidTestSocket;
    uint16_t port_ = 0;
    std::atomic<bool> running_{false};
    std::thread accept_thread_;
    std::vector<std::thread> client_threads_;
};

bool wait_for_state(DownloadManager& dm, const std::string& id, DownloadState target, int timeout_ms = 8000) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        DownloadTask t;
        if (dm.get_task(id, t) && t.state == target) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return false;
}

} // namespace

PKGI_TEST(download_manager_full_lifecycle_resume_retry_and_sha256) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_dl");

    // Deterministic 256 KB test package payload
    std::string payload(262144, '\0');
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<char>((i * 31 + 17) & 0xFF);
    }
    std::string good_sha = Sha256::hash_string(payload);
    std::string bad_sha = "0000000000000000000000000000000000000000000000000000000000000000";

    DownloadTestServer srv(payload);
    uint16_t port = srv.start();
    std::string base_url = "http://127.0.0.1:" + std::to_string(port);

    SettingsManager settings(tmp_root);
    settings.load();
    LocalDatabase db(tmp_root);
    PKGI_EXPECT(db.init());
    HttpClient http;
    PKGI_EXPECT(http.init());
    DownloadManager dm(db, settings, http);
    dm.start(true);

    // 1. Standard download + SHA-256 verification PASS
    CatalogEntry e1;
    e1.uid = "u1";
    e1.name = "Valid Homebrew PKG";
    e1.content_id = "TEST00001";
    e1.source_url = base_url + "/good.pkg";
    e1.file_size = payload.size();
    e1.integrity_hash = good_sha;
    std::string err;
    std::string id1 = dm.enqueue(e1, err);
    PKGI_EXPECT(!id1.empty());
    PKGI_EXPECT(wait_for_state(dm, id1, DownloadState::Completed));
    DownloadTask t1;
    PKGI_EXPECT(dm.get_task(id1, t1));
    PKGI_EXPECT_EQ(t1.computed_sha256, good_sha);
    PKGI_EXPECT(fs::is_regular_file(t1.dest_path));
    PKGI_EXPECT(!fs::exists(t1.temp_path));

    // 2. SHA-256 Mismatch MUST reject and discard corrupt temp file
    CatalogEntry e2 = e1;
    e2.uid = "u2";
    e2.name = "Corrupt Hash PKG";
    e2.source_url = base_url + "/corrupt.pkg";
    e2.integrity_hash = bad_sha;
    std::string id2 = dm.enqueue(e2, err);
    PKGI_EXPECT(!id2.empty());
    PKGI_EXPECT(wait_for_state(dm, id2, DownloadState::Failed));
    DownloadTask t2;
    PKGI_EXPECT(dm.get_task(id2, t2));
    PKGI_EXPECT(!fs::exists(t2.dest_path));
    PKGI_EXPECT(!fs::exists(t2.temp_path));

    // 3. Network interruption mid-transfer -> automatic retry + HTTP 206 resume -> Completed!
    CatalogEntry e3 = e1;
    e3.uid = "u3";
    e3.name = "Flaky Network PKG";
    e3.source_url = base_url + "/flaky.pkg";
    e3.integrity_hash = good_sha;
    std::string id3 = dm.enqueue(e3, err);
    PKGI_EXPECT(!id3.empty());
    PKGI_EXPECT(wait_for_state(dm, id3, DownloadState::Completed, 10000));
    PKGI_EXPECT(srv.flaky_attempts.load() >= 2);
    PKGI_EXPECT(srv.range_requests_seen.load() >= 1);

    // 4. Pause mid-transfer -> Resume via HTTP 206 -> Completed with exact SHA-256!
    CatalogEntry e4 = e1;
    e4.uid = "u4";
    e4.name = "Pause Resume PKG";
    e4.source_url = base_url + "/slow.pkg";
    e4.integrity_hash = good_sha;
    std::string id4 = dm.enqueue(e4, err);
    PKGI_EXPECT(!id4.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    PKGI_EXPECT(dm.pause(id4));
    PKGI_EXPECT(wait_for_state(dm, id4, DownloadState::Paused));
    DownloadTask t4_paused;
    PKGI_EXPECT(dm.get_task(id4, t4_paused));
    PKGI_EXPECT(t4_paused.downloaded_bytes > 0);
    PKGI_EXPECT(t4_paused.downloaded_bytes < payload.size());
    PKGI_EXPECT(dm.resume(id4));
    PKGI_EXPECT(wait_for_state(dm, id4, DownloadState::Completed, 10000));

    // 5. Cancel mid-transfer -> removes .part temp file
    CatalogEntry e5 = e1;
    e5.uid = "u5";
    e5.name = "Cancel Cleanup PKG";
    e5.source_url = base_url + "/slow.pkg?cancel=1";
    std::string id5 = dm.enqueue(e5, err);
    PKGI_EXPECT(!id5.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    PKGI_EXPECT(dm.cancel(id5));
    PKGI_EXPECT(wait_for_state(dm, id5, DownloadState::Cancelled));
    DownloadTask t5;
    PKGI_EXPECT(dm.get_task(id5, t5));
    PKGI_EXPECT(!fs::exists(t5.temp_path));

    // 6. Storage-space pre-check rejects impossible file size (100 PB)
    CatalogEntry e6 = e1;
    e6.uid = "u6";
    e6.name = "Impossible Size PKG";
    e6.source_url = base_url + "/huge.pkg";
    e6.file_size = 100ULL * 1024ULL * 1024ULL * 1024ULL * 1024ULL * 1024ULL;
    err.clear();
    PKGI_EXPECT(dm.enqueue(e6, err).empty());
    PKGI_EXPECT(err.find("Insufficient storage") != std::string::npos);

    dm.stop();
    srv.stop();
    pkgi_test_platform::remove_temp_dir(tmp_root);
}

PKGI_TEST(download_manager_reboot_recovery_to_paused) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_dl_recover");
    pkgi_test_platform::remove_temp_dir(tmp_root);

    SettingsManager settings(tmp_root);
    settings.load();
    LocalDatabase db(tmp_root);
    PKGI_EXPECT(db.init());

    std::string dl_dir = settings.get().download_dir;
    fs::mkdir_p(dl_dir);
    std::string part_path = fs::join_path(dl_dir, "interrupted.pkg.part");
    std::string werr;
    PKGI_EXPECT(fs::atomic_write_string(part_path, std::string(4096, 'Z'), werr));

    // Simulate a task left in Downloading state after sudden PS4 reboot/power loss
    DownloadTask stale;
    stale.task_id = "dl_stale_1";
    stale.entry_uid = "u_stale";
    stale.name = "Interrupted Game PKG";
    stale.source_url = "https://example.org/interrupted.pkg";
    stale.dest_path = fs::join_path(dl_dir, "interrupted.pkg");
    stale.temp_path = part_path;
    stale.total_bytes = 65536;
    stale.downloaded_bytes = 1234; // stale offset before flush
    stale.state = DownloadState::Downloading;
    PKGI_EXPECT(db.save_downloads({stale}));

    HttpClient http;
    PKGI_EXPECT(http.init());
    DownloadManager dm(db, settings, http);
    dm.start(true);

    DownloadTask recovered;
    PKGI_EXPECT(dm.get_task("dl_stale_1", recovered));
    PKGI_EXPECT_EQ(static_cast<int>(recovered.state), static_cast<int>(DownloadState::Paused));
    PKGI_EXPECT_EQ(recovered.downloaded_bytes, static_cast<uint64_t>(4096));

    dm.stop();
    pkgi_test_platform::remove_temp_dir(tmp_root);
}
