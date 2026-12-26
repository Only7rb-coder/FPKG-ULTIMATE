#include "pkgi/net/http_client.hpp"

#include "pkgi/core/logger.hpp"
#include "pkgi/core/url_validator.hpp"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#if defined(__PS4__)
#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/Ssl.h>
#include <orbis/Sysmodule.h>
#else
#include <curl/curl.h>
#endif

namespace pkgi {

namespace {

std::string extract_http_header_value(const std::string& raw_hdrs, const char* target_lower) {
    std::size_t pos = 0;
    const std::size_t tlen = std::strlen(target_lower);
    while (pos < raw_hdrs.size()) {
        std::size_t eol = raw_hdrs.find('\n', pos);
        if (eol == std::string::npos) eol = raw_hdrs.size();
        std::string line = raw_hdrs.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > tlen + 1 && line[tlen] == ':') {
            bool match = true;
            for (std::size_t i = 0; i < tlen; ++i) {
                if (std::tolower(static_cast<unsigned char>(line[i])) != target_lower[i]) {
                    match = false;
                    break;
                }
            }
            if (match) {
                std::string val = line.substr(tlen + 1);
                while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
                while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.pop_back();
                return val;
            }
        }
        pos = eol + 1;
    }
    return {};
}

std::string resolve_redirect_url(const std::string& current_url,
                                 const std::string& location,
                                 const UrlValidationOptions& opts) {
    if (location.rfind("http://", 0) == 0 || location.rfind("https://", 0) == 0) {
        return location;
    }
    ParsedUrl base;
    if (!UrlValidator::validate(current_url, &base, nullptr, opts)) return {};
    std::string origin = base.scheme + "://" + base.host;
    bool default_port = (base.scheme == "https" && base.port == 443) || (base.scheme == "http" && base.port == 80);
    if (!default_port) origin += ":" + std::to_string(base.port);
    if (location.empty()) return {};
    if (location.front() == '/') {
        return (location.size() > 1 && location[1] == '/') ? std::string() : origin + location;
    }
    return origin + "/" + location;
}

} // namespace

#if defined(__PS4__)

namespace {

int32_t ps4_ssl_callback(int32_t /*libsslCtxId*/,
                         uint32_t verifyErr,
                         void* const /*sslCert*/[],
                         int32_t /*certNum*/,
                         void* userArg) {
    bool verify_tls = userArg ? *static_cast<bool*>(userArg) : true;
    if (!verify_tls) {
        return 0; // Allow user-authorized TLS fallback on legacy PS4 root CA store
    }
    return (verifyErr == 0) ? 0 : -1;
}

void parse_content_range(HttpResponse& resp, const std::string& value) {
    // Content-Range: bytes <start>-<end>/<total|*>
    if (value.rfind("bytes ", 0) != 0) return;
    std::size_t dash = value.find('-', 6);
    if (dash == std::string::npos) return;
    std::size_t slash = value.find('/', dash + 1);
    if (slash == std::string::npos) return;
    auto parse_u64 = [](const std::string& s, uint64_t& out) {
        if (s.empty() || s.size() > 20) return false;
        uint64_t v = 0;
        for (unsigned char c : s) {
            if (!std::isdigit(c)) return false;
            v = v * 10ULL + static_cast<uint64_t>(c - '0');
            if (v > UINT64_MAX / 10ULL) return false;
        }
        out = v;
        return true;
    };
    uint64_t start = 0, end = 0, total = 0;
    if (!parse_u64(value.substr(6, dash - 6), start)) return;
    if (!parse_u64(value.substr(dash + 1, slash - dash - 1), end)) return;
    if (end < start) return;
    resp.has_content_range = true;
    resp.content_range_start = start;
    resp.content_range_end = end;
    if (parse_u64(value.substr(slash + 1), total)) {
        resp.content_range_total = total;
    }
}

std::string fmt_hex_err(const char* prefix, int32_t code) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s (0x%08X)", prefix, static_cast<unsigned int>(code));
    return std::string(buf);
}

} // namespace

HttpClient::HttpClient() = default;

HttpClient::~HttpClient() {
    shutdown();
}

