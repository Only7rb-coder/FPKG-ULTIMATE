#include "pkgi/storage/local_database.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "yyjson.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace pkgi {

namespace {

bool verify_written_file(const std::string& path, const char* json, std::size_t len,
                         std::string& out_error) {
    std::string persisted;
    if (!fs::read_file_bytes(path, persisted, len) || persisted.size() != len ||
        std::memcmp(persisted.data(), json, len) != 0) {
        out_error = "Read-back verification failed for " + path + " (expected " +
                    std::to_string(len) + " bytes, read " +
                    std::to_string(persisted.size()) + ")";
        return false;
    }
    return true;
}

} // namespace

LocalDatabase::LocalDatabase(const std::string& data_root)
    : data_root_(data_root),
      db_dir_(fs::join_path(data_root, "db")),
      catalog_cache_dir_(fs::join_path(fs::join_path(data_root, "cache"), "catalogs")),
      image_cache_dir_(fs::join_path(fs::join_path(data_root, "cache"), "images")) {}

bool LocalDatabase::init() {
    bool ok = fs::mkdir_p(data_root_) &&
              fs::mkdir_p(db_dir_) &&
              fs::mkdir_p(catalog_cache_dir_) &&
              fs::mkdir_p(image_cache_dir_);
    if (!ok) {
        Logger::instance().error("DB", "Failed to create local database directories under " + data_root_);
        return false;
    }
    std::lock_guard<std::mutex> lock(mu_);
    load_user_state_locked();
    return true;
}

std::string LocalDatabase::catalog_cache_path(const std::string& source_id) const {
    return fs::join_path(catalog_cache_dir_, fs::sanitize_filename(source_id, "source") + ".json");
}

bool LocalDatabase::save_catalog_cache(const std::string& source_id,
                                       const std::string& validated_json,
                                       std::string& out_error) {
    std::lock_guard<std::mutex> lock(mu_);
    const std::string path = catalog_cache_path(source_id);
    if (!fs::atomic_write_string(path, validated_json, out_error)) {
        return false;
    }

    // Verify the committed bytes so interrupted or faulty storage writes do not
    // leave a truncated cache that breaks the next offline startup.
    if (!verify_written_file(path, validated_json.data(), validated_json.size(), out_error)) {
        out_error = "Catalog cache " + out_error;
        return false;
    }
    return true;
}

bool LocalDatabase::load_catalog_cache(const std::string& source_id,
                                       std::string& out_json,
                                       uint64_t max_bytes) const {
    std::lock_guard<std::mutex> lock(mu_);
    return fs::read_file_bytes(catalog_cache_path(source_id), out_json, max_bytes);
}

bool LocalDatabase::has_catalog_cache(const std::string& source_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    return fs::is_regular_file(catalog_cache_path(source_id));
}

bool LocalDatabase::remove_catalog_cache(const std::string& source_id) {
    std::lock_guard<std::mutex> lock(mu_);
    return fs::remove_file(catalog_cache_path(source_id));
}

bool LocalDatabase::save_sources(const std::vector<CatalogSource>& sources) {
    std::lock_guard<std::mutex> lock(mu_);
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_val* arr = yyjson_mut_arr(doc);
    yyjson_mut_obj_add_val(doc, root, "sources", arr);

    for (const auto& s : sources) {
        yyjson_mut_val* obj = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_strcpy(doc, obj, "id", s.id.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "display_name", s.display_name.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "category_key", s.category_key.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "url", s.url.c_str());
        yyjson_mut_obj_add_bool(doc, obj, "builtin", s.builtin);
        yyjson_mut_obj_add_bool(doc, obj, "enabled", s.enabled);
        yyjson_mut_obj_add_int(doc, obj, "status", static_cast<int>(s.status));
        yyjson_mut_obj_add_sint(doc, obj, "last_updated", static_cast<int64_t>(s.last_updated));
        yyjson_mut_obj_add_uint(doc, obj, "item_count", s.item_count);
        yyjson_mut_obj_add_uint(doc, obj, "duplicates_skipped", s.duplicates_skipped);
        yyjson_mut_obj_add_uint(doc, obj, "malformed_skipped", s.malformed_skipped);
        yyjson_mut_obj_add_strcpy(doc, obj, "last_error", s.last_error.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "etag", s.etag.c_str());
        yyjson_mut_arr_append(arr, obj);
    }

    std::size_t len = 0;
    char* json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    if (!json) return false;

    std::string err;
    const std::string path = fs::join_path(db_dir_, "catalog_sources.json");
    bool ok = fs::atomic_write_file(path, json, len, err);
    if (ok) ok = verify_written_file(path, json, len, err);
    std::free(json);
    if (!ok) Logger::instance().error("DB", "Failed saving catalog_sources.json: " + err);
    return ok;
}

