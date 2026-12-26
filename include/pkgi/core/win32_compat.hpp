#pragma once

// Thin POSIX compatibility shim for native Windows (MSVC / MinGW) builds.
// Include AFTER standard library headers, only in low-level POSIX I/O translation units.

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <direct.h>
#include <io.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <process.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#if defined(_MSC_VER)
#include <BaseTsd.h>
using ssize_t = SSIZE_T;
#else
using ssize_t = _ssize_t;
#endif

#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif

#define stat _stat64
#define mkdir(path, mode) _mkdir(path)
#define open _open
#define write _write
#define close _close
#define lseek _lseeki64
#define ftruncate(fd, sz) _chsize_s((fd), (sz))
#define unlink _unlink
#define fsync(fd) _commit(fd)
#define getpid _getpid

#ifndef O_CREAT
#define O_CREAT _O_CREAT
#endif
#ifndef O_EXCL
#define O_EXCL _O_EXCL
#endif
#ifndef O_TRUNC
#define O_TRUNC _O_TRUNC
#endif
#ifndef O_WRONLY
#define O_WRONLY _O_WRONLY
#endif
#ifndef O_RDONLY
#define O_RDONLY _O_RDONLY
#endif
#ifndef SEEK_SET
#define SEEK_SET 0
#endif

// POSIX rename() atomically replaces an existing destination; _rename() does not.
#define rename(a, b) pkgi_win32_rename_replace((a), (b))

struct dirent {
    char d_name[260]{};
};

namespace pkgi {
namespace win32_detail {

inline int rename_replace(const char* old_name, const char* new_name) {
    if (::MoveFileExA(old_name, new_name, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
        return 0;
    }
    switch (::GetLastError()) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND: errno = ENOENT; break;
        case ERROR_ACCESS_DENIED:  errno = EACCES; break;
        default:                   errno = EIO; break;
    }
    return -1;
}

inline int localtime_r_impl(const time_t* t, struct tm* out) {
    return (localtime_s(out, t) == 0) ? 0 : -1;
}

struct DirHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    WIN32_FIND_DATAA data{};
    std::string pattern;
    bool first = true;
    dirent entry{};
};

} // namespace win32_detail
} // namespace pkgi

using DIR = pkgi::win32_detail::DirHandle;

struct statvfs {
    unsigned long f_bsize = 4096;
    unsigned long f_frsize = 4096;
    uint64_t f_blocks = 0;
    uint64_t f_bfree = 0;
    uint64_t f_bavail = 0;
};

inline int pkgi_win32_rename_replace(const char* a, const char* b) {
    return pkgi::win32_detail::rename_replace(a, b);
}

inline int statvfs(const char* path, struct statvfs* out) {
    if (!out || !path || !*path) {
        errno = EINVAL;
        return -1;
    }
    std::string root(path);
    if (root.size() >= 2 && root[1] == ':') {
        if (root.size() == 2) root += '\\';
    } else if (root.empty() || (root.back() != '/' && root.back() != '\\')) {
        root += '\\';
    }
    ULARGE_INTEGER free_avail{};
    ULARGE_INTEGER total{};
    ULARGE_INTEGER free_total{};
    DWORD sectors_per_cluster = 0, bytes_per_sector = 0, free_clusters = 0, total_clusters = 0;
    if (::GetDiskFreeSpaceA(root.c_str(), &sectors_per_cluster, &bytes_per_sector,
                            &free_clusters, &total_clusters) == 0) {
        errno = ENOENT;
        return -1;
    }
    if (!::GetDiskFreeSpaceExA(root.c_str(), &free_avail, &total, &free_total)) {
        errno = EIO;
        return -1;
    }
    out->f_bsize = out->f_frsize = bytes_per_sector * sectors_per_cluster;
    out->f_blocks = total.QuadPart / out->f_frsize;
    out->f_bfree = free_total.QuadPart / out->f_frsize;
    out->f_bavail = free_avail.QuadPart / out->f_frsize;
    return 0;
}

inline int localtime_r(const time_t* t, struct tm* out) {
    return pkgi::win32_detail::localtime_r_impl(t, out);
}

inline pkgi::win32_detail::DirHandle* opendir(const char* path) {
    auto* d = new pkgi::win32_detail::DirHandle();
    std::string p(path ? path : "");
    if (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    d->pattern = p + "/*";
    d->handle = ::FindFirstFileA(d->pattern.c_str(), &d->data);
    if (d->handle == INVALID_HANDLE_VALUE) {
        delete d;
        return nullptr;
    }
    d->first = true;
    return d;
}

inline dirent* readdir(pkgi::win32_detail::DirHandle* d) {
    if (!d || d->handle == INVALID_HANDLE_VALUE) return nullptr;
    for (;;) {
        if (d->first) {
            d->first = false;
        } else if (::FindNextFileA(d->handle, &d->data) == 0) {
            return nullptr;
        }
        std::snprintf(d->entry.d_name, sizeof(d->entry.d_name), "%s", d->data.cFileName);
        if (std::strcmp(d->entry.d_name, ".") == 0 ||
            std::strcmp(d->entry.d_name, "..") == 0) {
            continue;
        }
        return &d->entry;
    }
}

inline int closedir(pkgi::win32_detail::DirHandle* d) {
    if (!d) return -1;
    if (d->handle != INVALID_HANDLE_VALUE) ::FindClose(d->handle);
    delete d;
    return 0;
}

#endif // _WIN32
