#pragma once

#include "pkgi/core/types.hpp"

#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace pkgi {

class LocalDatabase {
public:
    explicit LocalDatabase(const std::string& data_root);

    bool init();

    // Crash-resistant cached catalog JSON storage
    std::string catalog_cache_path(const std::string& source_id) const;
    bool save_catalog_cache(const std::string& source_id, const std::string& validated_json, std::string& out_error);
    bool load_catalog_cache(const std::string& source_id, std::string& out_json, uint64_t max_bytes) const;
    bool has_catalog_cache(const std::string& source_id) const;
    bool remove_catalog_cache(const std::string& source_id);

    // Sources & sync state persistence
    bool save_sources(const std::vector<CatalogSource>& sources);
    bool load_sources(std::vector<CatalogSource>& out_sources) const;

    // Favorites
    bool is_favorite(const std::string& entry_uid) const;
    bool toggle_favorite(const std::string& entry_uid);
    std::vector<std::string> favorites() const;

    // Recently Viewed (most recent first, bounded to 100 entries)
    void record_recently_viewed(const std::string& entry_uid);
    std::vector<std::string> recently_viewed() const;

    // Download history & resumable queue persistence
    bool save_downloads(const std::vector<DownloadTask>& tasks);
    bool load_downloads(std::vector<DownloadTask>& out_tasks) const;

    std::string cache_root() const;
    std::string catalog_cache_dir() const;
    std::string image_cache_dir() const;

private:
    bool save_user_state_locked();
    bool load_user_state_locked();

    std::string data_root_;
    std::string db_dir_;
    std::string catalog_cache_dir_;
    std::string image_cache_dir_;

    mutable std::mutex mu_;
    std::unordered_set<std::string> favorites_set_;
    std::vector<std::string> favorites_order_;
    std::vector<std::string> recently_viewed_;
};

} // namespace pkgi