bool LocalDatabase::load_sources(std::vector<CatalogSource>& out_sources) const {
    std::lock_guard<std::mutex> lock(mu_);
    out_sources.clear();
    std::string raw;
    if (!fs::read_file_bytes(fs::join_path(db_dir_, "catalog_sources.json"), raw, 4 * 1024 * 1024)) {
        return false;
    }
    yyjson_doc* doc = yyjson_read(raw.data(), raw.size(), 0);
    if (!doc) return false;

    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return false;
    }
    yyjson_val* arr = yyjson_obj_get(root, "sources");
    if (!arr || !yyjson_is_arr(arr)) {
        yyjson_doc_free(doc);
        return false;
    }

    std::size_t idx = 0, max = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(arr, idx, max, item) {
        if (!yyjson_is_obj(item)) continue;
        CatalogSource s;
        auto get_s = [&](const char* k) -> std::string {
            yyjson_val* v = yyjson_obj_get(item, k);
            return (v && yyjson_is_str(v)) ? std::string(yyjson_get_str(v)) : std::string();
        };
        s.id = get_s("id");
        s.display_name = get_s("display_name");
        s.category_key = get_s("category_key");
        s.category = category_from_key(s.category_key);
        s.url = get_s("url");
        if (s.id.empty() || s.url.empty()) continue;

        yyjson_val* v = yyjson_obj_get(item, "builtin");
        s.builtin = (v && yyjson_is_bool(v)) ? yyjson_get_bool(v) : false;
        v = yyjson_obj_get(item, "enabled");
        s.enabled = (v && yyjson_is_bool(v)) ? yyjson_get_bool(v) : true;
        v = yyjson_obj_get(item, "status");
        if (v && yyjson_is_int(v)) {
            int st = static_cast<int>(yyjson_get_sint(v));
            if (st >= 0 && st <= static_cast<int>(SyncStatus::Failed)) {
                s.status = static_cast<SyncStatus>(st);
                if (s.status == SyncStatus::Syncing) s.status = SyncStatus::UsingCache;
            }
        }
        v = yyjson_obj_get(item, "last_updated");
        if (v && yyjson_is_int(v)) s.last_updated = static_cast<std::time_t>(yyjson_get_sint(v));
        v = yyjson_obj_get(item, "item_count");
        if (v && yyjson_is_uint(v)) s.item_count = static_cast<std::size_t>(yyjson_get_uint(v));
        v = yyjson_obj_get(item, "duplicates_skipped");
        if (v && yyjson_is_uint(v)) s.duplicates_skipped = static_cast<std::size_t>(yyjson_get_uint(v));
        v = yyjson_obj_get(item, "malformed_skipped");
        if (v && yyjson_is_uint(v)) s.malformed_skipped = static_cast<std::size_t>(yyjson_get_uint(v));
        s.last_error = get_s("last_error");
        s.etag = get_s("etag");
        out_sources.push_back(std::move(s));
    }

    yyjson_doc_free(doc);
    return true;
}

bool LocalDatabase::is_favorite(const std::string& entry_uid) const {
    std::lock_guard<std::mutex> lock(mu_);
    return favorites_set_.count(entry_uid) > 0;
}

bool LocalDatabase::toggle_favorite(const std::string& entry_uid) {
    std::lock_guard<std::mutex> lock(mu_);
    bool now_fav = false;
    if (favorites_set_.count(entry_uid)) {
        favorites_set_.erase(entry_uid);
        favorites_order_.erase(
            std::remove(favorites_order_.begin(), favorites_order_.end(), entry_uid),
            favorites_order_.end());
        now_fav = false;
    } else {
        favorites_set_.insert(entry_uid);
        favorites_order_.insert(favorites_order_.begin(), entry_uid);
        now_fav = true;
    }
    save_user_state_locked();
    return now_fav;
}

std::vector<std::string> LocalDatabase::favorites() const {
    std::lock_guard<std::mutex> lock(mu_);
    return favorites_order_;
}

