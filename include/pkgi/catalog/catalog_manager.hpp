#pragma once

#include "pkgi/catalog/json_parser.hpp"
#include "pkgi/core/types.hpp"
#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/local_database.hpp"
#include "pkgi/storage/settings_manager.hpp"

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pkgi {

struct SyncProgressSnapshot {
    bool active = false;
    std::size_t completed = 0;
    std::size_t total = 0;
    std::string current_source;
    std::string last_summary;
    bool online = true;
};

class CatalogManager {
public:
    CatalogManager(LocalDatabase& db, SettingsManager& settings, HttpClient& http);
    ~CatalogManager();

    // Loads built-in + custom sources and hydrates all cached JSON catalogs for instant offline browsing.
    void init(bool allow_localhost_urls = false);
    void shutdown();

    // Synchronous sync operations (ideal for automated tests and worker threads).
    bool sync_source_blocking(const std::string& source_id);
    std::size_t sync_all_blocking();

    // Asynchronous non-blocking sync for the UI thread.
    void start_sync_all_async();
    void start_sync_source_async(const std::string& source_id);
    void cancel_sync();
    SyncProgressSnapshot sync_progress() const;

    // Checks update frequency & reconnect state to trigger automatic sync when appropriate.
    void check_auto_sync();

    // Source management (built-in + custom JSON sources).
    std::vector<CatalogSource> sources() const;
    bool add_custom_source(const std::string& display_name,
                           CategoryId category,
                           const std::string& url,
                           std::string& out_error);
    bool remove_custom_source(const std::string& source_id, std::string& out_error);
    bool set_source_enabled(const std::string& source_id, bool enabled);
    std::size_t import_sources_from_json_file(const std::string& file_path, std::string& out_summary);

    // Query & browsing APIs.
    std::vector<CatalogEntry> query(CategoryId category, const FilterOptions& filter) const;
    bool get_entry_by_uid(const std::string& uid, CatalogEntry& out_entry) const;
    std::size_t category_count(CategoryId category) const;
    std::size_t total_entry_count() const;
    std::vector<std::string> available_regions(CategoryId category) const;

    // Favorites & Recently Viewed pass-throughs.
    bool is_favorite(const std::string& uid) const;
    bool toggle_favorite(const std::string& uid);
    void record_viewed(const std::string& uid);

    bool is_offline_mode() const;
    void set_allow_localhost_for_tests(bool allow);

private:
    void rebuild_index_locked();
    void load_cached_for_source_locked(CatalogSource& src);
    void join_finished_sync_thread();

    LocalDatabase& db_;
    SettingsManager& settings_;
    HttpClient& http_;

    mutable std::mutex mu_;
    std::vector<CatalogSource> sources_;
    std::unordered_map<std::string, std::vector<CatalogEntry>> entries_by_source_;
    std::unordered_map<std::string, CatalogEntry> entries_by_uid_;
    std::array<std::vector<std::string>, static_cast<std::size_t>(CategoryId::COUNT)> uids_by_category_;

    mutable std::mutex sync_mu_;
    std::thread sync_thread_;
    std::atomic<bool> sync_running_{false};
    std::atomic<bool> sync_cancel_{false};
    std::atomic<bool> offline_mode_{false};
    bool allow_localhost_ = false;
    bool prev_network_available_ = false;
    std::time_t last_auto_check_ = 0;

    SyncProgressSnapshot progress_;
};

} // namespace pkgi
