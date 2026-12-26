#include "pkgi/core/zip_extractor.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"

#include "stb_image.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace pkgi {

namespace {

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t crc32_update(uint32_t crc, const uint8_t* data, std::size_t len) {
    static uint32_t table[256];
    static std::once_flag init_flag;
    std::call_once(init_flag, [&]() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
    });
    crc = ~crc;
    for (std::size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFU] ^ (crc >> 8);
    }
    return ~crc;
}

bool is_safe_relative_path(const std::string& rel) {
    if (rel.empty()) return false;
    if (rel.front() == '/' || rel.front() == '\\') return false;
    if (rel.find('\0') != std::string::npos) return false;
    if (rel.find('\\') != std::string::npos) return false;
    // Reject Windows drive-letter prefixes and device names
    if (rel.size() >= 2 && rel[1] == ':') return false;

    std::size_t pos = 0;
    while (pos < rel.size()) {
        std::size_t slash = rel.find('/', pos);
        if (slash == std::string::npos) slash = rel.size();
        std::string comp = rel.substr(pos, slash - pos);
        if (comp == ".." || comp == "." || comp.empty()) return false;
        pos = slash + 1;
    }
    // A trailing slash denotes a directory entry, handled by the caller.
    return true;
}

bool is_within_root(const std::string& root, const std::string& path) {
    if (root.empty() || path.empty()) return false;
    if (root == "/") return path.size() > 1 && path[0] == '/';
    if (path == root) return true;
    return path.size() > root.size() &&
           path.compare(0, root.size(), root) == 0 &&
           path[root.size()] == '/';
}

// Resolve (and create if needed) each component of rel_dir under canonical root,
// rejecting any component whose canonical path escapes the root (e.g. symlink).
bool resolve_dir_within_root(const std::string& root,
                             const std::string& rel_dir,
                             std::string& out_canonical) {
    std::string cur = root;
    std::size_t pos = 0;
    while (pos < rel_dir.size()) {
        std::size_t slash = rel_dir.find('/', pos);
        if (slash == std::string::npos) slash = rel_dir.size();
        const std::string comp = rel_dir.substr(pos, slash - pos);
        pos = slash + 1;
        if (comp.empty()) continue;
        const std::string next = fs::join_path(cur, comp);
        if (!fs::exists(next)) {
            if (!fs::mkdir_p(next)) return false;
        }
        const std::string canon = fs::realpath(next);
        if (canon.empty() || !is_within_root(root, canon)) return false;
        if (fs::is_regular_file(canon)) return false;
        cur = canon;
    }
    out_canonical = cur;
    return true;
}

bool resolve_file_within_root(const std::string& root,
                              const std::string& rel,
                              std::string& out_path) {
    const std::size_t slash = rel.find_last_of('/');
    const std::string rel_dir = (slash == std::string::npos) ? std::string() : rel.substr(0, slash);
    const std::string name = (slash == std::string::npos) ? rel : rel.substr(slash + 1);
    if (name.empty() || name == "." || name == "..") return false;
    std::string parent;
    if (!resolve_dir_within_root(root, rel_dir, parent)) return false;
    out_path = fs::join_path(parent, name);
    if (!is_within_root(root, out_path)) return false;
    // Fail closed if the final target already exists as a symlink/reparse
    // point, directory, or device (is_regular_file is lstat-based on POSIX,
    // while Windows needs an explicit reparse-point check).
    if (fs::is_symlink(out_path)) return false;
    if (fs::exists(out_path) && !fs::is_regular_file(out_path)) return false;
    return true;
}

