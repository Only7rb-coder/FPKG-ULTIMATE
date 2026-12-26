#include "test_harness.hpp"

#include "pkgi/catalog/builtin_sources.hpp"
#include "pkgi/catalog/catalog_manager.hpp"
#include "pkgi/core/fs_utils.hpp"
#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/local_database.hpp"
#include "pkgi/storage/settings_manager.hpp"

#include "test_platform.hpp"

#include <atomic>
#include <cstring>
#include <thread>

using namespace pkgi;

PKGI_TEST(fs_read_file_bytes_reads_full_file_and_enforces_limit) {
    const std::string root = pkgi_test_platform::unique_temp_dir("pkgi_test_fs_read");
    const std::string path = fs::join_path(root, "nested/payload.bin");
    const std::string payload(40 * 1024 + 37, 'x');
    std::string error;
    PKGI_EXPECT(fs::atomic_write_string(path, payload, error));

    std::string loaded;
    PKGI_EXPECT(fs::read_file_bytes(path, loaded, payload.size()));
    PKGI_EXPECT_EQ(loaded, payload);
    PKGI_EXPECT(!fs::read_file_bytes(path, loaded, payload.size() - 1));
    PKGI_EXPECT(loaded.empty());

    pkgi_test_platform::remove_temp_dir(root);
}

namespace {

class TinyCatalogServer {
public:
    TinyCatalogServer() = default;
    ~TinyCatalogServer() { stop(); }

    uint16_t start(const std::string& initial_body) {
        body_ = initial_body;
        test_socket_init();
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        int yes = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

        if (test_socket_bind_listen(listen_fd_, 0) != 0 || test_socket_get_port(listen_fd_, port_) != 0) {
            test_socket_close(listen_fd_);
            listen_fd_ = kInvalidTestSocket;
            return 0;
        }
        ::listen(listen_fd_, 8);

        running_.store(true);
        th_ = std::thread([this]() { serve(); });
        return port_;
    }

    void set_body(const std::string& b) {
        std::lock_guard<std::mutex> lk(mu_);
        body_ = b;
    }

    void stop() {
        if (!running_.exchange(false)) return;
        if (listen_fd_ != kInvalidTestSocket) {
            ::shutdown(listen_fd_, 2 /* SD_BOTH / SHUT_RDWR */);
            test_socket_close(listen_fd_);
            listen_fd_ = kInvalidTestSocket;
        }
        if (th_.joinable()) th_.join();
        test_socket_shutdown();
    }

private:
    void serve() {
        while (running_.load()) {
            test_socket_t cfd = ::accept(listen_fd_, nullptr, nullptr);
            if (cfd == kInvalidTestSocket) break;
            char req[1024];
            long r = test_socket_recv(cfd, req, sizeof(req) - 1, 0);
            (void)r;
            std::string b;
            {
                std::lock_guard<std::mutex> lk(mu_);
                b = body_;
            }
            std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                               std::to_string(b.size()) + "\r\nConnection: close\r\n\r\n" + b;
            long w = test_socket_send(cfd, resp.data(), resp.size(), 0);
            (void)w;
            test_socket_close(cfd);
        }
    }

    test_socket_t listen_fd_ = kInvalidTestSocket;
    uint16_t port_ = 0;
    std::atomic<bool> running_{false};
    std::mutex mu_;
    std::string body_;
    std::thread th_;
};

// Serves /redirect with a 302 whose body must never reach the caller's sink,
// then /final with the real body.
class RedirectBodyServer {
public:
    RedirectBodyServer() = default;
    ~RedirectBodyServer() { stop(); }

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
        ::listen(listen_fd_, 8);
        running_.store(true);
        th_ = std::thread([this]() { serve(); });
        return port_;
    }

