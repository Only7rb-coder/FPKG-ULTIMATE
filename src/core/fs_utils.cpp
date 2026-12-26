#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include "pkgi/core/win32_compat.hpp"
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#define PKGI_LSTAT ::lstat
#if defined(__PS4__)
#include <sys/statfs.h>
#else
#include <sys/statvfs.h>
#endif
#endif

#if !defined(PKGI_LSTAT)
#define PKGI_LSTAT ::stat
#endif

namespace pkgi {
namespace fs {

namespace {

// Never follow symlinks when measuring or cleaning a cache directory.
bool stat_no_follow(const std::string& path, struct stat& st) {
    return PKGI_LSTAT(path.c_str(), &st) == 0;
}

uint64_t directory_size_bytes_impl(const std::string& dir_path, int depth) {
    if (depth > 16) return 0;
    DIR* d = ::opendir(dir_path.c_str());
    if (!d) return 0;
    uint64_t total = 0;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string full = join_path(dir_path, ent->d_name);
        struct stat st{};
        if (stat_no_follow(full, st)) {
            if (S_ISREG(st.st_mode) && st.st_size > 0) {
                total += static_cast<uint64_t>(st.st_size);
            } else if (S_ISDIR(st.st_mode)) {
                total += directory_size_bytes_impl(full, depth + 1);
            }
        }
    }
    ::closedir(d);
    return total;
}

// Walk up to the nearest existing ancestor so statvfs works on Windows and POSIX
// even when the configured download directory has not been created yet.
std::string nearest_existing_path(std::string path) {
    if (path.empty()) {
#if defined(_WIN32)
        path = ".";
#else
        path = "/";
#endif
    }
    while (!path.empty() && !exists(path)) {
        std::string parent = parent_dir(path);
        if (parent == path) break;
        path = parent;
    }
    return path.empty() ? "." : path;
}

} // namespace

bool mkdir_p(const std::string& dir_path) {
    if (dir_path.empty()) return false;
    std::string cur;
    cur.reserve(dir_path.size());
    std::size_t start = 0;
    if (dir_path[0] == '/') {
        cur = "/";
        start = 1;
    }
#if defined(_WIN32)
    // Handle drive-qualified absolute paths such as "C:/data/pkgi".
    if (dir_path.size() >= 2 && dir_path[1] == ':') {
        cur = dir_path.substr(0, 2);
        start = 2;
        if (dir_path.size() > 2 && (dir_path[2] == '/' || dir_path[2] == '\\')) {
            cur += '/';
            start = 3;
        }
    }
#endif
    while (start <= dir_path.size()) {
        std::size_t slash = dir_path.find('/', start);
        std::string part = (slash == std::string::npos)
                               ? dir_path.substr(start)
                               : dir_path.substr(start, slash - start);
        if (!part.empty()) {
            if (!cur.empty() && cur.back() != '/') cur.push_back('/');
            cur += part;
            struct stat st{};
            if (::stat(cur.c_str(), &st) != 0) {
                if (::mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) {
                    return false;
                }
            } else if (!S_ISDIR(st.st_mode)) {
                return false;
            }
        }
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

bool exists(const std::string& path) {
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0;
}

bool is_regular_file(const std::string& path) {
    struct stat st{};
    return stat_no_follow(path, st) && S_ISREG(st.st_mode);
}

bool is_symlink(const std::string& path) {
#if defined(_WIN32)
    const DWORD attrs = ::GetFileAttributesA(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES &&
           (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    struct stat st{};
    return ::lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
#endif
}

uint64_t file_size(const std::string& path) {
    struct stat st{};
    if (!stat_no_follow(path, st) || !S_ISREG(st.st_mode)) return 0;
    return st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0;
}

bool remove_file(const std::string& path) {
    if (::unlink(path.c_str()) == 0) return true;
    return errno == ENOENT;
}

bool read_file_bytes(const std::string& path, std::string& out_data, uint64_t max_bytes) {
    out_data.clear();
#if defined(_WIN32)
    if (is_symlink(path)) return false; // Reject reparse points best-effort on Windows
    struct stat st{};
    if (!stat_no_follow(path, st) || !S_ISREG(st.st_mode)) return false;
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
#else
    // Open without following symlinks and verify the opened descriptor is a
    // regular file, closing the lstat()/fopen() race window.
    int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return false;
    }
    FILE* fp = ::fdopen(fd, "rb");
    if (!fp) {
        ::close(fd);
        return false;
    }
#endif

    // Do not use st_size as the read length. Some console filesystems report a
    // stale/short size immediately after rename, which can silently truncate
    // JSON caches and make a successful write look corrupt on the next launch.
    char buffer[16 * 1024];
    bool ok = true;
    while (true) {
        const std::size_t n = std::fread(buffer, 1, sizeof(buffer), fp);
        if (n > 0) {
            if (static_cast<uint64_t>(n) > max_bytes - static_cast<uint64_t>(out_data.size())) {
                ok = false;
                break;
            }
            out_data.append(buffer, n);
        }
        if (n < sizeof(buffer)) {
            if (std::ferror(fp)) ok = false;
            break;
        }
    }
    if (std::fclose(fp) != 0) ok = false;
    if (!ok) out_data.clear();
    return ok;
}

bool atomic_write_file(const std::string& path, const void* data, std::size_t len, std::string& out_error) {
    out_error.clear();
    std::string dir = parent_dir(path);
    if (!dir.empty() && !mkdir_p(dir)) {
        out_error = "Failed to create parent directory: " + dir;
        return false;
    }
    // Unique sibling temp file: avoids collisions between concurrent writers
    // and never follows a pre-existing symlink (O_EXCL is atomic).
    static std::atomic<uint64_t> tmp_counter{0};
    std::string tmp_path;
    int fd = -1;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const std::string tmp_name =
            ".pkgi_tmp_" + std::to_string(static_cast<long long>(::getpid())) + "_" +
            std::to_string(tmp_counter.fetch_add(1));
        tmp_path = dir.empty() ? tmp_name : join_path(dir, tmp_name);
        fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL
#if defined(_WIN32)
                                          | _O_BINARY
#else
                                          | O_NOFOLLOW
#endif
                                          , 0644);
        if (fd >= 0) break;
        if (errno != EEXIST) break;
    }
    if (fd < 0) {
        out_error = std::string("Failed to open temp file for write: ") + std::strerror(errno);
        return false;
    }
    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    std::size_t written = 0;
    while (written < len) {
        ssize_t n = ::write(fd, ptr + written, len - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            out_error = std::string("Write error: ") + std::strerror(errno);
            ::close(fd);
            ::unlink(tmp_path.c_str());
            return false;
        }
        if (n == 0) {
            out_error = "Short write while persisting file";
            ::close(fd);
            ::unlink(tmp_path.c_str());
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    if (::fsync(fd) != 0) {
        out_error = std::string("Flush error: ") + std::strerror(errno);
        ::close(fd);
        ::unlink(tmp_path.c_str());
        return false;
    }
    if (::close(fd) != 0) {
        out_error = std::string("Close error: ") + std::strerror(errno);
        ::unlink(tmp_path.c_str());
        return false;
    }
    if (::rename(tmp_path.c_str(), path.c_str()) != 0) {
        out_error = std::string("Atomic rename failed: ") + std::strerror(errno);
        ::unlink(tmp_path.c_str());
        return false;
    }
    return true;
}

bool atomic_write_string(const std::string& path, const std::string& data, std::string& out_error) {
    return atomic_write_file(path, data.data(), data.size(), out_error);
}

uint64_t directory_size_bytes(const std::string& dir_path) {
    return directory_size_bytes_impl(dir_path, 0);
}

std::size_t clear_directory_files(const std::string& dir_path) {
    DIR* d = ::opendir(dir_path.c_str());
    if (!d) return 0;
    std::size_t removed = 0;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string full = join_path(dir_path, ent->d_name);
        struct stat st{};
        if (stat_no_follow(full, st) && S_ISREG(st.st_mode)) {
            if (::unlink(full.c_str()) == 0) {
                ++removed;
            }
        }
    }
    ::closedir(d);
    return removed;
}

std::vector<std::string> list_files(const std::string& dir_path) {
    std::vector<std::string> files;
    DIR* d = ::opendir(dir_path.c_str());
    if (!d) return files;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string full = join_path(dir_path, ent->d_name);
        if (is_regular_file(full)) {
            files.push_back(full);
        }
    }
    ::closedir(d);
    return files;
}

StorageInfo query_storage_info(const std::string& data_root,
                               const std::string& cache_dir,
                               const std::string& download_dir) {
    StorageInfo info;
    // The download directory is the filesystem that must hold the largest files.
    const std::string target = nearest_existing_path(
        !download_dir.empty() ? download_dir : (!data_root.empty() ? data_root : "."));
#if defined(__PS4__)
    // OpenOrbis/musl statvfs() can return 0 without filling the buffer, which
    // produces garbage free/available values. fstatfs() on an open descriptor
    // returns real PS4 disk geometry; reject empty or nonsensical results.
    struct statfs st{};
    const int fd = ::open(target.c_str(), O_RDONLY);
    if (fd >= 0) {
        const int rv = ::fstatfs(fd, &st);
        const int saved_errno = errno;
        ::close(fd);
        const uint64_t frag = st.f_bsize ? static_cast<uint64_t>(st.f_bsize) : 0;
        if (rv == 0 && frag > 0 && st.f_blocks > 0) {
            const uint64_t total = static_cast<uint64_t>(st.f_blocks) * frag;
            const uint64_t free_b = static_cast<uint64_t>(st.f_bfree) * frag;
            const uint64_t avail = static_cast<uint64_t>(st.f_bavail) * frag;
            const uint64_t sane_max = 128ULL * 1024ULL * 1024ULL * 1024ULL * 1024ULL; // 128 PiB
            if (total <= sane_max && free_b <= total && avail <= total) {
                info.total_bytes = total;
                info.free_bytes = free_b;
                info.available_bytes = avail;
                info.valid = true;
                if (info.available_bytes == 0 && info.free_bytes > 0) {
                    info.available_bytes = info.free_bytes;
                }
            } else {
                Logger::instance().warn("Storage", "fstatfs returned implausible geometry for " + target);
            }
        } else {
            Logger::instance().warn("Storage", "fstatfs failed (rv=" + std::to_string(rv) +
                                                   ", errno=" + std::to_string(saved_errno) +
                                                   ") for " + target);
        }
    }
#else
    struct statvfs vfs{};
    if (::statvfs(target.c_str(), &vfs) == 0) {
        const uint64_t frag = vfs.f_frsize ? static_cast<uint64_t>(vfs.f_frsize)
                                           : static_cast<uint64_t>(vfs.f_bsize);
        info.valid = true;
        info.total_bytes = static_cast<uint64_t>(vfs.f_blocks) * frag;
        info.free_bytes = static_cast<uint64_t>(vfs.f_bfree) * frag;
        info.available_bytes = static_cast<uint64_t>(vfs.f_bavail) * frag;
        if (info.available_bytes == 0 && info.free_bytes > 0) {
            info.available_bytes = info.free_bytes;
        }
    }
#endif
    if (!cache_dir.empty()) {
        info.cache_bytes = directory_size_bytes(cache_dir);
    }
    if (!download_dir.empty()) {
        info.downloads_bytes = directory_size_bytes(download_dir);
    }
    return info;
}

std::string sanitize_filename(const std::string& raw, const std::string& fallback) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('_');
        }
    }
    // Reject path traversal dots or empty names
    while (!out.empty() && (out.front() == '.' || out.front() == '_')) {
        out.erase(out.begin());
    }
    while (out.find("..") != std::string::npos) {
        auto pos = out.find("..");
        out.replace(pos, 2, "_");
    }
    if (out.size() > 120) {
        out.resize(120);
    }
    if (out.empty()) {
        return fallback;
    }
    return out;
}

