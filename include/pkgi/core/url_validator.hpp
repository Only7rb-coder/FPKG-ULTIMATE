#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace pkgi {

struct UrlValidationOptions {
    bool allow_http = true;
    bool allow_https = true;
    bool allow_localhost = false;
    std::size_t max_length = 2048;
};

struct ParsedUrl {
    std::string scheme;
    std::string host;
    uint16_t port = 0;
    std::string path;
    std::string normalized;
};

class UrlValidator {
public:
    static bool validate(const std::string& url,
                         ParsedUrl* out_parsed = nullptr,
                         std::string* out_error = nullptr,
                         const UrlValidationOptions& opts = {});

    static std::string sanitize_text(const std::string& raw, std::size_t max_len = 512);
    static std::string extract_filename_from_url(const std::string& url, const std::string& fallback = "package.pkg");
};

} // namespace pkgi
