#include "pkgi/catalog/catalog_manager.hpp"

#include "pkgi/catalog/builtin_sources.hpp"
#include "pkgi/core/crypto.hpp"
#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "pkgi/core/ps4_notify.hpp"
#include "pkgi/core/url_validator.hpp"
#include "yyjson.h"

#include <algorithm>
#include <ctime>
#include <unordered_set>

namespace pkgi {

CatalogManager::CatalogManager(LocalDatabase& db, SettingsManager& settings, HttpClient& http)
    : db_(db), settings_(settings), http_(http) {}

CatalogManager::~CatalogManager() {
    shutdown();
}

void CatalogManager::set_allow_localhost_for_tests(bool allow) {
    allow_localhost_ = allow;
}

void CatalogManager::init(bool allow_localhost_urls) {
    allow_localhost_ = allow_localhost_urls;

    std::vector<CatalogSource> builtins = get_builtin_catalog_sources();
    std::vector<CatalogSource> persisted;
    db_.load_sources(persisted);

    std::unordered_map<std::string, CatalogSource> persisted_map;
    for (auto& s : persisted) {
        persisted_map[s.id] = s;
    }

    std::lock_guard<std::mutex> lock(mu_);
    sources_.clear();
    entries_by_source_.clear();
    entries_by_uid_.clear();
    for (auto& vec : uids_by_category_) vec.clear();

    // Always include all 11 built-in sources, preserving saved sync state & enabled toggle.
    for (auto& b : builtins) {
        auto it = persisted_map.find(b.id);
        if (it != persisted_map.end()) {
            b.enabled = it->second.enabled;
            b.status = it->second.status;
            b.last_updated = it->second.last_updated;
            b.item_count = it->second.item_count;
            b.duplicates_skipped = it->second.duplicates_skipped;
            b.malformed_skipped = it->second.malformed_skipped;
            b.last_error = it->second.last_error;
            b.etag = it->second.etag;
            persisted_map.erase(it);
        }
        sources_.push_back(std::move(b));
    }

    // Append custom user sources in persisted order.
    for (const auto& s : persisted) {
        if (!s.builtin && persisted_map.count(s.id)) {
            sources_.push_back(s);
        }
    }

    // Hydrate cached JSON databases immediately for fast offline startup.
    for (auto& src : sources_) {
        if (src.enabled) {
            load_cached_for_source_locked(src);
        }
    }

    rebuild_index_locked();
    db_.save_sources(sources_);
    prev_network_available_ = http_.is_network_available();

    Logger::instance().info("Catalog",
                            "Initialized " + std::to_string(sources_.size()) +
                                " sources; loaded " + std::to_string(entries_by_uid_.size()) +
                                " cached entries");
}

void CatalogManager::shutdown() {
    cancel_sync();
    std::thread worker;
    {
        std::lock_guard<std::mutex> sl(sync_mu_);
        worker = std::move(sync_thread_);
    }
    if (worker.joinable()) worker.join();
    sync_running_.store(false);
}

// Join any completed sync worker without holding sync_mu_: the worker itself
// locks sync_mu_ while publishing progress, so joining under the lock deadlocks.
void CatalogManager::join_finished_sync_thread() {
    for (;;) {
        std::thread old;
        {
            std::lock_guard<std::mutex> sl(sync_mu_);
            if (sync_running_.load()) return;
            if (!sync_thread_.joinable()) return;
            old = std::move(sync_thread_);
        }
        if (old.joinable()) old.join();
    }
}

void CatalogManager::load_cached_for_source_locked(CatalogSource& src) {
    if (!db_.has_catalog_cache(src.id)) return;
    AppSettings cfg = settings_.get();
    uint64_t max_bytes = cfg.max_catalog_json_mb * 1024ULL * 1024ULL;

    std::string cached_json;
    if (!db_.load_catalog_cache(src.id, cached_json, max_bytes)) {
        Logger::instance().warn("Catalog", "Failed reading cached JSON for source " + src.id);
        return;
    }

    CatalogParseOptions popts;
    popts.default_category = src.category;
    popts.source_id = src.id;
    popts.max_payload_bytes = static_cast<std::size_t>(max_bytes);
    popts.url_opts.allow_localhost = allow_localhost_;

    ParseReport rep = JsonCatalogParser::parse(cached_json, popts);
    if (rep.ok) {
        entries_by_source_[src.id] = std::move(rep.entries);
        src.item_count = rep.accepted_items;
        src.duplicates_skipped = rep.duplicates_skipped;
        src.malformed_skipped = rep.malformed_skipped + rep.invalid_url_skipped;
        if (src.status == SyncStatus::NeverSynced) {
            src.status = SyncStatus::UsingCache;
        }
    } else {
        Logger::instance().warn("Catalog", "Discarding corrupt cached JSON for " + src.id + ": " + rep.error_message);
        if (!db_.remove_catalog_cache(src.id)) {
            Logger::instance().warn("Catalog", "Could not remove corrupt cache for " + src.id);
        }
        // Treat the source as stale so auto-sync refreshes it instead of trusting
        // a persisted last_updated timestamp for a cache we just rejected.
        src.status = SyncStatus::NeverSynced;
        src.item_count = 0;
        src.last_updated = 0;
        src.last_error = "Corrupt local cache discarded; refresh required";
    }
}

void CatalogManager::rebuild_index_locked() {
    entries_by_uid_.clear();
    for (auto& vec : uids_by_category_) vec.clear();

    std::unordered_set<std::string> seen_urls;
    for (const auto& src : sources_) {
        if (!src.enabled) continue;
        auto it = entries_by_source_.find(src.id);
        if (it == entries_by_source_.end()) continue;
        for (const auto& e : it->second) {
            if (!seen_urls.insert(e.source_url).second) {
                continue; // Cross-source duplicate guard
            }
            entries_by_uid_[e.uid] = e;
            std::size_t ci = static_cast<std::size_t>(e.category);
            if (ci < uids_by_category_.size()) {
                uids_by_category_[ci].push_back(e.uid);
            }
        }
    }
}

bool CatalogManager::sync_source_blocking(const std::string& source_id) {
    CatalogSource src_copy;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = std::find_if(sources_.begin(), sources_.end(),
                               [&](const CatalogSource& s) { return s.id == source_id; });
        if (it == sources_.end()) return false;
        if (!it->enabled) return false;
        it->status = SyncStatus::Syncing;
        src_copy = *it;
    }