bool ends_with_ci(const std::string& s, const char* suffix) {
    std::size_t slen = std::strlen(suffix);
    if (s.size() < slen) return false;
    for (std::size_t i = 0; i < slen; ++i) {
        char a = s[s.size() - slen + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

bool bounded_zlib_decode(const uint8_t* input, std::size_t input_size,
                         std::size_t expected_size, std::string& out) {
    // stb_image's *_malloc variant grows its output buffer without any ceiling,
    // allowing a malicious ZIP with a forged 'uncompressed size' field to OOM
    // the process. The *_buffer variant writes at most olen bytes and fails cleanly.
    if (input_size > static_cast<std::size_t>(INT_MAX) ||
        expected_size > static_cast<std::size_t>(INT_MAX)) {
        return false;
    }
    std::vector<char> buf(expected_size > 0 ? expected_size : 1);
    int decoded = stbi_zlib_decode_noheader_buffer(
        buf.data(), static_cast<int>(buf.size()),
        reinterpret_cast<const char*>(input), static_cast<int>(input_size));
    if (decoded < 0 || static_cast<std::size_t>(decoded) != expected_size) {
        return false;
    }
    out.assign(buf.data(), static_cast<std::size_t>(decoded));
    return true;
}

} // namespace

ZipExtractResult ZipExtractor::extract_memory(const uint8_t* data,
                                               std::size_t size,
                                               const std::string& dest_dir,
                                               const ZipExtractOptions& opts) {
    ZipExtractResult res;
    if (!data || size < 22) {
        res.error = "ZIP archive is empty or truncated";
        return res;
    }
    if (dest_dir.empty()) {
        res.error = "Destination directory is empty";
        return res;
    }

    // Locate End of Central Directory (EOCD) signature 0x06054b50 scanning backwards up to 64 KB + 22 bytes.
    std::size_t min_pos = (size > 65557) ? (size - 65557) : 0;
    std::size_t eocd_pos = std::string::npos;
    for (std::size_t i = size - 22;; --i) {
        if (rd32(data + i) == 0x06054b50U) {
            uint16_t comment_len = rd16(data + i + 20);
            if (i + 22 + static_cast<std::size_t>(comment_len) == size) {
                eocd_pos = i;
                break;
            }
        }
        if (i == min_pos) break;
    }
    if (eocd_pos == std::string::npos) {
        res.error = "Invalid ZIP: End of Central Directory signature not found";
        return res;
    }

    uint16_t total_entries = rd16(data + eocd_pos + 10);
    uint32_t cd_size = rd32(data + eocd_pos + 12);
    uint32_t cd_offset = rd32(data + eocd_pos + 16);

    // ZIP64 extended archives use sentinel values; we intentionally do not parse them.
    if (total_entries == 0xFFFF || cd_size == 0xFFFFFFFFU || cd_offset == 0xFFFFFFFFU) {
        res.error = "Unsupported ZIP64 archive";
        return res;
    }
    if (total_entries > opts.max_entries) {
        res.error = "ZIP exceeds max allowed entries (" + std::to_string(total_entries) + ")";
        return res;
    }
    if (static_cast<uint64_t>(cd_offset) + static_cast<uint64_t>(cd_size) > size) {
        res.error = "Invalid ZIP: Central Directory extends past end of file";
        return res;
    }

    if (!fs::mkdir_p(dest_dir)) {
        res.error = "Failed to create destination directory: " + dest_dir;
        return res;
    }
    const std::string canonical_dest = fs::realpath(dest_dir);
    if (canonical_dest.empty()) {
        res.error = "Failed to resolve destination directory: " + dest_dir;
        return res;
    }

    std::size_t pos = cd_offset;
    const std::size_t cd_end = static_cast<std::size_t>(cd_offset) + static_cast<std::size_t>(cd_size);
    for (uint16_t idx = 0; idx < total_entries; ++idx) {
        if (pos + 46 > cd_end || rd32(data + pos) != 0x02014b50U) {
            res.error = "Corrupt ZIP Central Directory header at entry " + std::to_string(idx);
            return res;
        }

        uint16_t flags = rd16(data + pos + 8);
        uint16_t comp_method = rd16(data + pos + 10);
        uint32_t crc_expected = rd32(data + pos + 16);
        uint32_t comp_size = rd32(data + pos + 20);
        uint32_t uncomp_size = rd32(data + pos + 24);
        uint16_t name_len = rd16(data + pos + 28);
        uint16_t extra_len = rd16(data + pos + 30);
        uint16_t comment_len = rd16(data + pos + 32);
        uint32_t local_hdr_off = rd32(data + pos + 42);

        if (pos + 46 + static_cast<std::size_t>(name_len) + extra_len + comment_len > cd_end) {
            res.error = "Truncated ZIP Central Directory entry";
            return res;
        }

        std::string raw_name(reinterpret_cast<const char*>(data + pos + 46), name_len);
        pos += 46 + static_cast<std::size_t>(name_len) + extra_len + comment_len;

        // Reject encrypted entries and ZIP64 sentinel sizes/offsets up front.
        if ((flags & 0x0001U) != 0 || (flags & 0x0040U) != 0) {
            Logger::instance().warn("Zip", "Blocked encrypted ZIP entry: " + raw_name);
            ++res.files_skipped;
            continue;
        }
        if (comp_size == 0xFFFFFFFFU || uncomp_size == 0xFFFFFFFFU || local_hdr_off == 0xFFFFFFFFU) {
            res.error = "Unsupported ZIP64 entry: " + raw_name;
            return res;
        }

        // Normalize strip_prefix
        std::string rel = raw_name;
        if (opts.strip_prefix == "*") {
            std::size_t sl = rel.find('/');
            if (sl != std::string::npos) {
                rel = rel.substr(sl + 1);
            }
        } else if (!opts.strip_prefix.empty() && rel.rfind(opts.strip_prefix, 0) == 0) {
            rel = rel.substr(opts.strip_prefix.size());
        }

        if (rel.empty()) {
            ++res.files_skipped;
            continue;
        }

        // Directory entry
        if (rel.back() == '/') {
            std::string dir_rel = rel.substr(0, rel.size() - 1);
            if (is_safe_relative_path(dir_rel)) {
                std::string canonical_dir;
                if (!resolve_dir_within_root(canonical_dest, dir_rel, canonical_dir)) {
                    Logger::instance().warn("Zip", "Blocked unsafe ZIP directory path: " + raw_name);
                    ++res.files_skipped;
                }
            }
            continue;
        }

        if (!is_safe_relative_path(rel)) {
            Logger::instance().warn("Zip", "Blocked unsafe ZIP entry path: " + raw_name);
            ++res.files_skipped;
            continue;
        }

        if (opts.filter && !opts.filter(rel)) {
            ++res.files_skipped;
            continue;
        }

        const uint64_t remaining_budget = (res.bytes_written <= opts.max_total_bytes)
                                              ? (opts.max_total_bytes - res.bytes_written) : 0;
        if (static_cast<uint64_t>(uncomp_size) > remaining_budget) {
            res.error = "ZIP extraction exceeded safety byte ceiling";
            return res;
        }

        // Read Local File Header
        if (static_cast<uint64_t>(local_hdr_off) + 30 > size ||
            rd32(data + local_hdr_off) != 0x04034b50U) {
            res.error = "Corrupt ZIP Local File Header for " + rel;
            return res;
        }
        uint16_t l_flags = rd16(data + local_hdr_off + 6);
        uint16_t l_name_len = rd16(data + local_hdr_off + 26);
        uint16_t l_extra_len = rd16(data + local_hdr_off + 28);
        uint64_t payload_off = static_cast<uint64_t>(local_hdr_off) + 30 + l_name_len + l_extra_len;
        if (payload_off > size || static_cast<uint64_t>(comp_size) > size - payload_off) {
            res.error = "Truncated ZIP payload for " + rel;
            return res;
        }
        // Central directory and local header names must agree (prevents header confusion).
        if (l_name_len != name_len ||
            std::memcmp(data + local_hdr_off + 30, raw_name.data(), name_len) != 0 ||
            (l_flags & 0x0001U) != 0) {
            res.error = "ZIP local header mismatch for " + rel;
            return res;
        }

        const uint8_t* comp_ptr = data + static_cast<std::size_t>(payload_off);
        // H1: resolve every component under the canonical destination and reject
        // symlink escapes or non-regular pre-existing targets before writing.
        std::string out_path;
        if (!resolve_file_within_root(canonical_dest, rel, out_path)) {
            res.error = "Path traversal detected for ZIP entry: " + rel;
            return res;
        }

        std::string payload;
        std::string werr;
        if (comp_method == 0) {
            // STORE (uncompressed)
            if (comp_size != uncomp_size) {
                res.error = "Invalid STORE entry size for " + rel;
                return res;
            }
            payload.assign(reinterpret_cast<const char*>(comp_ptr), comp_size);
        } else if (comp_method == 8) {
            // Raw DEFLATE (RFC 1951) with a strict output ceiling via stb_image.
            if (!bounded_zlib_decode(comp_ptr, comp_size, uncomp_size, payload)) {
                res.error = "DEFLATE decompression failed or exceeded declared size for " + rel;
                return res;
            }
        } else {
            Logger::instance().warn("Zip", "Unsupported ZIP compression method " +
                                               std::to_string(comp_method) + " for " + rel);
            ++res.files_skipped;
            continue;
        }

        const uint32_t actual_crc = crc32_update(0, reinterpret_cast<const uint8_t*>(payload.data()),
                                                 payload.size());
        if (actual_crc != crc_expected) {
            res.error = "ZIP CRC-32 mismatch for " + rel;
            return res;
        }
        if (!fs::atomic_write_file(out_path, payload.data(), payload.size(), werr)) {
            res.error = "Failed to write " + out_path + ": " + werr;
            return res;
        }
        res.bytes_written += static_cast<uint64_t>(payload.size());

#if !defined(_WIN32)
        if (opts.chmod_prx_777 && ends_with_ci(out_path, ".prx")) {
            ::chmod(out_path.c_str(), 0755);
        }
#else
        (void)opts.chmod_prx_777;
        (void)ends_with_ci;
#endif

        ++res.files_extracted;
        if (opts.on_progress && (res.files_extracted % 16 == 0 || idx + 1 == total_entries)) {
            opts.on_progress(res.files_extracted, total_entries);
        }
    }

    res.ok = true;
    return res;
}

ZipExtractResult ZipExtractor::extract_file(const std::string& zip_path,
                                             const std::string& dest_dir,
                                             const ZipExtractOptions& opts) {
    ZipExtractResult res;
    std::string raw;
    if (!fs::read_file_bytes(zip_path, raw, 128ULL * 1024ULL * 1024ULL)) {
        res.error = "Unable to read ZIP file: " + zip_path;
        return res;
    }
    return extract_memory(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), dest_dir, opts);
}

} // namespace pkgi
