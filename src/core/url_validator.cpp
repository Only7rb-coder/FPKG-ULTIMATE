#include "pkgi/core/url_validator.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/types.hpp"

#include <cctype>
#include <cstdlib>
#include <cstring>

namespace pkgi {

namespace {

bool is_ascii_alnum(unsigned char c) {
    return std::isalnum(c) != 0;
}

bool is_valid_reg_name_char(unsigned char c) {
    // RFC 3986 unreserved + sub-delims used in DNS hostnames (no ':' or brackets).
    return is_ascii_alnum(c) || c == '.' || c == '-' || c == '_' || c == '~' ||
           c == '!' || c == '$' || c == '&' || c == '\'' || c == '(' || c == ')' ||
           c == '*' || c == '+' || c == ',' || c == ';' || c == '=';
}

bool is_valid_ipv6_literal(const std::string& host) {
    if (host.size() < 4 || host.front() != '[' || host.back() != ']') return false;
    std::string inner = host.substr(1, host.size() - 2);
    if (inner.empty() || inner.size() > 45) return false;
    int groups = 0;
    bool double_colon = false;
    std::size_t i = 0;
    if (inner.rfind("::", 0) == 0) {
        double_colon = true;
        i = 2;
    }
    while (i < inner.size()) {
        std::size_t start = i;
        while (i < inner.size() && inner[i] != ':') {
            if (!std::isxdigit(static_cast<unsigned char>(inner[i]))) return false;
            ++i;
        }
        std::size_t len = i - start;
        if (len == 0 || len > 4) return false;
        ++groups;
        if (i == inner.size()) break;
        if (inner[i] == ':') {
            if (i + 1 < inner.size() && inner[i + 1] == ':') {
                if (double_colon) return false;
                double_colon = true;
                i += 2;
            } else {
                ++i; // Single ':' separator between hextets.
                if (i == inner.size()) return false; // Trailing single ':'
            }
        }
    }
    return groups > 0 && (double_colon ? groups < 8 : groups == 8);
}

bool parse_port(const std::string& pstr, uint16_t& out_port) {
    if (pstr.empty() || pstr.size() > 5) return false;
    unsigned long p = 0;
    for (unsigned char c : pstr) {
        if (!std::isdigit(c)) return false;
        p = p * 10UL + static_cast<unsigned long>(c - '0');
        if (p > 65535UL) return false;
    }
    if (p == 0) return false;
    out_port = static_cast<uint16_t>(p);
    return true;
}

bool is_loopback_host(const std::string& host_lower) {
    if (host_lower == "localhost" || host_lower == "localhost." ||
        host_lower == "127.0.0.1" || host_lower == "::1" || host_lower == "[::1]" ||
        host_lower == "0.0.0.0" || host_lower == "[::]" || host_lower == "::") {
        return true;
    }
    // Entire 127.0.0.0/8 loopback block
    if (host_lower.rfind("127.", 0) == 0) {
        std::size_t dots = 0;
        for (char c : host_lower) if (c == '.') ++dots;
        return dots == 3;
    }
    return false;
}

bool contains_case_insensitive(const std::string& haystack, const char* needle) {
    std::size_t nlen = std::strlen(needle);
    if (haystack.size() < nlen) return false;
    for (std::size_t i = 0; i + nlen <= haystack.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < nlen; ++j) {
            if (std::tolower(static_cast<unsigned char>(haystack[i + j])) != needle[j]) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

bool has_traversal_component(const std::string& path) {
    // Check raw path components, including a trailing "/.." or exactly "/.."
    std::size_t pos = 0;
    while (pos < path.size()) {
        std::size_t slash = path.find('/', pos);
        if (slash == std::string::npos) slash = path.size();
        std::string comp = path.substr(pos, slash - pos);
        if (comp == "..") return true;
        // Percent-encoded dots (%2e, %2E) in a path component
        std::string lower = to_lower_ascii(comp);
        if (lower.find("%2e%2e") != std::string::npos ||
            lower.find("%2e.") != std::string::npos ||
            lower.find(".%2e") != std::string::npos) {
            return true;
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return false;
}

} // namespace

bool UrlValidator::validate(const std::string& url,
                            ParsedUrl* out_parsed,
                            std::string* out_error,
                            const UrlValidationOptions& opts) {
    auto fail = [&](const std::string& msg) {
        if (out_error) *out_error = msg;
        return false;
    };

    if (url.empty()) return fail("URL is empty");
    if (url.size() > opts.max_length) return fail("URL exceeds maximum length");

    // Reject control characters, whitespace, quotes, angle brackets, backticks,
    // backslashes, and any non-ASCII byte (URLs must be ASCII / percent-encoded).
    for (unsigned char c : url) {
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>' || c == '`' || c == '\\') {
            return fail("URL contains illegal control or unsafe character");
        }
    }

    auto scheme_pos = url.find("://");
    if (scheme_pos == std::string::npos || scheme_pos == 0) {
        return fail("URL missing scheme separator");
    }

    std::string scheme = to_lower_ascii(url.substr(0, scheme_pos));
    if (scheme == "http") {
        if (!opts.allow_http) return fail("HTTP scheme disabled by policy");
    } else if (scheme == "https") {
        if (!opts.allow_https) return fail("HTTPS scheme disabled by policy");
    } else {
        return fail("Unsupported URL scheme: " + scheme);
    }

    std::size_t auth_start = scheme_pos + 3;
    std::size_t path_start = url.find_first_of("/?#", auth_start);
    std::string authority = (path_start == std::string::npos)
                                ? url.substr(auth_start)
                                : url.substr(auth_start, path_start - auth_start);
    std::string path = (path_start == std::string::npos) ? "/" : url.substr(path_start);

    if (authority.empty()) return fail("URL missing host authority");
    // Disallow embedded credentials user:pass@host in untrusted catalog URLs
    if (authority.find('@') != std::string::npos) {
        return fail("URL must not contain embedded userinfo credentials");
    }

    std::string host;
    uint16_t port = (scheme == "https") ? 443 : 80;

    if (authority.front() == '[') {
        auto close_bracket = authority.find(']');
        if (close_bracket == std::string::npos) return fail("Malformed IPv6 host");
        host = authority.substr(0, close_bracket + 1);
        if (!is_valid_ipv6_literal(host)) return fail("Malformed IPv6 host");
        if (close_bracket + 1 < authority.size()) {
            if (authority[close_bracket + 1] != ':') return fail("Malformed port after IPv6 host");
            if (!parse_port(authority.substr(close_bracket + 2), port)) return fail("Invalid port number");
        }
    } else {
        if (authority.find('[') != std::string::npos || authority.find(']') != std::string::npos) {
            return fail("Malformed host brackets");
        }
        auto colon = authority.rfind(':');
        if (colon != std::string::npos) {
            host = authority.substr(0, colon);
            if (!parse_port(authority.substr(colon + 1), port)) return fail("Invalid port number");
        } else {
            host = authority;
        }
        if (host.empty() || host.size() > 253) return fail("Invalid host length");
        if (host.find(':') != std::string::npos) return fail("Malformed host authority");
        if (host.front() == '.' || host.back() == '.' || host.front() == '-' || host.back() == '-') {
            return fail("Malformed host boundaries");
        }
        if (host.find("..") != std::string::npos) return fail("Host contains consecutive dots");
        for (unsigned char c : host) {
            if (!is_valid_reg_name_char(c)) return fail("Host contains invalid character");
        }
    }

    std::string host_lower = to_lower_ascii(host);
    bool loopback = is_loopback_host(host_lower);
    if (loopback) {
        if (!opts.allow_localhost) {
            return fail("Loopback URL rejected for untrusted catalog");
        }
    } else if (host.front() != '[') {
        // Require a dotted FQDN (or dotted IPv4); single-label hosts are ambiguous on PS4.
        if (host.find('.') == std::string::npos) {
            return fail("Host must be a valid FQDN or IP");
        }
    }

    if (has_traversal_component(path) || contains_case_insensitive(url, "%2e%2e")) {
        return fail("URL path contains traversal sequence");
    }

    if (out_parsed) {
        out_parsed->scheme = scheme;
        out_parsed->host = host_lower;
        out_parsed->port = port;
        out_parsed->path = path;
        out_parsed->normalized = url;
    }
    return true;
}

std::string UrlValidator::sanitize_text(const std::string& raw, std::size_t max_len) {
    std::string out;
    out.reserve(raw.size() < max_len ? raw.size() : max_len);
    for (unsigned char c : raw) {
        if (out.size() >= max_len) break;
        if (c == '\n' || c == '\r' || c == '\t') {
            out.push_back(' ');
        } else if (c >= 0x20 && c != 0x7F) {
            out.push_back(static_cast<char>(c));
        }
    }
    // Trim leading/trailing spaces
    std::size_t first = 0;
    while (first < out.size() && out[first] == ' ') ++first;
    std::size_t last = out.size();
    while (last > first && out[last - 1] == ' ') --last;
    return out.substr(first, last - first);
}

std::string UrlValidator::extract_filename_from_url(const std::string& url, const std::string& fallback) {
    auto q = url.find_first_of("?#");
    std::string clean = (q == std::string::npos) ? url : url.substr(0, q);
    auto slash = clean.find_last_of('/');
    if (slash == std::string::npos || slash + 1 >= clean.size()) {
        return fs::sanitize_filename(fallback, "package.pkg");
    }
    std::string tail = clean.substr(slash + 1);
    // Decode %XX ASCII bytes before sanitizing; ignore invalid sequences.
    std::string decoded;
    decoded.reserve(tail.size());
    for (std::size_t i = 0; i < tail.size(); ++i) {
        if (tail[i] == '%' && i + 2 < tail.size() &&
            std::isxdigit(static_cast<unsigned char>(tail[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(tail[i + 2]))) {
            char hex[3] = {tail[i + 1], tail[i + 2], '\0'};
            unsigned long v = std::strtoul(hex, nullptr, 16);
            if (v >= 0x20 && v < 0x7F) {
                decoded.push_back(static_cast<char>(v));
            }
            i += 2;
        } else {
            decoded.push_back(tail[i]);
        }
    }
    std::string safe = fs::sanitize_filename(decoded, fallback);
    if (safe == "latest" || safe == "download") {
        return fs::sanitize_filename(fallback, "package.pkg");
    }
    return safe;
}

} // namespace pkgi