    UrlValidationOptions uopts;
    uopts.allow_localhost = allow_localhost_;
    std::string url_err;
    if (!UrlValidator::validate(src_copy.url, nullptr, &url_err, uopts)) {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& s : sources_) {
            if (s.id == source_id) {
                s.status = db_.has_catalog_cache(source_id) ? SyncStatus::UsingCache : SyncStatus::Failed;
                s.last_error = "Invalid source URL: " + url_err;
            }
        }
        db_.save_sources(sources_);
        return false;
    }

    AppSettings cfg = settings_.get();
    HttpRequestConfig req;
    req.connect_timeout_sec = cfg.connect_timeout_sec;
    req.transfer_timeout_sec = cfg.transfer_timeout_sec;
    req.verify_tls = cfg.verify_tls;
    req.allow_localhost = allow_localhost_;
    req.proxy_url = cfg.proxy_url;
    req.max_response_bytes = cfg.max_catalog_json_mb * 1024ULL * 1024ULL;
    // Only send ETag if we actually have the cached file on disk
    if (db_.has_catalog_cache(source_id) && !src_copy.etag.empty()) {
        req.if_none_match = src_copy.etag;
    }

    HttpResponse resp = http_.get_memory(src_copy.url, req, &sync_cancel_);

    if (resp.cancelled) {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& s : sources_) {
            if (s.id == source_id) {
                s.status = db_.has_catalog_cache(source_id) ? SyncStatus::UsingCache : SyncStatus::NeverSynced;
                s.last_error = "Sync cancelled";
            }
        }
        return false;
    }

    if (!resp.ok) {
        // Network failure -> automatically preserve and fall back to cached catalog!
        offline_mode_.store(true);
        Logger::instance().warn("Catalog", "Sync failed for " + source_id + ": " + resp.error +
                                               " (preserving cached catalog if available)");
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& s : sources_) {
            if (s.id == source_id) {
                if (db_.has_catalog_cache(source_id)) {
                    s.status = SyncStatus::UsingCache;
                    if (entries_by_source_.find(source_id) == entries_by_source_.end()) {
                        load_cached_for_source_locked(s);
                        rebuild_index_locked();
                    }
                } else {
                    s.status = SyncStatus::Failed;
                }
                s.last_error = resp.error;
            }
        }
        db_.save_sources(sources_);
        return false;
    }

    offline_mode_.store(false);

    // 304 Not Modified -> keep verified cache and refresh timestamp
    if (resp.status_code == 304) {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& s : sources_) {
            if (s.id == source_id) {
                s.status = SyncStatus::SyncedOnline;
                s.last_updated = std::time(nullptr);
                s.last_error.clear();
                if (entries_by_source_.find(source_id) == entries_by_source_.end()) {
                    load_cached_for_source_locked(s);
                    rebuild_index_locked();
                }
            }
        }
        db_.save_sources(sources_);
        Logger::instance().info("Catalog", "Source " + source_id + " up-to-date (HTTP 304)");
        return true;
    }

    // Validate & parse untrusted JSON BEFORE touching local cache!
    CatalogParseOptions popts;
    popts.default_category = src_copy.category;
    popts.source_id = src_copy.id;
    popts.max_payload_bytes = static_cast<std::size_t>(req.max_response_bytes);
    popts.url_opts.allow_localhost = allow_localhost_;

    ParseReport rep = JsonCatalogParser::parse(resp.body, popts);
    if (!rep.ok) {
        // CRITICAL SAFETY RULE: NEVER erase a working cached catalog when new JSON fails validation!
        Logger::instance().error("Catalog", "Rejected invalid remote JSON for " + source_id +
                                                ": " + rep.error_message + " (working cache preserved)");
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& s : sources_) {
            if (s.id == source_id) {
                s.status = db_.has_catalog_cache(source_id) ? SyncStatus::UsingCache : SyncStatus::Failed;
                s.last_error = "Validation failed: " + rep.error_message;
            }
        }
        db_.save_sources(sources_);
        return false;
    }

    // Atomic save to disk cache
    std::string cache_err;
    if (!db_.save_catalog_cache(source_id, resp.body, cache_err)) {
        Logger::instance().warn("Catalog", "Could not persist cache for " + source_id + ": " + cache_err);
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        entries_by_source_[source_id] = std::move(rep.entries);
        for (auto& s : sources_) {
            if (s.id == source_id) {
                s.status = SyncStatus::SyncedOnline;
                s.last_updated = std::time(nullptr);
                s.item_count = rep.accepted_items;
                s.duplicates_skipped = rep.duplicates_skipped;
                s.malformed_skipped = rep.malformed_skipped + rep.invalid_url_skipped;
                s.last_error.clear();
                if (!resp.etag.empty()) s.etag = resp.etag;
            }
        }
        rebuild_index_locked();
        db_.save_sources(sources_);
    }

    Logger::instance().info("Catalog", "Synced " + source_id + ": " +
                                           std::to_string(rep.accepted_items) + " entries (" +
                                           std::to_string(rep.duplicates_skipped) + " dupes, " +
                                           std::to_string(rep.malformed_skipped + rep.invalid_url_skipped) + " skipped)");
    return true;
}