    void stop() {
        if (!running_.exchange(false)) return;
        if (listen_fd_ != kInvalidTestSocket) {
            ::shutdown(listen_fd_, 2);
            test_socket_close(listen_fd_);
            listen_fd_ = kInvalidTestSocket;
        }
        if (th_.joinable()) th_.join();
        test_socket_shutdown();
    }

private:
    void serve() {
        while (running_.load()) {
            test_socket_t cfd = ::accept(listen_fd_, nullptr, nullptr);
            if (cfd == kInvalidTestSocket) break;
            char req[1024];
            long r = test_socket_recv(cfd, req, sizeof(req) - 1, 0);
            std::string request = (r > 0) ? std::string(req, static_cast<std::size_t>(r)) : std::string();
            std::string resp;
            if (request.find("GET /redirect") != std::string::npos) {
                const std::string body = "REDIRECT_BODY_MUST_NOT_REACH_SINK";
                resp = "HTTP/1.1 302 Found\r\nLocation: /final\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            } else {
                const std::string body = "FINAL_BODY";
                resp = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) +
                       "\r\nConnection: close\r\n\r\n" + body;
            }
            test_socket_send(cfd, resp.data(), resp.size(), MSG_NOSIGNAL);
            test_socket_close(cfd);
        }
    }

    test_socket_t listen_fd_ = kInvalidTestSocket;
    uint16_t port_ = 0;
    std::atomic<bool> running_{false};
    std::thread th_;
};

} // namespace

PKGI_TEST(http_client_redirect_body_is_not_forwarded_to_sink) {
    RedirectBodyServer srv;
    uint16_t port = srv.start();
    PKGI_EXPECT(port != 0);

    HttpClient http;
    PKGI_EXPECT(http.init());
    HttpRequestConfig cfg;
    cfg.allow_localhost = true;
    std::string received;
    HttpResponse resp = http.get_stream(
        "http://127.0.0.1:" + std::to_string(port) + "/redirect",
        cfg,
        [&](const uint8_t* data, std::size_t len) {
            received.append(reinterpret_cast<const char*>(data), len);
            return true;
        });
    PKGI_EXPECT(resp.ok);
    PKGI_EXPECT_EQ(resp.status_code, 200);
    PKGI_EXPECT_EQ(received, std::string("FINAL_BODY"));
    PKGI_EXPECT(received.find("REDIRECT_BODY") == std::string::npos);

    srv.stop();
}

PKGI_TEST(catalog_first_time_install_and_builtin_sources) {
    auto builtins = get_builtin_catalog_sources();
    PKGI_EXPECT_EQ(builtins.size(), static_cast<std::size_t>(11));
    PKGI_EXPECT_EQ(builtins[0].id, std::string("PS1"));
    PKGI_EXPECT_EQ(builtins[8].id, std::string("homebrew"));
    PKGI_EXPECT_EQ(builtins[8].url,
                   std::string("https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/homebrew.json"));
}

