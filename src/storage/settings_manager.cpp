#include "pkgi/storage/settings_manager.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "yyjson.h"

#include <algorithm>
#include <cstring>

namespace pkgi {

namespace {

// Proxy URLs are user-supplied and passed to libcurl; reject control bytes,
// quotes, backslashes and absurd lengths rather than allowing option/CRLF tricks.
bool is_safe_proxy_url(const std::string& proxy) {
    if (proxy.size() > 2048) return false;
    for (unsigned char c : proxy) {
        if (c <= 0x20 || c >= 0x7F) return false;
        if (c == '"' || c == '\'' || c == '`' || c == '\\') return false;
    }
    if (!proxy.empty()) {
        const std::string lower = to_lower_ascii(proxy);
        if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0 &&
            lower.rfind("socks4://", 0) != 0 && lower.rfind("socks4a://", 0) != 0 &&
            lower.rfind("socks5://", 0) != 0 && lower.rfind("socks5h://", 0) != 0) {
            return false;
        }
    }
    return true;
}

} // namespace

SettingsManager::SettingsManager(const std::string& data_root)
    : data_root_(data_root),
      config_path_(fs::join_path(fs::join_path(data_root, "config"), "settings.json")) {
    reset_defaults();
}

void SettingsManager::reset_defaults() {
    std::lock_guard<std::mutex> lock(mu_);
    settings_ = AppSettings{};
    settings_.download_dir = fs::join_path(data_root_, "downloads");
    // Fail closed: TLS verification is on by default on every platform. Users on
    // legacy PS4 firmwares whose root CA store lacks modern CAs can opt out in
    // settings.json (verify_tls=false), but the default must be secure.
    settings_.verify_tls = true;
}

bool SettingsManager::load() {
    // Always start from clean defaults so a partially populated settings file
    // cannot inherit stale values (e.g. verify_tls=false) from an earlier load.
    reset_defaults();
    std::string raw;
    if (!fs::read_file_bytes(config_path_, raw, 1024 * 1024)) {
        return save();
    }

    yyjson_doc* doc = yyjson_read(raw.data(), raw.size(), 0);
    if (!doc) {
        Logger::instance().warn("Settings", "Corrupted settings.json; reverting to defaults");
        reset_defaults();
        return save();
    }

    yyjson_val* root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        Logger::instance().warn("Settings", "settings.json root is not an object; reverting to defaults");
        reset_defaults();
        return save();
    }

    std::lock_guard<std::mutex> lock(mu_);
    auto get_int = [&](const char* k, int def_val) -> int {
        yyjson_val* v = yyjson_obj_get(root, k);
        return (v && yyjson_is_int(v)) ? static_cast<int>(yyjson_get_sint(v)) : def_val;
    };
    auto get_u64 = [&](const char* k, uint64_t def_val) -> uint64_t {
        yyjson_val* v = yyjson_obj_get(root, k);
        return (v && yyjson_is_uint(v)) ? yyjson_get_uint(v) : def_val;
    };
    auto get_bool = [&](const char* k, bool def_val) -> bool {
        yyjson_val* v = yyjson_obj_get(root, k);
        return (v && yyjson_is_bool(v)) ? yyjson_get_bool(v) : def_val;
    };
    auto get_str = [&](const char* k, const std::string& def_val) -> std::string {
        yyjson_val* v = yyjson_obj_get(root, k);
        return (v && yyjson_is_str(v)) ? std::string(yyjson_get_str(v)) : def_val;
    };

    int theme_i = get_int("theme", 0);
    if (theme_i >= 0 && theme_i <= 2) settings_.theme = static_cast<ThemePreset>(theme_i);
    settings_.default_view = get_int("default_view", 0) == 1 ? ViewMode::List : ViewMode::Grid;
    settings_.smooth_animations = get_bool("smooth_animations", true);

    settings_.connect_timeout_sec = std::max(3, std::min(120, get_int("connect_timeout_sec", 15)));
    settings_.transfer_timeout_sec = std::max(5, std::min(300, get_int("transfer_timeout_sec", 30)));
    settings_.max_retries = std::max(0, std::min(10, get_int("max_retries", 3)));
    settings_.verify_tls = get_bool("verify_tls", settings_.verify_tls);
    const std::string proxy = get_str("proxy_url", "");
    if (is_safe_proxy_url(proxy)) {
        settings_.proxy_url = proxy;
    } else {
        settings_.proxy_url.clear();
        Logger::instance().warn("Settings", "Ignoring invalid proxy_url in settings.json");
    }

    settings_.auto_update_catalogs = get_bool("auto_update_catalogs", true);
    settings_.update_frequency_hours = std::max(1, std::min(720, get_int("update_frequency_hours", 12)));
    settings_.auto_sync_on_reconnect = get_bool("auto_sync_on_reconnect", true);
    settings_.max_catalog_json_mb = std::max<uint64_t>(1, std::min<uint64_t>(128, get_u64("max_catalog_json_mb", 32)));

    std::string dl = get_str("download_dir", settings_.download_dir);
    if (!dl.empty()) settings_.download_dir = dl;
    settings_.max_concurrent_downloads = std::max(1, std::min(4, get_int("max_concurrent_downloads", 2)));
    settings_.verify_integrity_hash = get_bool("verify_integrity_hash", true);
    settings_.min_free_space_mb = std::max<uint64_t>(16, std::min<uint64_t>(65536, get_u64("min_free_space_mb", 256)));

    settings_.max_image_cache_mb = std::max<uint64_t>(16, std::min<uint64_t>(1024, get_u64("max_image_cache_mb", 128)));
    settings_.max_memory_textures = std::max(12, std::min(128, get_int("max_memory_textures", 48)));
    settings_.verbose_debug_logs = get_bool("verbose_debug_logs", false);

    yyjson_doc_free(doc);
    Logger::instance().set_verbose(settings_.verbose_debug_logs);
    return true;
}

