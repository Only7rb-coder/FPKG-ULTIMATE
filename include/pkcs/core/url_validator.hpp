#pragma once

#include <string>
#include <cstdint>

namespace pkgi {

class UrlValidator {
public:
    static bool validate(const std::string& url, std::string* host = nullptr, std::string* err = nullptr);
    static bool validate_url(const std::string& url);
    static std::string extract_host(const std::string& url);
    static uint16_t extract_port(const std::string& url);
    static std::string normalize_url(const std::string& url);
    static bool is_localhost_safe(const std::string& host, bool allow_localhost = false);
};

} // namespace pkgi