PKGI_TEST(catalog_sync_crash_resistant_cache_and_offline_mode) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_cat");

    const std::string valid_json = R"({
      "DATA": {
        "https://example.org/apollo.pkg": {
          "title_id": "APOL00004",
          "region": "EUR",
          "name": "PS4 Apollo Save Tool",
          "size": 15728640,
          "version": "2.00",
          "release": "17-02-2025",
          "min_fw": "5.05+"
        },
        "https://example.org/itemzflow.pkg": {
          "title_id": "ITEM00001",
          "region": "USA",
          "name": "ItemzFlow Game Manager",
          "size": 27262976,
          "version": "1.06",
          "release": "17-02-2025",
          "min_fw": "9.00+"
        }
      }
    })";

    TinyCatalogServer srv;
    uint16_t port = srv.start(valid_json);
    std::string custom_url = "http://127.0.0.1:" + std::to_string(port) + "/custom_hb.json";

    {
        SettingsManager settings(tmp_root);
        settings.load();
        LocalDatabase db(tmp_root);
        PKGI_EXPECT(db.init());
        HttpClient http;
        PKGI_EXPECT(http.init());
        CatalogManager mgr(db, settings, http);
        mgr.init(true);

        // Add custom source and sync it
        std::string err;
        PKGI_EXPECT(mgr.add_custom_source("Local Test HB", CategoryId::Homebrew, custom_url, err));
        auto srcs = mgr.sources();
        PKGI_EXPECT_EQ(srcs.size(), static_cast<std::size_t>(12));
        std::string custom_id = srcs.back().id;

        PKGI_EXPECT(mgr.sync_source_blocking(custom_id));
        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::Homebrew), static_cast<std::size_t>(2));

        // Search, region filter, and sorting
        FilterOptions f;
        f.search_query = "apollo";
        auto res = mgr.query(CategoryId::Homebrew, f);
        PKGI_EXPECT_EQ(res.size(), static_cast<std::size_t>(1));
        PKGI_EXPECT_EQ(res[0].content_id, std::string("APOL00004"));

        // Favorites & Recently Viewed
        PKGI_EXPECT(mgr.toggle_favorite(res[0].uid));
        mgr.record_viewed(res[0].uid);
        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::Favorites), static_cast<std::size_t>(1));
        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::RecentlyViewed), static_cast<std::size_t>(1));

        // CRITICAL: Server now returns CORRUPT JSON -> working cache MUST NOT be erased!
        srv.set_body("{ invalid corrupt json <<<");
        PKGI_EXPECT(!mgr.sync_source_blocking(custom_id));
        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::Homebrew), static_cast<std::size_t>(2));

        // Stop server completely -> simulate offline restart
        srv.stop();
        PKGI_EXPECT(!mgr.sync_source_blocking(custom_id));
        PKGI_EXPECT(mgr.is_offline_mode());
        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::Homebrew), static_cast<std::size_t>(2));
    }

    // Reopen fresh CatalogManager completely offline -> verify cached JSON + favorites + recently viewed persist!
    {
        SettingsManager settings(tmp_root);
        settings.load();
        LocalDatabase db(tmp_root);
        PKGI_EXPECT(db.init());
        HttpClient http;
        http.init();
        CatalogManager mgr(db, settings, http);
        mgr.init(true);

        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::Homebrew), static_cast<std::size_t>(2));
        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::Favorites), static_cast<std::size_t>(1));
        PKGI_EXPECT_EQ(mgr.category_count(CategoryId::RecentlyViewed), static_cast<std::size_t>(1));

        FilterOptions f;
        f.sort = SortField::SizeDesc;
        auto sorted = mgr.query(CategoryId::Homebrew, f);
        PKGI_EXPECT_EQ(sorted.size(), static_cast<std::size_t>(2));
        PKGI_EXPECT_EQ(sorted[0].content_id, std::string("ITEM00001"));

        // USB / Data JSON bulk source import (accepts valid HTTPS, rejects invalid/duplicate URLs)
        std::string import_file = fs::join_path(tmp_root, "pkgi_sources.json");
        std::string import_json = R"({
          "sources": [
            { "name": "Community Mirror A", "category": "HOMEBREW", "url": "https://example.org/hb_a.json" },
            { "name": "Bad Scheme", "category": "GAMES", "url": "file:///etc/passwd" },
            { "name": "Duplicate Mirror A", "category": "HOMEBREW", "url": "https://example.org/hb_a.json" }
          ]
        })";
        std::string werr;
        PKGI_EXPECT(fs::atomic_write_string(import_file, import_json, werr));
        std::string summary;
        std::size_t imported = mgr.import_sources_from_json_file(import_file, summary);
        PKGI_EXPECT_EQ(imported, static_cast<std::size_t>(1));

        // Also accept the classic CONTENT_URLS object format used by PKGi
        // source lists, importing each category URL as its own custom feed.
        const std::string content_urls_json = R"({
          "CONTENT_URLS": {
            "GAMES": "https://example.org/community_games.json",
            "HOMEBREW": "https://example.org/community_homebrew.json"
          }
        })";
        PKGI_EXPECT(fs::atomic_write_string(import_file, content_urls_json, werr));
        imported = mgr.import_sources_from_json_file(import_file, summary);
        PKGI_EXPECT_EQ(imported, static_cast<std::size_t>(2));
    }

    pkgi_test_platform::remove_temp_dir(tmp_root);
}