std::string join_path(const std::string& base, const std::string& child) {
    if (base.empty()) return child;
    if (child.empty()) return base;
    if (base.back() == '/' || base.back() == '\\') return base + child;
    return base + "/" + child;
}

std::string realpath(const std::string& path) {
    if (path.empty()) return "";
#if defined(_WIN32)
    // Resolve reparse points / symlinks for existing paths so containment
    // checks cannot be bypassed by a junction or directory symlink.
    std::string resolved;
    HANDLE h = ::CreateFileA(path.c_str(), 0,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        char fbuf[4096];
        const DWORD n = ::GetFinalPathNameByHandleA(h, fbuf, sizeof(fbuf), 0U);
        ::CloseHandle(h);
        if (n > 0 && n < sizeof(fbuf)) {
            resolved.assign(fbuf, n);
        }
    }
    if (resolved.empty()) {
        char buf[4096];
        const DWORD n = ::GetFullPathNameA(path.c_str(), sizeof(buf), buf, nullptr);
        if (n == 0 || n >= sizeof(buf)) return "";
        resolved.assign(buf, n);
    }
    // Strip the "\\?\" extended-length prefix (and map UNC form).
    if (resolved.rfind("\\\\?\\UNC\\", 0) == 0) {
        resolved = "//" + resolved.substr(8);
    } else if (resolved.rfind("\\\\?\\", 0) == 0) {
        resolved = resolved.substr(4);
    }
    for (char& c : resolved) {
        if (c == '\\') c = '/';
    }
    while (resolved.size() > 1 && resolved.back() == '/') resolved.pop_back();
    return resolved;
#else
    char* resolved = ::realpath(path.c_str(), nullptr);
    if (!resolved) return "";
    std::string out(resolved);
    std::free(resolved);
    return out;
#endif
}