bool HttpClient::init_backend_locked() {
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET) < 0 ||
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL) < 0 ||
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL) < 0 ||
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP) < 0) {
        Logger::instance().error("HTTP", "Failed to load PS4 internal networking sysmodules");
        return false;
    }

    int32_t ret = sceNetInit();
    if (ret < 0) {
        Logger::instance().error("HTTP", fmt_hex_err("sceNetInit failed", ret));
        return false;
    }
    ret = sceNetCtlInit();
    if (ret < 0) {
        Logger::instance().error("HTTP", fmt_hex_err("sceNetCtlInit failed", ret));
        sceNetTerm();
        return false;
    }

    // Generous pools so concurrent downloads + cover artwork + catalog sync never hit ENOMEM on PS4
    ret = sceNetPoolCreate("pkgiNetPool", 2 * 1024 * 1024, 0);
    if (ret < 0) {
        Logger::instance().error("HTTP", fmt_hex_err("sceNetPoolCreate failed", ret));
        sceNetCtlTerm();
        sceNetTerm();
        return false;
    }
    net_mem_id_ = ret;

    ret = sceSslInit(SSL_POOLSIZE * 8);
    if (ret < 0) {
        Logger::instance().error("HTTP", fmt_hex_err("sceSslInit failed", ret));
        shutdown_backend_locked();
        return false;
    }
    ssl_ctx_id_ = ret;

    ret = sceHttpInit(net_mem_id_, ssl_ctx_id_, LIBHTTP_POOLSIZE * 16);
    if (ret < 0) {
        Logger::instance().error("HTTP", fmt_hex_err("sceHttpInit failed", ret));
        shutdown_backend_locked();
        return false;
    }
    http_ctx_id_ = ret;
    Logger::instance().info("HTTP", "PS4 libSceHttp/libSceSsl initialized");
    return true;
}

void HttpClient::shutdown_backend_locked() {
    if (http_ctx_id_ >= 0) {
        sceHttpTerm(http_ctx_id_);
        http_ctx_id_ = -1;
    }
    if (ssl_ctx_id_ >= 0) {
        sceSslTerm();
        ssl_ctx_id_ = -1;
    }
    if (net_mem_id_ >= 0) {
        sceNetPoolDestroy(net_mem_id_);
        net_mem_id_ = -1;
        sceNetCtlTerm();
        sceNetTerm();
    }
}

bool HttpClient::is_network_available() {
    std::lock_guard<std::mutex> lock(lifecycle_mu_);
    if (!initialized_) return false;
    OrbisNetCtlInfo info{};
    if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info) < 0) return false;
    return info.ip_address[0] != '\0' && std::strcmp(info.ip_address, "0.0.0.0") != 0;
}

std::string HttpClient::local_ip_address() {
    std::lock_guard<std::mutex> lock(lifecycle_mu_);
    if (!initialized_) return "Offline";
    OrbisNetCtlInfo info{};
    if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info) < 0 ||
        info.ip_address[0] == '\0' || std::strcmp(info.ip_address, "0.0.0.0") == 0) {
        return "Offline";
    }
    return std::string(info.ip_address);
}

