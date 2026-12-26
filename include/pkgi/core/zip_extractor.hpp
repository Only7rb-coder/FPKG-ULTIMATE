#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace pkgi {

struct ZipExtractOptions {
    // Optional leading folder prefix to strip (e.g. "GoldHEN_Cheat_Repository-main/").
    // If "*", automatically strips the single top-level directory component of each entry.
    std::string strip_prefix;

    // Optional filter: return false to skip extracting a relative path.
    std::function<bool(const std::string& rel_path)> filter;

    // Optional progress callback: (extracted_files, total_entries)
    std::function<void(std::size_t extracted, std::size_t total)> on_progress;

    // Safety limits
    std::size_t max_entries = 16384;
    uint64_t max_total_bytes = 256ULL * 1024ULL * 1024ULL;
    // Legacy toggle; extraction now uses 0755 for .prx files by default.
    bool chmod_prx_777 = false;
};

struct ZipExtractResult {
    bool ok = false;
    std::size_t files_extracted = 0;
    std::size_t files_skipped = 0;
    uint64_t bytes_written = 0;
    std::string error;
};

class ZipExtractor {
public:
    // Extract a ZIP archive from an in-memory buffer into dest_dir.
    static ZipExtractResult extract_memory(const uint8_t* data,
                                           std::size_t size,
                                           const std::string& dest_dir,
                                           const ZipExtractOptions& opts = {});

    // Extract a ZIP archive from disk into dest_dir.
    static ZipExtractResult extract_file(const std::string& zip_path,
                                         const std::string& dest_dir,
                                         const ZipExtractOptions& opts = {});
};

} // namespace pkgi