bool SettingsManager::save() const {
    AppSettings s;
    {
        std::lock_guard<std::mutex> lock(mu_);
        s = settings_;
    }

    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    yyjson_mut_obj_add_int(doc, root, "theme", static_cast<int>(s.theme));
    yyjson_mut_obj_add_int(doc, root, "default_view", static_cast<int>(s.default_view));
    yyjson_mut_obj_add_bool(doc, root, "smooth_animations", s.smooth_animations);

    yyjson_mut_obj_add_int(doc, root, "connect_timeout_sec", s.connect_timeout_sec);
    yyjson_mut_obj_add_int(doc, root, "transfer_timeout_sec", s.transfer_timeout_sec);
    yyjson_mut_obj_add_int(doc, root, "max_retries", s.max_retries);
    yyjson_mut_obj_add_bool(doc, root, "verify_tls", s.verify_tls);
    yyjson_mut_obj_add_strcpy(doc, root, "proxy_url", s.proxy_url.c_str());

    yyjson_mut_obj_add_bool(doc, root, "auto_update_catalogs", s.auto_update_catalogs);
    yyjson_mut_obj_add_int(doc, root, "update_frequency_hours", s.update_frequency_hours);
    yyjson_mut_obj_add_bool(doc, root, "auto_sync_on_reconnect", s.auto_sync_on_reconnect);
    yyjson_mut_obj_add_uint(doc, root, "max_catalog_json_mb", s.max_catalog_json_mb);

    yyjson_mut_obj_add_strcpy(doc, root, "download_dir", s.download_dir.c_str());
    yyjson_mut_obj_add_int(doc, root, "max_concurrent_downloads", s.max_concurrent_downloads);
    yyjson_mut_obj_add_bool(doc, root, "verify_integrity_hash", s.verify_integrity_hash);
    yyjson_mut_obj_add_uint(doc, root, "min_free_space_mb", s.min_free_space_mb);

    yyjson_mut_obj_add_uint(doc, root, "max_image_cache_mb", s.max_image_cache_mb);
    yyjson_mut_obj_add_int(doc, root, "max_memory_textures", s.max_memory_textures);
    yyjson_mut_obj_add_bool(doc, root, "verbose_debug_logs", s.verbose_debug_logs);

    std::size_t len = 0;
    char* json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    if (!json) return false;

    std::string err;
    bool ok = fs::atomic_write_file(config_path_, json, len, err);
    if (ok) {
        std::string persisted;
        const bool read_ok = fs::read_file_bytes(config_path_, persisted, len);
        if (!read_ok || persisted.size() != len ||
            std::memcmp(persisted.data(), json, len) != 0) {
            err = "Settings file read-back verification failed (expected " +
                  std::to_string(len) + " bytes, read " +
                  std::to_string(persisted.size()) + ")";
            ok = false;
        }
    }
    std::free(json);
    if (!ok) {
        Logger::instance().error("Settings", "Failed saving settings: " + err);
    }
    return ok;
}

AppSettings SettingsManager::get() const {
    std::lock_guard<std::mutex> lock(mu_);
    return settings_;
}

void SettingsManager::update(const AppSettings& settings) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        settings_ = settings;
        if (!is_safe_proxy_url(settings_.proxy_url)) {
            Logger::instance().warn("Settings", "Ignoring invalid proxy_url in update");
            settings_.proxy_url.clear();
        }
    }
    Logger::instance().set_verbose(settings.verbose_debug_logs);
    save();
}

std::string SettingsManager::config_path() const {
    return config_path_;
}

} // namespace pkgi