HttpResponse HttpClient::get_stream_impl(const std::string& url,
                                         const HttpRequestConfig& cfg,
                                         const HttpWriteCallback& on_data,
                                         const HttpProgressCallback& on_progress,
                                         const std::atomic<bool>* cancel_flag) {
    HttpResponse resp;

    UrlValidationOptions uopts;
    uopts.allow_localhost = cfg.allow_localhost;
    std::string active_url = url;
    constexpr int kMaxRedirects = 5;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        resp = HttpResponse{};

        if (!UrlValidator::validate(active_url, nullptr, &resp.error, uopts)) {
            resp.error = "Blocked unsafe URL: " + resp.error;
            return resp;
        }

        int32_t tpl = sceHttpCreateTemplate(http_ctx_id_, cfg.user_agent.c_str(), ORBIS_HTTP_VERSION_1_1, 1);
        if (tpl < 0) {
            resp.error = fmt_hex_err("sceHttpCreateTemplate failed", tpl);
            return resp;
        }

        bool verify_flag = cfg.verify_tls;
        const int32_t cb_ret = sceHttpsSetSslCallback(tpl, ps4_ssl_callback, &verify_flag);
        if (cb_ret < 0) {
            resp.error = fmt_hex_err("sceHttpsSetSslCallback failed", cb_ret);
            sceHttpDeleteTemplate(tpl);
            return resp;
        }
        if (!cfg.verify_tls) {
            // Disable strict PS4 CA verification flags when PS4 Compat mode is active
            const int32_t opt_ret = sceHttpsDisableOption(tpl, 0x01U);
            if (opt_ret < 0) {
                Logger::instance().warn("HTTP", fmt_hex_err("sceHttpsDisableOption failed", opt_ret));
            }
        }
        // GitHub release redirects can carry ~5 KiB of response headers; the
        // default PS4 limit is smaller and fails sceHttpSendRequest with
        // 0x80431073 before the status code can even be read.
        using SetHeaderMaxSizeFn = int32_t (*)(int32_t, uint64_t);
        auto set_header_max = reinterpret_cast<SetHeaderMaxSizeFn>(&sceHttpSetResponseHeaderMaxSize);
        const int32_t hdr_ret = set_header_max(tpl, 64ULL * 1024ULL);
        if (hdr_ret < 0) {
            Logger::instance().warn("HTTP", fmt_hex_err("sceHttpSetResponseHeaderMaxSize failed", hdr_ret));
        }

        uint32_t timeout_us = static_cast<uint32_t>(cfg.connect_timeout_sec > 0 ? cfg.connect_timeout_sec : 15) * 1000000U;
        uint32_t recv_us = static_cast<uint32_t>(cfg.transfer_timeout_sec > 0 ? cfg.transfer_timeout_sec : 30) * 1000000U;
        sceHttpSetConnectTimeOut(tpl, timeout_us);
        sceHttpSetResolveTimeOut(tpl, timeout_us);
        sceHttpSetSendTimeOut(tpl, timeout_us);
        // The v0.5.4 OpenOrbis header leaves this imported API unprototyped.
        // Its SceHttp ABI matches the other template timeout setters.
        using SetRecvTimeoutFn = int32_t (*)(int32_t, uint32_t);
        auto set_recv_timeout = reinterpret_cast<SetRecvTimeoutFn>(&sceHttpSetRecvTimeOut);
        int32_t timeout_ret = set_recv_timeout(tpl, recv_us);
        if (timeout_ret < 0) {
            Logger::instance().warn("HTTP", fmt_hex_err("sceHttpSetRecvTimeOut failed", timeout_ret));
        }

        int32_t conn = sceHttpCreateConnectionWithURL(tpl, active_url.c_str(), true);
        if (conn < 0) {
            resp.error = fmt_hex_err("sceHttpCreateConnectionWithURL failed", conn);
            sceHttpDeleteTemplate(tpl);
            return resp;
        }

        int32_t req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_GET, active_url.c_str(), 0);
        if (req < 0) {
            resp.error = fmt_hex_err("sceHttpCreateRequestWithURL failed", req);
            sceHttpDeleteConnection(conn);
            sceHttpDeleteTemplate(tpl);
            return resp;
        }

        if (cfg.resume_from_byte > 0) {
            std::string range_hdr = "bytes=" + std::to_string(cfg.resume_from_byte) + "-";
            sceHttpAddRequestHeader(req, "Range", range_hdr.c_str(), 0);
        }
        if (!cfg.if_none_match.empty()) {
            sceHttpAddRequestHeader(req, "If-None-Match", cfg.if_none_match.c_str(), 0);
        }

        int32_t ret = sceHttpSendRequest(req, nullptr, 0);
        if (ret < 0) {
            int32_t last_errno = 0;
            if (sceHttpGetLastErrno(req, &last_errno) == 0 && last_errno != 0) {
                resp.error = fmt_hex_err("Network error sending HTTP request", ret) +
                             " (errno " + std::to_string(last_errno) + ")";
            } else {
                resp.error = fmt_hex_err("Network error sending HTTP request", ret);
            }
            sceHttpDeleteRequest(req);
            sceHttpDeleteConnection(conn);
            sceHttpDeleteTemplate(tpl);
            return resp;
        }

        int32_t status = 0;
        if (sceHttpGetStatusCode(req, &status) < 0) {
            resp.error = "Failed to read HTTP status code";
            sceHttpDeleteRequest(req);
            sceHttpDeleteConnection(conn);
            sceHttpDeleteTemplate(tpl);
            return resp;
        }
        resp.status_code = status;

        std::string hdrs;
        char* all_hdrs = nullptr;
        size_t hdr_size = 0;
        if (sceHttpGetAllResponseHeaders(req, &all_hdrs, &hdr_size) >= 0 && all_hdrs && hdr_size > 0) {
            hdrs.assign(all_hdrs, hdr_size);
            std::string accept_r = extract_http_header_value(hdrs, "accept-ranges");
            if (accept_r.find("bytes") != std::string::npos || status == 206) {
                resp.accepts_ranges = true;
            }
            resp.etag = extract_http_header_value(hdrs, "etag");
            parse_content_range(resp, extract_http_header_value(hdrs, "content-range"));
        }

        // Safe explicit redirect handling across all PS4 firmwares (re-validates every Location URL)
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
            hop < kMaxRedirects) {
            std::string loc = extract_http_header_value(hdrs, "location");
            sceHttpDeleteRequest(req);
            sceHttpDeleteConnection(conn);
            sceHttpDeleteTemplate(tpl);

            std::string next_url = resolve_redirect_url(active_url, loc, ctx.url_opts);
            if (next_url.empty() || !UrlValidator::validate(next_url, nullptr, &resp.error, uopts)) {
                resp.error = "Blocked unsafe HTTP redirect target";
                return resp;
            }
            active_url = next_url;
            continue;
        }

        int32_t len_type = 0;
        size_t clen = 0;
        if (sceHttpGetResponseContentLength(req, &len_type, &clen) >= 0 &&
            len_type == ORBIS_HTTP_CONTENTLEN_EXIST) {
            resp.content_length = static_cast<uint64_t>(clen);
        }

        if (status == 304) {
            resp.ok = true;
        } else if (status == 200 || status == 206) {
            uint8_t buf[32768];
            uint64_t total_read = 0;
            bool write_ok = true;
            // Watchdog unblocks a stalled sceHttpReadData() promptly when cancel is requested.
            std::atomic<bool> read_done{false};
            std::thread watchdog;
            if (cancel_flag) {
                watchdog = std::thread([&]() {
                    while (!read_done.load(std::memory_order_relaxed)) {
                        if (cancel_flag->load()) {
                            sceHttpAbortRequest(req);
                            return;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                });
            }
            for (;;) {
                if (cancel_flag && cancel_flag->load()) {
                    sceHttpAbortRequest(req);
                    resp.cancelled = true;
                    resp.error = "Transfer cancelled";
                    write_ok = false;
                    break;
                }
                int32_t n = sceHttpReadData(req, buf, sizeof(buf));
                if (n < 0) {
                    if (cancel_flag && cancel_flag->load()) {
                        resp.cancelled = true;
                        resp.error = "Transfer cancelled";
                    } else {
                        resp.error = fmt_hex_err("Network read interrupted", n);
                    }
                    write_ok = false;
                    break;
                }
                if (n == 0) break;
                const uint64_t chunk = static_cast<uint64_t>(n);
                if (cfg.max_response_bytes > 0 &&
                    (total_read > cfg.max_response_bytes ||
                     chunk > cfg.max_response_bytes - total_read)) {
                    resp.error = "Response exceeded maximum allowed size";
                    write_ok = false;
                    break;
                }
                total_read += chunk;
                if (on_data && !on_data(buf, static_cast<std::size_t>(n))) {
                    resp.cancelled = cancel_flag && cancel_flag->load();
                    if (resp.error.empty()) resp.error = "Write sink aborted transfer";
                    write_ok = false;
                    break;
                }
                if (on_progress) {
                    on_progress(total_read, resp.content_length);
                }
            }
            read_done.store(true, std::memory_order_relaxed);
            if (watchdog.joinable()) watchdog.join();
            resp.ok = write_ok;
        } else {
            resp.error = "HTTP error status " + std::to_string(status);
        }

        sceHttpDeleteRequest(req);
        sceHttpDeleteConnection(conn);
        sceHttpDeleteTemplate(tpl);
        return resp;
    }

    resp.error = "Too many HTTP redirects";
    return resp;
}