void LocalDatabase::record_recently_viewed(const std::string& entry_uid) {
    if (entry_uid.empty()) return;
    std::lock_guard<std::mutex> lock(mu_);
    recently_viewed_.erase(
        std::remove(recently_viewed_.begin(), recently_viewed_.end(), entry_uid),
        recently_viewed_.end());
    recently_viewed_.insert(recently_viewed_.begin(), entry_uid);
    if (recently_viewed_.size() > 100) {
        recently_viewed_.resize(100);
    }
    save_user_state_locked();
}

std::vector<std::string> LocalDatabase::recently_viewed() const {
    std::lock_guard<std::mutex> lock(mu_);
    return recently_viewed_;
}

bool LocalDatabase::save_user_state_locked() {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    yyjson_mut_val* favs = yyjson_mut_arr(doc);
    for (const auto& uid : favorites_order_) {
        yyjson_mut_arr_add_strcpy(doc, favs, uid.c_str());
    }
    yyjson_mut_obj_add_val(doc, root, "favorites", favs);

    yyjson_mut_val* rec = yyjson_mut_arr(doc);
    for (const auto& uid : recently_viewed_) {
        yyjson_mut_arr_add_strcpy(doc, rec, uid.c_str());
    }
    yyjson_mut_obj_add_val(doc, root, "recently_viewed", rec);

    std::size_t len = 0;
    char* json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    if (!json) return false;

    std::string err;
    const std::string path = fs::join_path(db_dir_, "user_state.json");
    bool ok = fs::atomic_write_file(path, json, len, err);
    if (ok) ok = verify_written_file(path, json, len, err);
    std::free(json);
    if (!ok) Logger::instance().warn("DB", "Failed saving user_state.json: " + err);
    return ok;
}

bool LocalDatabase::load_user_state_locked() {
    std::string raw;
    if (!fs::read_file_bytes(fs::join_path(db_dir_, "user_state.json"), raw, 2 * 1024 * 1024)) {
        return false;
    }
    yyjson_doc* doc = yyjson_read(raw.data(), raw.size(), 0);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return false;
    }

    favorites_set_.clear();
    favorites_order_.clear();
    recently_viewed_.clear();

    yyjson_val* favs = yyjson_obj_get(root, "favorites");
    if (favs && yyjson_is_arr(favs)) {
        std::size_t idx = 0, max = 0;
        yyjson_val* v = nullptr;
        yyjson_arr_foreach(favs, idx, max, v) {
            if (yyjson_is_str(v)) {
                std::string u = yyjson_get_str(v);
                if (!u.empty() && favorites_set_.insert(u).second) {
                    favorites_order_.push_back(std::move(u));
                }
            }
        }
    }

    yyjson_val* rec = yyjson_obj_get(root, "recently_viewed");
    if (rec && yyjson_is_arr(rec)) {
        std::size_t idx = 0, max = 0;
        yyjson_val* v = nullptr;
        yyjson_arr_foreach(rec, idx, max, v) {
            if (yyjson_is_str(v) && recently_viewed_.size() < 100) {
                std::string u = yyjson_get_str(v);
                if (!u.empty()) recently_viewed_.push_back(std::move(u));
            }
        }
    }

    yyjson_doc_free(doc);
    return true;
}

bool LocalDatabase::save_downloads(const std::vector<DownloadTask>& tasks) {
    std::lock_guard<std::mutex> lock(mu_);
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_val* arr = yyjson_mut_arr(doc);
    yyjson_mut_obj_add_val(doc, root, "downloads", arr);

    for (const auto& t : tasks) {
        yyjson_mut_val* obj = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_strcpy(doc, obj, "task_id", t.task_id.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "entry_uid", t.entry_uid.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "name", t.name.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "content_id", t.content_id.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "source_url", t.source_url.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "dest_path", t.dest_path.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "temp_path", t.temp_path.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "expected_sha256", t.expected_sha256.c_str());
        yyjson_mut_obj_add_strcpy(doc, obj, "computed_sha256", t.computed_sha256.c_str());
        yyjson_mut_obj_add_int(doc, obj, "state", static_cast<int>(t.state));
        yyjson_mut_obj_add_uint(doc, obj, "total_bytes", t.total_bytes);
        yyjson_mut_obj_add_uint(doc, obj, "downloaded_bytes", t.downloaded_bytes);
        yyjson_mut_obj_add_bool(doc, obj, "supports_resume", t.supports_resume);
        yyjson_mut_obj_add_int(doc, obj, "retry_count", t.retry_count);
        yyjson_mut_obj_add_sint(doc, obj, "created_at", static_cast<int64_t>(t.created_at));
        yyjson_mut_obj_add_sint(doc, obj, "completed_at", static_cast<int64_t>(t.completed_at));
        yyjson_mut_obj_add_strcpy(doc, obj, "error_message", t.error_message.c_str());
        yyjson_mut_arr_append(arr, obj);
    }

    std::size_t len = 0;
    char* json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    if (!json) return false;

    std::string err;
    const std::string path = fs::join_path(db_dir_, "downloads.json");
    bool ok = fs::atomic_write_file(path, json, len, err);
    if (ok) ok = verify_written_file(path, json, len, err);
    std::free(json);
    if (!ok) Logger::instance().warn("DB", "Failed saving downloads.json: " + err);
    return ok;
}