std::size_t CatalogManager::sync_all_blocking() {
    // A previous cancel_sync() must not permanently poison subsequent blocking syncs.
    sync_cancel_.store(false);

    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& s : sources_) {
            if (s.enabled) ids.push_back(s.id);
        }
    }

    {
        std::lock_guard<std::mutex> sl(sync_mu_);
        progress_.active = true;
        progress_.completed = 0;
        progress_.total = ids.size();
        progress_.current_source.clear();
    }

    std::size_t ok_count = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (sync_cancel_.load()) break;
        {
            std::lock_guard<std::mutex> sl(sync_mu_);
            progress_.current_source = ids[i];
        }
        if (sync_source_blocking(ids[i])) {
            ++ok_count;
        }
        {
            std::lock_guard<std::mutex> sl(sync_mu_);
            progress_.completed = i + 1;
            progress_.online = !offline_mode_.load();
        }
    }

    std::string summary;
    {
        std::lock_guard<std::mutex> sl(sync_mu_);
        progress_.active = false;
        progress_.current_source.clear();
        offline_mode_.store(ok_count == 0 && !ids.empty());
        progress_.online = !offline_mode_.load();
        progress_.last_summary = "Synced " + std::to_string(ok_count) + "/" +
                                 std::to_string(ids.size()) + " catalogs (" +
                                 std::to_string(total_entry_count()) + " total items)";
        summary = progress_.last_summary;
    }
    send_ps4_notification("PKGi+ Ultimate: " + summary);
    return ok_count;
}

void CatalogManager::start_sync_all_async() {
    join_finished_sync_thread();
    std::lock_guard<std::mutex> sl(sync_mu_);
    if (sync_running_.exchange(true)) return;
    sync_cancel_.store(false);
    sync_thread_ = std::thread([this]() {
        sync_all_blocking();
        sync_running_.store(false);
    });
}

