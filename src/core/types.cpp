#include "pkgi/core/types.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>

namespace pkgi {

const char* category_display_name(CategoryId cat) {
    switch (cat) {
        case CategoryId::PS1:            return "PS1";
        case CategoryId::PS2:            return "PS2";
        case CategoryId::PSP:            return "PSP";
        case CategoryId::Games:          return "Games";
        case CategoryId::Applications:   return "Applications";
        case CategoryId::Updates:        return "Updates";
        case CategoryId::DLC:            return "DLC";
        case CategoryId::Demos:          return "Demos";
        case CategoryId::Homebrew:       return "Homebrew";
        case CategoryId::Emulators:      return "Emulators";
        case CategoryId::Themes:         return "Themes";
        case CategoryId::Favorites:      return "Favorites";
        case CategoryId::Downloads:      return "Downloads";
        case CategoryId::RecentlyViewed: return "Recently Viewed";
        default:                         return "Unknown";
    }
}

const char* category_key_name(CategoryId cat) {
    switch (cat) {
        case CategoryId::PS1:            return "PS1";
        case CategoryId::PS2:            return "PS2";
        case CategoryId::PSP:            return "PSP";
        case CategoryId::Games:          return "games";
        case CategoryId::Applications:   return "apps";
        case CategoryId::Updates:        return "updates";
        case CategoryId::DLC:            return "DLC";
        case CategoryId::Demos:          return "demos";
        case CategoryId::Homebrew:       return "homebrew";
        case CategoryId::Emulators:      return "emulators";
        case CategoryId::Themes:         return "themes";
        case CategoryId::Favorites:      return "favorites";
        case CategoryId::Downloads:      return "downloads";
        case CategoryId::RecentlyViewed: return "recently_viewed";
        default:                         return "homebrew";
    }
}

CategoryId category_from_key(const std::string& key) {
    std::string k = to_lower_ascii(key);
    if (k == "ps1" || k == "psx")                   return CategoryId::PS1;
    if (k == "ps2")                                 return CategoryId::PS2;
    if (k == "psp")                                 return CategoryId::PSP;
    if (k == "games" || k == "game")                return CategoryId::Games;
    if (k == "apps" || k == "applications" || k == "app") return CategoryId::Applications;
    if (k == "updates" || k == "update" || k == "patch")  return CategoryId::Updates;
    if (k == "dlc" || k == "dlcs" || k == "addon")  return CategoryId::DLC;
    if (k == "demos" || k == "demo")                return CategoryId::Demos;
    if (k == "homebrew" || k == "hb")               return CategoryId::Homebrew;
    if (k == "emulators" || k == "emulator" || k == "emu") return CategoryId::Emulators;
    if (k == "themes" || k == "theme")              return CategoryId::Themes;
    if (k == "favorites")                           return CategoryId::Favorites;
    if (k == "downloads")                           return CategoryId::Downloads;
    if (k == "recently_viewed")                     return CategoryId::RecentlyViewed;
    return CategoryId::Homebrew;
}

bool is_catalog_category(CategoryId cat) {
    return static_cast<uint8_t>(cat) <= static_cast<uint8_t>(CategoryId::Themes);
}

const char* sort_field_name(SortField field) {
    switch (field) {
        case SortField::NameAsc:     return "Name (A-Z)";
        case SortField::NameDesc:    return "Name (Z-A)";
        case SortField::SizeDesc:    return "Size (Largest)";
        case SortField::SizeAsc:     return "Size (Smallest)";
        case SortField::ReleaseDesc: return "Release Date";
        case SortField::TitleIdAsc:  return "Content ID";
        default:                     return "Name (A-Z)";
    }
}

const char* download_state_name(DownloadState state) {
    switch (state) {
        case DownloadState::Queued:      return "Queued";
        case DownloadState::Downloading: return "Downloading";
        case DownloadState::Paused:      return "Paused";
        case DownloadState::Verifying:   return "Verifying";
        case DownloadState::Completed:   return "Completed";
        case DownloadState::Failed:      return "Failed";
        case DownloadState::Cancelled:   return "Cancelled";
        default:                         return "Unknown";
    }
}

const char* sync_status_name(SyncStatus status) {
    switch (status) {
        case SyncStatus::NeverSynced:  return "Not Synced";
        case SyncStatus::Syncing:      return "Syncing...";
        case SyncStatus::SyncedOnline: return "Online";
        case SyncStatus::UsingCache:   return "Cached (Offline)";
        case SyncStatus::Failed:       return "Sync Error";
        default:                       return "Unknown";
    }
}

const char* theme_preset_name(ThemePreset preset) {
    switch (preset) {
        case ThemePreset::MidnightIndigo: return "Midnight Indigo";
        case ThemePreset::ObsidianViolet: return "Obsidian Violet";
        case ThemePreset::AbyssCyan:      return "Abyss Cyan";
        default:                          return "Midnight Indigo";
    }
}

std::string format_bytes(uint64_t bytes) {
    if (bytes == 0) return "Unknown";
    char buf[64];
    constexpr double KB = 1024.0;
    constexpr double MB = KB * 1024.0;
    constexpr double GB = MB * 1024.0;
    if (bytes >= static_cast<uint64_t>(GB)) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / GB);
    } else if (bytes >= static_cast<uint64_t>(MB)) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / MB);
    } else if (bytes >= static_cast<uint64_t>(KB)) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / KB);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

std::string format_speed(double bps) {
    if (bps <= 0.1) return "0 B/s";
    char buf[64];
    constexpr double KB = 1024.0;
    constexpr double MB = KB * 1024.0;
    if (bps >= MB) {
        std::snprintf(buf, sizeof(buf), "%.2f MB/s", bps / MB);
    } else if (bps >= KB) {
        std::snprintf(buf, sizeof(buf), "%.1f KB/s", bps / KB);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f B/s", bps);
    }
    return buf;
}

std::string format_duration(double seconds) {
    if (seconds < 0.0 || seconds > 86400.0 * 30.0) return "--:--";
    uint64_t total = static_cast<uint64_t>(seconds + 0.5);
    uint64_t h = total / 3600;
    uint64_t m = (total % 3600) / 60;
    uint64_t s = total % 60;
    char buf[64];
    if (h > 0) {
        std::snprintf(buf, sizeof(buf), "%lluh %02llum %02llus",
                      static_cast<unsigned long long>(h),
                      static_cast<unsigned long long>(m),
                      static_cast<unsigned long long>(s));
    } else {
        std::snprintf(buf, sizeof(buf), "%02llu:%02llu",
                      static_cast<unsigned long long>(m),
                      static_cast<unsigned long long>(s));
    }
    return buf;
}

std::string format_timestamp(std::time_t ts) {
    if (ts <= 0) return "Never";
    std::tm tm_buf{};
#if defined(_WIN32)
    localtime_s(&tm_buf, &ts);
#else
    localtime_r(&ts, &tm_buf);
#endif
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_buf);
    return buf;
}

std::string to_lower_ascii(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

} // namespace pkgi