std::string parent_dir(const std::string& path) {
    std::size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return "";
    if (pos == 0) return path.substr(0, 1);
#if defined(_WIN32)
    if (pos == 2 && path[1] == ':') return path.substr(0, 3); // "C:\"
#endif
    return path.substr(0, pos);
}

std::string default_data_root() {
#if defined(__PS4__)
    return "/data/pkgi_ultimate";
#elif defined(_WIN32)
    const char* env = std::getenv("PKGI_DATA_DIR");
    if (env && env[0] != '\0') return env;
    const char* local = std::getenv("LOCALAPPDATA");
    if (local && local[0] != '\0') return std::string(local) + "\\pkgi_ultimate";
    return "pkgi_ultimate_data";
#else
    const char* env = std::getenv("PKGI_DATA_DIR");
    if (env && env[0] != '\0') return env;
    const char* home = std::getenv("HOME");
    if (home && home[0] != '\0') return std::string(home) + "/.pkgi_ultimate";
    return "/tmp/pkgi_ultimate";
#endif
}

std::string default_asset_root() {
#if defined(__PS4__)
    (void)exists;
    return "/app0/assets";
#else
    const char* env = std::getenv("PKGI_ASSET_DIR");
    if (env && env[0] != '\0') return env;
#if defined(PKGI_DEFAULT_ASSET_DIR)
    if (exists(std::string(PKGI_DEFAULT_ASSET_DIR) + "/fonts/ui_regular.ttf")) {
        return PKGI_DEFAULT_ASSET_DIR;
    }
#endif
    const char* candidates[] = {"assets", "../assets", "../../assets", "."};
    for (const char* c : candidates) {
        if (exists(std::string(c) + "/fonts/ui_regular.ttf")) return c;
    }
    return "assets";
#endif
}

} // namespace fs
} // namespace pkgi