bool LocalDatabase::load_downloads(std::vector<DownloadTask>& out_tasks) const {
    std::lock_guard<std::mutex> lock(mu_);
    out_tasks.clear();
    std::string raw;
    if (!fs::read_file_bytes(fs::join_path(db_dir_, "downloads.json"), raw, 4 * 1024 * 1024)) {
        return false;
    }
    yyjson_doc* doc = yyjson_read(raw.data(), raw.size(), 0);
    if (!doc) return false;

    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!root || !yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return false;
    }
    yyjson_val* arr = yyjson_obj_get(root, "downloads");
    if (!arr || !yyjson_is_arr(arr)) {
        yyjson_doc_free(doc);
        return false;
    }

    std::size_t idx = 0, max = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(arr, idx, max, item) {
        if (!yyjson_is_obj(item)) continue;
        DownloadTask t;
        auto get_s = [&](const char* k) -> std::string {
            yyjson_val* v = yyjson_obj_get(item, k);
            return (v && yyjson_is_str(v)) ? std::string(yyjson_get_str(v)) : std::string();
        };
        t.task_id = get_s("task_id");
        t.entry_uid = get_s("entry_uid");
        t.name = get_s("name");
        t.content_id = get_s("content_id");
        t.source_url = get_s("source_url");
        t.dest_path = get_s("dest_path");
        t.temp_path = get_s("temp_path");
        t.expected_sha256 = get_s("expected_sha256");
        t.computed_sha256 = get_s("computed_sha256");
        t.error_message = get_s("error_message");

        yyjson_val* v = yyjson_obj_get(item, "state");
        if (v && yyjson_is_int(v)) {
            int st = static_cast<int>(yyjson_get_sint(v));
            if (st >= 0 && st <= static_cast<int>(DownloadState::Cancelled)) {
                t.state = static_cast<DownloadState>(st);
                // Active downloads interrupted by crash/exit resume cleanly as Paused
                if (t.state == DownloadState::Downloading || t.state == DownloadState::Verifying) {
                    t.state = DownloadState::Paused;
                }
            }
        }
        v = yyjson_obj_get(item, "total_bytes");
        if (v && yyjson_is_uint(v)) t.total_bytes = yyjson_get_uint(v);
        v = yyjson_obj_get(item, "downloaded_bytes");
        if (v && yyjson_is_uint(v)) t.downloaded_bytes = yyjson_get_uint(v);
        v = yyjson_obj_get(item, "supports_resume");
        if (v && yyjson_is_bool(v)) t.supports_resume = yyjson_get_bool(v);
        v = yyjson_obj_get(item, "retry_count");
        if (v && yyjson_is_int(v)) t.retry_count = static_cast<int>(yyjson_get_sint(v));
        v = yyjson_obj_get(item, "created_at");
        if (v && yyjson_is_int(v)) t.created_at = static_cast<std::time_t>(yyjson_get_sint(v));
        v = yyjson_obj_get(item, "completed_at");
        if (v && yyjson_is_int(v)) t.completed_at = static_cast<std::time_t>(yyjson_get_sint(v));

        if (!t.task_id.empty() && !t.source_url.empty()) {
            out_tasks.push_back(std::move(t));
        }
    }

    yyjson_doc_free(doc);
    return true;
}

std::string LocalDatabase::cache_root() const { return fs::join_path(data_root_, "cache"); }
std::string LocalDatabase::catalog_cache_dir() const { return catalog_cache_dir_; }
std::string LocalDatabase::image_cache_dir() const { return image_cache_dir_; }

} // namespace pkgi
