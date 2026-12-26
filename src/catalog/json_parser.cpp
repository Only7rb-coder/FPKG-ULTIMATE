#include "pkgi/catalog/json_parser.hpp"

#include "pkgi/core/crypto.hpp"
#include "pkgi/core/url_validator.hpp"
#include "yyjson.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

namespace pkgi {

namespace {

// Hard ceiling on yyjson's internal allocations relative to the input size,
// preventing a small JSON with deep nesting / many string escapes from exhausting PS4 RAM.
struct BoundedAllocCtx {
    std::size_t used = 0;
    std::size_t limit = 0;
};

void* bounded_malloc(void* user, std::size_t size) {
    auto* ctx = static_cast<BoundedAllocCtx*>(user);
    if (ctx->used > ctx->limit || size > ctx->limit - ctx->used) return nullptr;
    void* p = std::malloc(size);
    if (!p) return nullptr;
    ctx->used += size;
    return p;
}

void* bounded_realloc(void* user, void* ptr, std::size_t old_size, std::size_t size) {
    auto* ctx = static_cast<BoundedAllocCtx*>(user);
    if (old_size > ctx->used) return nullptr;
    const std::size_t base = ctx->used - old_size;
    if (base > ctx->limit || size > ctx->limit - base) return nullptr;
    if (size == 0) {
        std::free(ptr);
        ctx->used = base;
        return nullptr;
    }
    void* p = std::realloc(ptr, size);
    if (!p) return nullptr;
    ctx->used = base + size;
    return p;
}

void bounded_free(void* user, void* ptr) {
    auto* ctx = static_cast<BoundedAllocCtx*>(user);
    (void)ctx;
    std::free(ptr);
}

yyjson_alc make_bounded_allocator(BoundedAllocCtx& ctx, std::size_t input_len) {
    constexpr std::size_t kMaxMultiplier = 12;
    const std::size_t max_size = static_cast<std::size_t>(-1);
    const std::size_t scaled =
        (input_len > max_size / kMaxMultiplier) ? max_size : input_len * kMaxMultiplier;
    ctx.used = 0;
    ctx.limit = std::min<std::size_t>(
        std::max<std::size_t>(1024 * 1024, scaled),
        512ULL * 1024ULL * 1024ULL);
    yyjson_alc alc{bounded_malloc, bounded_realloc, bounded_free, &ctx};
    return alc;
}

std::string get_str_field(yyjson_val* obj, std::initializer_list<const char*> keys, std::size_t max_len = 512) {
    if (!obj || !yyjson_is_obj(obj)) return {};
    for (const char* k : keys) {
        yyjson_val* v = yyjson_obj_get(obj, k);
        if (!v || yyjson_is_null(v)) continue;
        if (yyjson_is_str(v)) {
            const char* s = yyjson_get_str(v);
            if (s) return UrlValidator::sanitize_text(s, max_len);
        } else if (yyjson_is_uint(v)) {
            return std::to_string(yyjson_get_uint(v));
        } else if (yyjson_is_sint(v)) {
            return std::to_string(yyjson_get_sint(v));
        } else if (yyjson_is_real(v)) {
            double d = yyjson_get_real(v);
            if (!std::isfinite(d)) continue;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.2f", d);
            return buf;
        }
    }
    return {};
}

uint64_t parse_u64_decimal(const char* s, std::size_t len) {
    // strtoull() accepts leading '-' and wraps negative values to UINT64_MAX.
    // Parse strictly decimal digits with explicit overflow checking.
    if (!s || len == 0 || len > 20) return 0;
    uint64_t value = 0;
    for (std::size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < '0' || c > '9') return 0;
        uint64_t digit = static_cast<uint64_t>(c - '0');
        if (value > (UINT64_MAX - digit) / 10ULL) return 0;
        value = value * 10ULL + digit;
    }
    return value;
}

uint64_t get_uint_field(yyjson_val* obj, std::initializer_list<const char*> keys) {
    if (!obj || !yyjson_is_obj(obj)) return 0;
    for (const char* k : keys) {
        yyjson_val* v = yyjson_obj_get(obj, k);
        if (!v || yyjson_is_null(v)) continue;
        if (yyjson_is_uint(v)) {
            return yyjson_get_uint(v);
        }
        if (yyjson_is_sint(v)) {
            int64_t sv = yyjson_get_sint(v);
            return sv > 0 ? static_cast<uint64_t>(sv) : 0;
        }
        if (yyjson_is_real(v)) {
            double dv = yyjson_get_real(v);
            if (dv <= 0.0 || !std::isfinite(dv)) return 0;
            // Clamp before conversion: converting out-of-range doubles to uint64_t is UB.
            if (dv >= 18446744073709551616.0) return UINT64_MAX;
            return static_cast<uint64_t>(dv);
        }
        if (yyjson_is_str(v)) {
            return parse_u64_decimal(yyjson_get_str(v), yyjson_get_len(v));
        }
    }
    return 0;
}

std::vector<std::string> get_deps_field(yyjson_val* obj) {
    std::vector<std::string> out;
    if (!obj || !yyjson_is_obj(obj)) return out;
    yyjson_val* v = yyjson_obj_get(obj, "dependencies");
    if (!v) v = yyjson_obj_get(obj, "required_dependencies");
    if (!v || yyjson_is_null(v)) return out;

    if (yyjson_is_arr(v)) {
        std::size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(v, idx, max, item) {
            if (out.size() >= 32) break;
            if (yyjson_is_str(item)) {
                std::string s = UrlValidator::sanitize_text(yyjson_get_str(item), 128);
                if (!s.empty()) out.push_back(std::move(s));
            }
        }
    } else if (yyjson_is_str(v)) {
        std::string raw = UrlValidator::sanitize_text(yyjson_get_str(v), 512);
        std::size_t pos = 0;
        while (pos < raw.size() && out.size() < 32) {
            auto comma = raw.find(',', pos);
            std::string tok = (comma == std::string::npos) ? raw.substr(pos) : raw.substr(pos, comma - pos);
            tok = UrlValidator::sanitize_text(tok, 128);
            if (!tok.empty()) out.push_back(std::move(tok));
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    return out;
}

bool build_entry(yyjson_val* obj,
                 const std::string& key_url,
                 const CatalogParseOptions& opts,
                 CatalogEntry& out,
                 bool& was_invalid_url) {
    was_invalid_url = false;
    if (!obj || !yyjson_is_obj(obj)) {
        return false;
    }

    std::string source_url = !key_url.empty()
                                 ? key_url
                                 : get_str_field(obj, {"source_url", "url", "pkg_url", "download_url"}, 2048);

    // Some upstream catalogs include plain HTTP or non-URL placeholder keys.
    // Require HTTPS for remote packages so PS4 users only see hosts that can
    // actually serve packages with working TLS.
    ParsedUrl parsed_url;
    if (!UrlValidator::validate(source_url, &parsed_url, nullptr, opts.url_opts)) {
        was_invalid_url = true;
        return false;
    }
    if (parsed_url.scheme != "https" && !opts.url_opts.allow_localhost) {
        was_invalid_url = true;
        return false;
    }
    // The upstream FPKGi Hub catalogs still list hundreds of files from the
    // archive.org "ps4-fpkg-collection-english-*" items, which archive.org has
    // darkened (metadata reports is_dark=true; /details/ and /download/ return
    // 404/403). Skip those dead links so the app only lists packages that can
    // actually be downloaded. Working mirrors can be added via Custom JSON.
    {
        const std::string host = to_lower_ascii(parsed_url.host);
        const bool is_archive = host == "archive.org" || host == "www.archive.org";
        if (is_archive &&
            parsed_url.path.find("/download/ps4-fpkg-collection-english-") == 0) {
            was_invalid_url = true;
            return false;
        }
    }

    out.source_url = source_url;
    out.source_id = opts.source_id;
    out.content_id = get_str_field(obj, {"content_id", "title_id", "id"}, 64);
    out.name = get_str_field(obj, {"name", "title"}, 256);
    if (out.name.empty()) {
        if (!out.content_id.empty()) {
            out.name = out.content_id;
        } else {
            out.name = UrlValidator::extract_filename_from_url(source_url, "Untitled Package");
        }
    }

    std::string cat_str = get_str_field(obj, {"category", "type"}, 64);
    if (!cat_str.empty()) {
        out.category = category_from_key(cat_str);
        out.category_key = category_key_name(out.category);
    } else {
        out.category = opts.default_category;
        out.category_key = category_key_name(opts.default_category);
    }

    out.version = get_str_field(obj, {"version", "app_ver", "ver"}, 32);
    if (out.version.empty()) out.version = "1.00";

    out.region = get_str_field(obj, {"region"}, 32);
    if (out.region.empty()) out.region = "N/A";

    out.description = get_str_field(obj, {"description", "desc", "summary"}, 2048);
    out.developer = get_str_field(obj, {"developer", "author", "publisher"}, 128);
    out.release_date = get_str_field(obj, {"release_date", "release", "date"}, 64);
    out.file_size = get_uint_field(obj, {"file_size", "size", "bytes"});

    std::string cover = get_str_field(obj, {"cover_url", "cover", "image_url", "image"}, 2048);
    if (!cover.empty() && UrlValidator::validate(cover, nullptr, nullptr, opts.url_opts)) {
        out.cover_url = std::move(cover);
    }
    std::string icon = get_str_field(obj, {"icon_url", "icon"}, 2048);
    if (!icon.empty() && UrlValidator::validate(icon, nullptr, nullptr, opts.url_opts)) {
        out.icon_url = std::move(icon);
    }
    if (out.icon_url.empty()) {
        out.icon_url = out.cover_url;
    }

    out.compatibility = get_str_field(obj, {"compatibility", "min_fw", "firmware"}, 64);
    out.dependencies = get_deps_field(obj);
    out.install_instructions = get_str_field(obj, {"install_instructions", "instructions", "notes"}, 1024);

    std::string hash = get_str_field(obj, {"integrity_hash", "sha256", "hash"}, 128);
    if (!hash.empty() && Sha256::is_valid_sha256_hex(hash)) {
        out.integrity_hash = to_lower_ascii(hash);
    }

    // Deterministic unique ID
    out.uid = Sha256::hash_string(out.category_key + "|" + out.source_url + "|" + out.content_id).substr(0, 24);

    // Precompute lowercase search text for O(N) substring matching without per-keystroke allocations.
    out.search_blob = to_lower_ascii(
        out.name + " " + out.content_id + " " + out.region + " " +
        out.developer + " " + out.description + " " + out.compatibility + " " + out.version);
    out.name_lower = to_lower_ascii(out.name);

    return true;
}

} // namespace

bool JsonCatalogParser::validate_json_structure(const std::string& json_bytes,
                                                 std::size_t max_bytes,
                                                 std::string* out_error) {
    if (json_bytes.empty()) {
        if (out_error) *out_error = "Catalog JSON payload is empty";
        return false;
    }
    if (json_bytes.size() > max_bytes) {
        if (out_error) *out_error = "Catalog JSON payload exceeds maximum allowed size";
        return false;
    }

    BoundedAllocCtx ctx;
    yyjson_alc alc = make_bounded_allocator(ctx, json_bytes.size());
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(json_bytes.data()), json_bytes.size(),
        YYJSON_READ_BIGNUM_AS_RAW, &alc, &err);
    if (!doc) {
        if (out_error) {
            *out_error = std::string("JSON syntax error at byte ") + std::to_string(err.pos) +
                         ": " + (err.msg ? err.msg : "unknown");
        }
        return false;
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    bool valid = false;
    if (yyjson_is_arr(root)) {
        valid = true;
    } else if (yyjson_is_obj(root)) {
        yyjson_val* data = yyjson_obj_get(root, "DATA");
        if (!data) data = yyjson_obj_get(root, "data");
        if (!data) data = yyjson_obj_get(root, "items");
        if (!data) data = yyjson_obj_get(root, "entries");
        if (!data) data = yyjson_obj_get(root, "packages");
        if (data && (yyjson_is_obj(data) || yyjson_is_arr(data))) {
            valid = true;
        } else if (out_error) {
            *out_error = "JSON root object missing recognized catalog container ('DATA', 'items', 'entries', 'packages')";
        }
    } else if (out_error) {
        *out_error = "JSON root must be an object or array";
    }

    yyjson_doc_free(doc);
    return valid;
}

ParseReport JsonCatalogParser::parse(const std::string& json_bytes, const CatalogParseOptions& opts) {
    ParseReport report;
    if (json_bytes.empty()) {
        report.error_message = "Empty catalog payload";
        return report;
    }
    if (json_bytes.size() > opts.max_payload_bytes) {
        report.error_message = "Catalog payload exceeds size limit (" +
                               std::to_string(opts.max_payload_bytes) + " bytes)";
        return report;
    }

    BoundedAllocCtx ctx;
    yyjson_alc alc = make_bounded_allocator(ctx, json_bytes.size());
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(
        const_cast<char*>(json_bytes.data()), json_bytes.size(),
        YYJSON_READ_BIGNUM_AS_RAW, &alc, &err);
    if (!doc) {
        report.error_message = std::string("Invalid JSON at offset ") + std::to_string(err.pos) +
                               ": " + (err.msg ? err.msg : "parse failure");
        return report;
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    yyjson_val* container = nullptr;
    bool container_is_url_map = false;

    if (yyjson_is_arr(root)) {
        container = root;
    } else if (yyjson_is_obj(root)) {
        container = yyjson_obj_get(root, "DATA");
        if (!container) container = yyjson_obj_get(root, "data");
        if (container && yyjson_is_obj(container)) {
            container_is_url_map = true;
        } else if (!container) {
            container = yyjson_obj_get(root, "items");
            if (!container) container = yyjson_obj_get(root, "entries");
            if (!container) container = yyjson_obj_get(root, "packages");
        }
    }

    if (!container || (!yyjson_is_obj(container) && !yyjson_is_arr(container))) {
        report.error_message = "Catalog JSON missing valid DATA/items container";
        yyjson_doc_free(doc);
        return report;
    }

    std::unordered_set<std::string> seen_urls;
    std::unordered_set<std::string> seen_fingerprints;

    auto process_entry = [&](yyjson_val* val, const std::string& key_url) {
        report.total_raw_items++;
        CatalogEntry entry;
        bool invalid_url = false;
        if (!build_entry(val, key_url, opts, entry, invalid_url)) {
            if (invalid_url) {
                report.invalid_url_skipped++;
            } else {
                report.malformed_skipped++;
            }
            return;
        }

        // Duplicate detection: exact URL match OR identical (content_id + name + version + size)
        std::string url_key = entry.source_url;
        if (!seen_urls.insert(url_key).second) {
            report.duplicates_skipped++;
            return;
        }
        if (!entry.content_id.empty()) {
            std::string fp = to_lower_ascii(entry.content_id + "|" + entry.name + "|" + entry.version) +
                             "|" + std::to_string(entry.file_size);
            if (!seen_fingerprints.insert(fp).second) {
                report.duplicates_skipped++;
                return;
            }
        }

        report.entries.push_back(std::move(entry));
        report.accepted_items++;
    };

    if (container_is_url_map || yyjson_is_obj(container)) {
        std::size_t count = yyjson_obj_size(container);
        report.entries.reserve(std::min<std::size_t>(count, 65536));
        seen_urls.reserve(std::min<std::size_t>(count, 65536));
        std::size_t idx = 0, max = 0;
        yyjson_val* key = nullptr;
        yyjson_val* val = nullptr;
        yyjson_obj_foreach(container, idx, max, key, val) {
            const char* kstr = yyjson_get_str(key);
            process_entry(val, kstr ? std::string(kstr) : std::string());
        }
    } else {
        std::size_t count = yyjson_arr_size(container);
        report.entries.reserve(std::min<std::size_t>(count, 65536));
        seen_urls.reserve(std::min<std::size_t>(count, 65536));
        std::size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(container, idx, max, item) {
            process_entry(item, std::string());
        }
    }

    yyjson_doc_free(doc);
    report.ok = true;
    return report;
}

} // namespace pkgi