#else // Host Linux / Windows libcurl backend

namespace {

std::mutex g_curl_init_mu;
int g_curl_users = 0;

struct CurlStreamCtx {
    const HttpWriteCallback* on_data = nullptr;
    const HttpProgressCallback* on_progress = nullptr;
    const std::atomic<bool>* cancel_flag = nullptr;
    uint64_t max_bytes = 0;
    uint64_t downloaded = 0;
    uint64_t content_length = 0;
    int status_code = 0;
    bool accepts_ranges = false;
    bool limit_exceeded = false;
    bool sink_failed = false;
    std::string raw_headers;
    std::string etag;
    std::string range_start;
    std::string range_end;
    std::string range_total;
    UrlValidationOptions url_opts{};
};

std::string trim_header_value(const std::string& v) {
    std::size_t a = 0;
    while (a < v.size() && (v[a] == ' ' || v[a] == '\t')) ++a;
    std::size_t b = v.size();
    while (b > a && (v[b - 1] == '\r' || v[b - 1] == '\n' || v[b - 1] == ' ' || v[b - 1] == '\t')) --b;
    return v.substr(a, b - a);
}

std::size_t curl_header_cb(char* buffer, std::size_t size, std::size_t nitems, void* userdata) {
    std::size_t total = size * nitems;
    auto* ctx = static_cast<CurlStreamCtx*>(userdata);
    std::string line(buffer, total);
    std::string lower;
    lower.reserve(line.size());
    for (unsigned char c : line) lower.push_back(static_cast<char>(std::tolower(c)));

    if (ctx->raw_headers.size() < 65536) {
        ctx->raw_headers += line;
        ctx->raw_headers.push_back('\n');
    }

    // A new HTTP response block (including redirect hops) resets accumulated headers.
    if (lower.rfind("http/", 0) == 0) {
        ctx->accepts_ranges = false;
        ctx->content_length = 0;
        ctx->status_code = 0;
        const std::size_t sp = lower.find(' ');
        if (sp != std::string::npos) {
            ctx->status_code = std::atoi(lower.c_str() + sp + 1);
        }
        ctx->etag.clear();
        ctx->range_start.clear();
        ctx->range_end.clear();
        ctx->range_total.clear();
        return total;
    }

    if (lower.rfind("accept-ranges:", 0) == 0 && lower.find("bytes") != std::string::npos) {
        ctx->accepts_ranges = true;
    } else if (lower.rfind("etag:", 0) == 0) {
        ctx->etag = trim_header_value(line.substr(5));
    } else if (lower.rfind("content-length:", 0) == 0) {
        ctx->content_length = std::strtoull(trim_header_value(line.substr(15)).c_str(), nullptr, 10);
    } else if (lower.rfind("content-range:", 0) == 0) {
        std::string v = trim_header_value(line.substr(14));
        // bytes <start>-<end>/<total>
        auto dash = v.find('-');
        auto slash = v.find('/');
        if (v.rfind("bytes ", 0) == 0 && dash != std::string::npos && slash != std::string::npos &&
            dash > 6 && slash > dash + 1) {
            ctx->range_start = v.substr(6, dash - 6);
            ctx->range_end = v.substr(dash + 1, slash - dash - 1);
            ctx->range_total = v.substr(slash + 1);
        }
    }
    return total;
}

std::size_t curl_write_cb(char* ptr, std::size_t size, std::size_t nmemb, void* userdata) {
    if (nmemb != 0 && size > (static_cast<std::size_t>(-1) / nmemb)) {
        return 0;
    }
    std::size_t bytes = size * nmemb;
    auto* ctx = static_cast<CurlStreamCtx*>(userdata);
    if (ctx->cancel_flag && ctx->cancel_flag->load()) {
        return 0;
    }
    // Never forward redirect or error bodies into the caller's sink.
    if (ctx->status_code != 200 && ctx->status_code != 206) {
        return bytes;
    }
    if (ctx->max_bytes > 0 && (bytes > ctx->max_bytes || ctx->downloaded > ctx->max_bytes - bytes)) {
        ctx->limit_exceeded = true;
        return 0;
    }
    ctx->downloaded += bytes;
    if (ctx->on_data && !(*ctx->on_data)(reinterpret_cast<const uint8_t*>(ptr), bytes)) {
        ctx->sink_failed = true;
        return 0;
    }
    if (ctx->on_progress) {
        (*ctx->on_progress)(ctx->downloaded, ctx->content_length);
    }
    return bytes;
}

int curl_xferinfo_cb(void* clientp, curl_off_t dltotal, curl_off_t /*dlnow*/, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<CurlStreamCtx*>(clientp);
    if (ctx->cancel_flag && ctx->cancel_flag->load()) {
        return 1; // Abort transfer
    }
    if (dltotal > 0 && ctx->content_length == 0) {
        ctx->content_length = static_cast<uint64_t>(dltotal);
    }
    return 0;
}

} // namespace

