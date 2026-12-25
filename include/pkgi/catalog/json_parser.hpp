#pragma once

#include "pkgi/core/types.hpp"
#include "pkgi/core/url_validator.hpp"

#include <cstddef>
#include <string>

namespace pkgi {

struct CatalogParseOptions {
    CategoryId default_category = CategoryId::Homebrew;
    std::string source_id;
    std::size_t max_payload_bytes = 32ULL * 1024ULL * 1024ULL;
    UrlValidationOptions url_opts{};
};

class JsonCatalogParser {
public:
    // Validates and parses untrusted catalog JSON into sanitized CatalogEntry records.
    // Supports both FPKGi {"DATA": {"<url>": {...}}} and extended array schemas.
    static ParseReport parse(const std::string& json_bytes, const CatalogParseOptions& opts);

    // Quick structural validation before writing to local cache.
    static bool validate_json_structure(const std::string& json_bytes,
                                        std::size_t max_bytes,
                                        std::string* out_error = nullptr);
};

} // namespace pkgi