void CatalogManager::start_sync_source_async(const std::string& source_id) {
    join_finished_sync_thread();
    std::lock_guard<std::mutex> sl(sync_mu_);
    if (sync_running_.exchange(true)) return;
    sync_cancel_.store(false);
    sync_thread_ = std::thread([this, source_id]() {
        {
            std::lock_guard<std::mutex> sl(sync_mu_);
            progress_.active = true;
            progress_.completed = 0;
            progress_.total = 1;
            progress_.current_source = source_id;
        }
        bool ok = sync_source_blocking(source_id);
        {
            std::lock_guard<std::mutex> sl(sync_mu_);
            progress_.active = false;
            progress_.completed = 1;
            progress_.current_source.clear();
            progress_.online = !offline_mode_.load();
            progress_.last_summary = ok ? ("Updated " + source_id) : ("Update failed for " + source_id + " (cached fallback)");
        }
        sync_running_.store(false);
    });
}

void CatalogManager::cancel_sync() {
    sync_cancel_.store(true);
}

SyncProgressSnapshot CatalogManager::sync_progress() const {
    std::lock_guard<std::mutex> sl(sync_mu_);
    return progress_;
}

void CatalogManager::check_auto_sync() {
    std::time_t now = std::time(nullptr);
    if (now - last_auto_check_ < 15) return;
    last_auto_check_ = now;

    if (sync_running_.load()) return;

    AppSettings cfg = settings_.get();
    bool net_now = http_.is_network_available();

    // Reconnect trigger: was offline, now online
    if (cfg.auto_sync_on_reconnect && offline_mode_.load() && net_now && !prev_network_available_) {
        Logger::instance().info("Catalog", "Connectivity restored; triggering automatic catalog sync");
        prev_network_available_ = net_now;
        start_sync_all_async();
        return;
    }
    prev_network_available_ = net_now;

    if (!cfg.auto_update_catalogs || !net_now) return;

    std::time_t max_age_sec = static_cast<std::time_t>(cfg.update_frequency_hours) * 3600;
    bool stale = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& s : sources_) {
            if (!s.enabled) continue;
            if (s.last_updated == 0 || (now - s.last_updated) >= max_age_sec) {
                stale = true;
                break;
            }
        }
    }
    if (stale) {
        Logger::instance().info("Catalog", "Catalogs exceeded update frequency; starting automatic sync");
        start_sync_all_async();
    }
}

std::vector<CatalogSource> CatalogManager::sources() const {
    std::lock_guard<std::mutex> lock(mu_);
    return sources_;
}

bool CatalogManager::add_custom_source(const std::string& display_name,
                                       CategoryId category,
                                       const std::string& url,
                                       std::string& out_error) {
    std::string clean_name = UrlValidator::sanitize_text(display_name, 64);
    if (clean_name.empty()) {
        out_error = "Source name cannot be empty";
        return false;
    }

    UrlValidationOptions uopts;
    uopts.allow_localhost = allow_localhost_;
    if (!UrlValidator::validate(url, nullptr, &out_error, uopts)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& s : sources_) {
        if (s.url == url) {
            out_error = "A catalog source with this URL already exists";
            return false;
        }
    }

    CatalogSource custom;
    custom.id = "custom_" + Sha256::hash_string(url).substr(0, 10);
    custom.display_name = clean_name;
    custom.category = is_catalog_category(category) ? category : CategoryId::Homebrew;
    custom.category_key = category_key_name(custom.category);
    custom.url = url;
    custom.builtin = false;
    custom.enabled = true;
    custom.status = SyncStatus::NeverSynced;

    sources_.push_back(custom);
    db_.save_sources(sources_);
    Logger::instance().info("Catalog", "Added custom source '" + custom.display_name + "' (" + custom.url + ")");
    return true;
}

bool CatalogManager::remove_custom_source(const std::string& source_id, std::string& out_error) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = std::find_if(sources_.begin(), sources_.end(),
                           [&](const CatalogSource& s) { return s.id == source_id; });
    if (it == sources_.end()) {
        out_error = "Catalog source not found";
        return false;
    }
    if (it->builtin) {
        out_error = "Built-in sources cannot be removed (disable them instead)";
        return false;
    }
    sources_.erase(it);
    entries_by_source_.erase(source_id);
    db_.remove_catalog_cache(source_id);
    rebuild_index_locked();
    db_.save_sources(sources_);
    Logger::instance().info("Catalog", "Removed custom source " + source_id);
    return true;
}