HttpClient::HttpClient() = default;

HttpClient::~HttpClient() {
    shutdown();
}

bool HttpClient::init_backend_locked() {
    std::lock_guard<std::mutex> lock(g_curl_init_mu);
    if (g_curl_users == 0 && curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        return false;
    }
    ++g_curl_users;
    return true;
}

void HttpClient::shutdown_backend_locked() {
    std::lock_guard<std::mutex> lock(g_curl_init_mu);
    if (--g_curl_users == 0) {
        curl_global_cleanup();
    }
}

bool HttpClient::is_network_available() {
    std::lock_guard<std::mutex> lock(lifecycle_mu_);
    return initialized_;
}

std::string HttpClient::local_ip_address() {
    std::lock_guard<std::mutex> lock(lifecycle_mu_);
    return initialized_ ? "Host Network (Online)" : "Offline";
}

HttpResponse HttpClient::get_stream_impl(const std::string& url,
                                         const HttpRequestConfig& cfg,
                                         const HttpWriteCallback& on_data,
                                         const HttpProgressCallback& on_progress,
                                         const std::atomic<bool>* cancel_flag) {
    HttpResponse resp;

    CurlStreamCtx ctx;
    ctx.on_data = &on_data;
    ctx.on_progress = on_progress ? &on_progress : nullptr;
    ctx.cancel_flag = cancel_flag;
    ctx.max_bytes = cfg.max_response_bytes;
    ctx.url_opts.allow_localhost = cfg.allow_localhost;

    std::string uerr;
    if (!UrlValidator::validate(url, nullptr, &uerr, ctx.url_opts)) {
        resp.error = "Blocked unsafe URL: " + uerr;
        return resp;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.error = "curl_easy_init failed";
        return resp;
    }

    struct curl_slist* headers = nullptr;
    if (!cfg.if_none_match.empty()) {
        std::string h = "If-None-Match: " + cfg.if_none_match;
        headers = curl_slist_append(headers, h.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_USERAGENT, cfg.user_agent.c_str());
    // Redirects are handled explicitly below so every hop is re-validated with UrlValidator.
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, static_cast<long>(cfg.connect_timeout_sec > 0 ? cfg.connect_timeout_sec : 15));
    if (cfg.transfer_timeout_sec > 0) {
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, static_cast<long>(cfg.transfer_timeout_sec));
    }
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, cfg.verify_tls ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, cfg.verify_tls ? 2L : 0L);

    // Restrict initial and redirected transfers to HTTP/HTTPS only. Without this,
    // CURLOPT_FOLLOWLOCATION can be abused to reach file:// or internal endpoints.
