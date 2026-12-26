#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace pkgi {

struct HttpRequestConfig {
    int connect_timeout_sec = 15;
    int transfer_timeout_sec = 30;
    bool verify_tls = true;
    bool allow_localhost = false;      // Only enable for explicitly authorized local test servers
    uint64_t resume_from_byte = 0;
    uint64_t max_response_bytes = 64ULL * 1024ULL * 1024ULL;
    std::string if_none_match;
    std::string proxy_url;
    std::string user_agent = "PKGi+Ultimate/1.0 (PlayStation 4; OpenOrbis)";
};

struct HttpResponse {
    bool ok = false;
    bool cancelled = false;
    int status_code = 0;
    uint64_t content_length = 0;
    bool accepts_ranges = false;
    bool has_content_range = false;
    uint64_t content_range_start = 0;
    uint64_t content_range_end = 0;
    uint64_t content_range_total = 0;
    std::string etag;
    std::string body;
    std::string error;
};

using HttpWriteCallback = std::function<bool(const uint8_t* data, std::size_t len)>;
using HttpProgressCallback = std::function<void(uint64_t downloaded_this_req, uint64_t total_expected)>;

class HttpClient {
public:
    HttpClient();
    ~HttpClient();

    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    bool init();
    void shutdown();

    // Fetch full response into memory (used for JSON catalogs and thumbnails).
    HttpResponse get_memory(const std::string& url,
                            const HttpRequestConfig& cfg,
                            const std::atomic<bool>* cancel_flag = nullptr);

    // Stream response chunks to a callback (used by DownloadManager with HTTP Range resume).
    HttpResponse get_stream(const std::string& url,
                            const HttpRequestConfig& cfg,
                            const HttpWriteCallback& on_data,
                            const HttpProgressCallback& on_progress = nullptr,
                            const std::atomic<bool>* cancel_flag = nullptr);

    // Check basic network availability (sceNetCtl on PS4, initialized backend on host).
    bool is_network_available();
    std::string local_ip_address();

private:
    bool acquire_request_lease();
    void release_request_lease();
    bool init_backend_locked();
    void shutdown_backend_locked();
    HttpResponse get_stream_impl(const std::string& url,
                                 const HttpRequestConfig& cfg,
                                 const HttpWriteCallback& on_data,
                                 const HttpProgressCallback& on_progress,
                                 const std::atomic<bool>* cancel_flag);

    // Serializes lifecycle transitions and guards the backend context ids.
    // Transfers hold a request lease (active_requests_) instead of the mutex
    // so concurrent downloads/catalog/image fetches still overlap while
    // shutdown() waits for them to drain before tearing the backend down.
    mutable std::mutex lifecycle_mu_;
    std::condition_variable lifecycle_cv_;
    bool initialized_ = false;
    bool shutting_down_ = false;
    int active_requests_ = 0;
#if defined(__PS4__)
    int32_t net_mem_id_ = -1;
    int32_t ssl_ctx_id_ = -1;
    int32_t http_ctx_id_ = -1;
#endif
};

} // namespace pkgi