bool CatalogManager::set_source_enabled(const std::string& source_id, bool enabled) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = std::find_if(sources_.begin(), sources_.end(),
                           [&](const CatalogSource& s) { return s.id == source_id; });
    if (it == sources_.end()) return false;
    it->enabled = enabled;
    if (enabled && entries_by_source_.find(source_id) == entries_by_source_.end()) {
        load_cached_for_source_locked(*it);
    }
    rebuild_index_locked();
    db_.save_sources(sources_);
    return true;
}

std::size_t CatalogManager::import_sources_from_json_file(const std::string& file_path, std::string& out_summary) {
    std::string raw;
    if (!fs::read_file_bytes(file_path, raw, 2ULL * 1024ULL * 1024ULL)) {
        out_summary = "Could not read " + file_path;
        return 0;
    }

    yyjson_read_err rerr{};
    yyjson_doc* doc = yyjson_read_opts(const_cast<char*>(raw.data()), raw.size(), 0, nullptr, &rerr);
    if (!doc) {
        out_summary = "Invalid JSON in " + file_path + ": " + (rerr.msg ? rerr.msg : "parse error");
        return 0;
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    yyjson_val* arr = nullptr;
    yyjson_val* content_urls = nullptr;
    if (yyjson_is_arr(root)) {
        arr = root;
    } else if (yyjson_is_obj(root)) {
        arr = yyjson_obj_get(root, "sources");
        if (!arr || !yyjson_is_arr(arr)) arr = yyjson_obj_get(root, "catalogs");
        if (!arr || !yyjson_is_arr(arr)) content_urls = yyjson_obj_get(root, "CONTENT_URLS");
    }
    if ((!arr || !yyjson_is_arr(arr)) &&
        (!content_urls || !yyjson_is_obj(content_urls))) {
        yyjson_doc_free(doc);
        out_summary = "Expected JSON array, {\"sources\": [...]}, or {\"CONTENT_URLS\": {\"category\": \"https://...\"}}";
        return 0;
    }

    auto get_str = [](yyjson_val* obj, const char* key, const char* fallback = "") -> std::string {
        yyjson_val* v = yyjson_obj_get(obj, key);
        return (v && yyjson_is_str(v)) ? std::string(yyjson_get_str(v)) : std::string(fallback);
    };

    std::size_t added = 0;
    std::size_t skipped = 0;
    auto import_source = [&](const std::string& name, const std::string& category_key,
                             const std::string& url) {
        CategoryId cat = category_from_key(category_key);
        if (!is_catalog_category(cat)) cat = CategoryId::Homebrew;
        std::string err;
        if (add_custom_source(name, cat, url, err)) ++added;
        else ++skipped;
    };

    if (arr && yyjson_is_arr(arr)) {
        std::size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(arr, idx, max, item) {
            if (!yyjson_is_obj(item)) {
                ++skipped;
                continue;
            }
            std::string name = get_str(item, "name");
            if (name.empty()) name = get_str(item, "display_name");
            import_source(name, get_str(item, "category", "HOMEBREW"), get_str(item, "url"));
        }
    } else {
        yyjson_obj_iter iter = yyjson_obj_iter_with(content_urls);
        while (yyjson_obj_iter_has_next(&iter)) {
            yyjson_val* key = yyjson_obj_iter_next(&iter);
            yyjson_val* value = yyjson_obj_iter_get_val(key);
            if (!yyjson_is_str(key) || !yyjson_is_str(value)) {
                ++skipped;
                continue;
            }
            const std::string category_key = yyjson_get_str(key);
            import_source("Imported " + category_key, category_key, yyjson_get_str(value));
        }
    }
    yyjson_doc_free(doc);

    out_summary = "Imported " + std::to_string(added) + " source(s) from " + file_path +
                  (skipped > 0 ? (" (" + std::to_string(skipped) + " skipped)") : "");
    Logger::instance().info("Catalog", out_summary);
    return added;
}

std::vector<CatalogEntry> CatalogManager::query(CategoryId category, const FilterOptions& filter) const {
    std::vector<CatalogEntry> out;
    std::string q = to_lower_ascii(filter.search_query);
    std::string reg = to_lower_ascii(filter.region_filter);
    std::string fw = to_lower_ascii(filter.min_fw_filter);

    auto matches = [&](const CatalogEntry& e) -> bool {
        if (!q.empty() && e.search_blob.find(q) == std::string::npos) return false;
        if (!reg.empty() && reg != "all" && to_lower_ascii(e.region) != reg) return false;
        if (!fw.empty() && fw != "all" && to_lower_ascii(e.compatibility).find(fw) == std::string::npos) return false;
        return true;
    };

    {
        std::lock_guard<std::mutex> lock(mu_);
        if (category == CategoryId::Favorites) {
            auto favs = db_.favorites();
            out.reserve(favs.size());
            for (const auto& uid : favs) {
                auto it = entries_by_uid_.find(uid);
                if (it != entries_by_uid_.end() && matches(it->second)) {
                    out.push_back(it->second);
                }
            }
        } else if (category == CategoryId::RecentlyViewed) {
            auto rec = db_.recently_viewed();
            out.reserve(rec.size());
            for (const auto& uid : rec) {
                auto it = entries_by_uid_.find(uid);
                if (it != entries_by_uid_.end() && matches(it->second)) {
                    out.push_back(it->second);
                }
            }
        } else {
            std::size_t ci = static_cast<std::size_t>(category);
            if (ci < uids_by_category_.size()) {
                out.reserve(uids_by_category_[ci].size());
                for (const auto& uid : uids_by_category_[ci]) {
                    auto it = entries_by_uid_.find(uid);
                    if (it != entries_by_uid_.end() && matches(it->second)) {
                        out.push_back(it->second);
                    }
                }
            }
        }
    }

    // Preserve recency order for RecentlyViewed unless user explicitly chose another sort
    if (category != CategoryId::RecentlyViewed || filter.sort != SortField::NameAsc) {
        std::sort(out.begin(), out.end(), [&](const CatalogEntry& a, const CatalogEntry& b) {
            switch (filter.sort) {
                case SortField::NameAsc:
                    return a.name_lower < b.name_lower;
                case SortField::NameDesc:
                    return a.name_lower > b.name_lower;
                case SortField::SizeDesc:
                    if (a.file_size != b.file_size) return a.file_size > b.file_size;
                    return a.name_lower < b.name_lower;
                case SortField::SizeAsc:
                    if (a.file_size != b.file_size) return a.file_size < b.file_size;
                    return a.name_lower < b.name_lower;
                case SortField::ReleaseDesc:
                    if (a.release_date != b.release_date) return a.release_date > b.release_date;
                    return a.name_lower < b.name_lower;
                case SortField::TitleIdAsc:
                    if (a.content_id != b.content_id) return a.content_id < b.content_id;
                    return a.name_lower < b.name_lower;
                default:
                    return a.name_lower < b.name_lower;
            }
        });
    }

    return out;
}

bool CatalogManager::get_entry_by_uid(const std::string& uid, CatalogEntry& out_entry) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_by_uid_.find(uid);
    if (it == entries_by_uid_.end()) return false;
    out_entry = it->second;
    return true;
}