#if LIBCURL_VERSION_NUM >= 0x075500 // 7.85.0
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
    if (!cfg.proxy_url.empty()) {
        curl_easy_setopt(curl, CURLOPT_PROXY, cfg.proxy_url.c_str());
    }
    if (cfg.resume_from_byte > 0) {
        curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(cfg.resume_from_byte));
    }
    if (headers) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }

    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curl_header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curl_xferinfo_cb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);

    std::string active_url = url;
    constexpr int kMaxRedirects = 5;
    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        resp = HttpResponse{};
        // Reset per-hop header/progress accumulators.
        ctx.downloaded = 0;
        ctx.content_length = 0;
        ctx.status_code = 0;
        ctx.accepts_ranges = false;
        ctx.limit_exceeded = false;
        ctx.sink_failed = false;
        ctx.etag.clear();
        ctx.range_start.clear();
        ctx.range_end.clear();
        ctx.range_total.clear();
        ctx.raw_headers.clear();
        curl_easy_setopt(curl, CURLOPT_URL, active_url.c_str());

        CURLcode res = curl_easy_perform(curl);

        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        resp.status_code = static_cast<int>(http_code);

        if ((resp.status_code == 301 || resp.status_code == 302 || resp.status_code == 303 ||
             resp.status_code == 307 || resp.status_code == 308) && hop < kMaxRedirects &&
            res == CURLE_OK) {
            // Re-validate every redirect target against the same untrusted-URL policy.
            std::string loc = extract_http_header_value(ctx.raw_headers, "location");
            if (loc.empty()) {
                resp.error = "HTTP redirect missing Location header";
                break;
            }
            std::string next_url = resolve_redirect_url(active_url, loc, ctx.url_opts);
            if (next_url.empty() || !UrlValidator::validate(next_url, nullptr, &resp.error, ctx.url_opts)) {
                resp.error = "Blocked unsafe HTTP redirect target";
                break;
            }
            active_url = next_url;
            continue;
        }

        resp.content_length = ctx.content_length;
        resp.accepts_ranges = ctx.accepts_ranges || (resp.status_code == 206);
        resp.etag = ctx.etag;
        if (!ctx.range_start.empty() && !ctx.range_end.empty()) {
            auto parse_u64 = [](const std::string& s, uint64_t& out) {
                if (s.empty() || s.size() > 20) return false;
                uint64_t v = 0;
                for (unsigned char ch : s) {
                    if (!std::isdigit(ch)) return false;
                    v = v * 10ULL + static_cast<uint64_t>(ch - '0');
                    if (v > UINT64_MAX / 10ULL) return false;
                }
                out = v;
                return true;
            };
            uint64_t s = 0, e = 0, t = 0;
            if (parse_u64(ctx.range_start, s) && parse_u64(ctx.range_end, e) && e >= s) {
                resp.has_content_range = true;
                resp.content_range_start = s;
                resp.content_range_end = e;
                if (parse_u64(ctx.range_total, t)) {
                    resp.content_range_total = t;
                }
            }
        }

        if (cancel_flag && cancel_flag->load()) {
            resp.cancelled = true;
            resp.error = "Transfer cancelled";
        } else if (ctx.limit_exceeded) {
            resp.error = "Response exceeded maximum allowed size";
        } else if (ctx.sink_failed) {
            resp.error = "Write sink error during download";
        } else if (res != CURLE_OK) {
            resp.error = curl_easy_strerror(res);
        } else if (resp.status_code == 200 || resp.status_code == 206 || resp.status_code == 304) {
            resp.ok = true;
        } else {
            resp.error = "HTTP status " + std::to_string(resp.status_code);
        }
        break;
    }
    if (resp.status_code >= 300 && resp.status_code < 400 && resp.error.empty()) {
        resp.error = "Too many HTTP redirects";
    }

    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return resp;
}

