#pragma once

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace pkgi {

enum class CategoryId : uint8_t {
    PS1 = 0,
    PS2,
    PSP,
    Games,
    Applications,
    Updates,
    DLC,
    Demos,
    Homebrew,
    Emulators,
    Themes,
    Favorites,
    Downloads,
    RecentlyViewed,
    COUNT
};

enum class PrimaryScreen : uint8_t {
    Catalog = 0,
    Downloads,
    Plugins,
    Cheats,
    CatalogSync,
    Settings
};

enum class ViewMode : uint8_t {
    Grid = 0,
    List
};

enum class SortField : uint8_t {
    NameAsc = 0,
    NameDesc,
    SizeDesc,
    SizeAsc,
    ReleaseDesc,
    TitleIdAsc
};

enum class DownloadState : uint8_t {
    Queued = 0,
    Downloading,
    Paused,
    Verifying,
    Completed,
    Failed,
    Cancelled
};

enum class SyncStatus : uint8_t {
    NeverSynced = 0,
    Syncing,
    SyncedOnline,
    UsingCache,
    Failed
};

enum class ThemePreset : uint8_t {
    MidnightIndigo = 0,
    ObsidianViolet,
    AbyssCyan
};

struct CatalogEntry {
    // Unique stable identifier (hash of category + source_url + content_id)
    std::string uid;

    // All 16 metadata fields (optional fields handled gracefully)
    std::string name;
    std::string content_id;
    std::string category_key;
    CategoryId category = CategoryId::Homebrew;
    std::string version;
    std::string region;
    std::string description;
    std::string developer;
    std::string release_date;
    uint64_t file_size = 0;
    std::string cover_url;
    std::string icon_url;
    std::string source_url;
    std::string compatibility;       // e.g. min_fw "5.05+"
    std::vector<std::string> dependencies;
    std::string install_instructions;
    std::string integrity_hash;      // SHA-256 hex when available

    // Internal tracking
    std::string source_id;           // CatalogSource.id that provided this entry
    std::string search_blob;         // Precomputed lowercase search text
    std::string name_lower;          // Precomputed lowercase name for allocation-free sorting
};

struct CatalogSource {
    std::string id;                  // Unique key (e.g. "homebrew", "custom_1")
    std::string display_name;        // Display name
    std::string category_key;        // Maps to CategoryId
    CategoryId category = CategoryId::Homebrew;
    std::string url;
    bool builtin = false;
    bool enabled = true;

    // Runtime & persisted sync metadata
    SyncStatus status = SyncStatus::NeverSynced;
    std::time_t last_updated = 0;
    std::size_t item_count = 0;
    std::size_t duplicates_skipped = 0;
    std::size_t malformed_skipped = 0;
    std::string last_error;
    std::string etag;
};

struct ParseReport {
    bool ok = false;
    std::vector<CatalogEntry> entries;
    std::size_t total_raw_items = 0;
    std::size_t accepted_items = 0;
    std::size_t duplicates_skipped = 0;
    std::size_t malformed_skipped = 0;
    std::size_t invalid_url_skipped = 0;
    std::string error_message;
};

struct DownloadTask {
    std::string task_id;
    std::string entry_uid;
    std::string name;
    std::string content_id;
    std::string source_url;
    std::string dest_path;
    std::string temp_path;
    std::string expected_sha256;
    std::string computed_sha256;

    DownloadState state = DownloadState::Queued;
    uint64_t total_bytes = 0;
    uint64_t downloaded_bytes = 0;
    double speed_bps = 0.0;
    double eta_seconds = -1.0;
    bool supports_resume = false;
    int retry_count = 0;
    std::time_t created_at = 0;
    std::time_t completed_at = 0;
    std::string error_message;
};

struct FilterOptions {
    std::string search_query;
    std::string region_filter;       // "" = All, "USA", "EUR", "JPN", "ALL", etc.
    std::string min_fw_filter;       // "" = All, "5.05", "9.00", etc.
    SortField sort = SortField::NameAsc;
};

struct StorageInfo {
    bool valid = false;
    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    uint64_t available_bytes = 0;
    uint64_t cache_bytes = 0;
    uint64_t downloads_bytes = 0;
};

struct AppSettings {
    // Theme
    ThemePreset theme = ThemePreset::MidnightIndigo;
    ViewMode default_view = ViewMode::Grid;
    bool smooth_animations = true;

    // Network
    int connect_timeout_sec = 15;
    int transfer_timeout_sec = 30;
    int max_retries = 3;
    bool verify_tls = true;          // On PS4 older FW root CAs may require user toggle
    std::string proxy_url;

    // Catalog
    bool auto_update_catalogs = true;
    int update_frequency_hours = 12; // 1, 6, 12, 24, 168
    bool auto_sync_on_reconnect = true;
    uint64_t max_catalog_json_mb = 32;

    // Downloads
    std::string download_dir;
    int max_concurrent_downloads = 2;
    bool verify_integrity_hash = true;
    uint64_t min_free_space_mb = 256;

    // Cache
    uint64_t max_image_cache_mb = 128;
    int max_memory_textures = 48;

    // Logging
    bool verbose_debug_logs = false;
};

// Utility helpers
const char* category_display_name(CategoryId cat);
const char* category_key_name(CategoryId cat);
CategoryId category_from_key(const std::string& key);
bool is_catalog_category(CategoryId cat);
const char* sort_field_name(SortField field);
const char* download_state_name(DownloadState state);
const char* sync_status_name(SyncStatus status);
const char* theme_preset_name(ThemePreset preset);

std::string format_bytes(uint64_t bytes);
std::string format_speed(double bps);
std::string format_duration(double seconds);
std::string format_timestamp(std::time_t ts);
std::string to_lower_ascii(const std::string& s);

} // namespace pkgi
