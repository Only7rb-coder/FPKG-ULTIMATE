#pragma once

#include "pkgi/core/types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pkgi {
namespace fs {

bool mkdir_p(const std::string& dir_path);
bool exists(const std::string& path);
bool is_regular_file(const std::string& path);
bool is_symlink(const std::string& path);
uint64_t file_size(const std::string& path);
bool remove_file(const std::string& path);
bool read_file_bytes(const std::string& path, std::string& out_data, uint64_t max_bytes = 64ULL * 1024ULL * 1024ULL);
bool atomic_write_file(const std::string& path, const void* data, std::size_t len, std::string& out_error);
bool atomic_write_string(const std::string& path, const std::string& data, std::string& out_error);

uint64_t directory_size_bytes(const std::string& dir_path);
std::size_t clear_directory_files(const std::string& dir_path);
std::vector<std::string> list_files(const std::string& dir_path);

StorageInfo query_storage_info(const std::string& data_root,
                               const std::string& cache_dir,
                               const std::string& download_dir);

std::string sanitize_filename(const std::string& raw, const std::string& fallback = "download.bin");
std::string join_path(const std::string& base, const std::string& child);
// Canonicalize an existing path (resolving symlinks, "." and ".."). Returns
// empty string on failure. On Windows, resolves the path lexically if needed.
std::string realpath(const std::string& path);
std::string parent_dir(const std::string& path);
std::string default_data_root();
std::string default_asset_root();

} // namespace fs
} // namespace pkgi