#endif // __PS4__

bool HttpClient::init() {
    std::lock_guard<std::mutex> lock(lifecycle_mu_);
    if (initialized_) return true;
    if (shutting_down_) return false;
    if (!init_backend_locked()) return false;
    initialized_ = true;
    return true;
}

void HttpClient::shutdown() {
    std::unique_lock<std::mutex> lock(lifecycle_mu_);
    if (!initialized_) return;
    shutting_down_ = true;
    lifecycle_cv_.wait(lock, [this]() { return active_requests_ == 0; });
    shutdown_backend_locked();
    initialized_ = false;
    shutting_down_ = false;
    lock.unlock();
    lifecycle_cv_.notify_all();
}

bool HttpClient::acquire_request_lease() {
    std::lock_guard<std::mutex> lock(lifecycle_mu_);
    if (shutting_down_) return false;
    if (!initialized_) {
        if (!init_backend_locked()) return false;
        initialized_ = true;
    }
    ++active_requests_;
    return true;
}

void HttpClient::release_request_lease() {
    std::lock_guard<std::mutex> lock(lifecycle_mu_);
    if (--active_requests_ == 0) {
        lifecycle_cv_.notify_all();
    }
}

HttpResponse HttpClient::get_stream(const std::string& url,
                                    const HttpRequestConfig& cfg,
                                    const HttpWriteCallback& on_data,
                                    const HttpProgressCallback& on_progress,
                                    const std::atomic<bool>* cancel_flag) {
    HttpResponse resp;
    if (!acquire_request_lease()) {
        resp.error = "HTTP backend unavailable or shutting down";
        return resp;
    }
    struct Lease {
        HttpClient* self;
        ~Lease() { self->release_request_lease(); }
    } lease{this};
    return get_stream_impl(url, cfg, on_data, on_progress, cancel_flag);
}

HttpResponse HttpClient::get_memory(const std::string& url,
                                    const HttpRequestConfig& cfg,
                                    const std::atomic<bool>* cancel_flag) {
    std::string body;
    HttpResponse resp = get_stream(
        url,
        cfg,
        [&](const uint8_t* data, std::size_t len) {
            body.append(reinterpret_cast<const char*>(data), len);
            return true;
        },
        nullptr,
        cancel_flag);
    if (resp.ok) {
        resp.body = std::move(body);
    }
    return resp;
}

} // namespace pkgi