std::size_t CatalogManager::category_count(CategoryId category) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (category == CategoryId::Favorites) {
        std::size_t n = 0;
        for (const auto& uid : db_.favorites()) {
            if (entries_by_uid_.count(uid)) ++n;
        }
        return n;
    }
    if (category == CategoryId::RecentlyViewed) {
        std::size_t n = 0;
        for (const auto& uid : db_.recently_viewed()) {
            if (entries_by_uid_.count(uid)) ++n;
        }
        return n;
    }
    std::size_t ci = static_cast<std::size_t>(category);
    if (ci < uids_by_category_.size()) {
        return uids_by_category_[ci].size();
    }
    return 0;
}

std::size_t CatalogManager::total_entry_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return entries_by_uid_.size();
}

std::vector<std::string> CatalogManager::available_regions(CategoryId category) const {
    std::unordered_set<std::string> regs;
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::size_t ci = static_cast<std::size_t>(category);
        if (ci < uids_by_category_.size()) {
            for (const auto& uid : uids_by_category_[ci]) {
                auto it = entries_by_uid_.find(uid);
                if (it != entries_by_uid_.end() && !it->second.region.empty()) {
                    regs.insert(it->second.region);
                }
            }
        }
    }
    std::vector<std::string> out(regs.begin(), regs.end());
    std::sort(out.begin(), out.end());
    return out;
}

bool CatalogManager::is_favorite(const std::string& uid) const {
    return db_.is_favorite(uid);
}

bool CatalogManager::toggle_favorite(const std::string& uid) {
    return db_.toggle_favorite(uid);
}

void CatalogManager::record_viewed(const std::string& uid) {
    db_.record_recently_viewed(uid);
}

bool CatalogManager::is_offline_mode() const {
    return offline_mode_.load();
}

} // namespace pkgi
