#pragma once

#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/settings_manager.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pkgi {

enum class PluginSourceKind : uint8_t {
    OfficialGoldHenZip = 0, // From GoldHEN/GoldHEN_Plugins_Repository release ZIP
    StandalonePrx           // Standalone GitHub release .prx asset
};

struct PluginEntry {
    std::string id;
    std::string name;
    std::string filename;          // e.g. "game_patch.prx"
    std::string category;          // e.g. "60 FPS / Patches", "Display", "Mods", "Controller", "Media"
    std::string description;
    std::string version;           // Latest known or live-resolved tag
    std::string repo;              // e.g. "GoldHEN/GoldHEN_Plugins_Repository"
    std::string fallback_url;      // Verified direct download URL (ZIP or .prx)
    std::string expected_sha256;   // Optional verified SHA-256 of the .prx or asset
    PluginSourceKind source_kind = PluginSourceKind::OfficialGoldHenZip;
    bool recommended_60fps = false;

    // Runtime status refreshed from filesystem & plugins.ini
    bool installed = false;
    bool enabled = false;
    uint64_t installed_size = 0;
};

struct GamePatchItem {
    std::string title_id;          // e.g. CUSA02557
    std::string game_title;        // e.g. Fallout 4
    std::string patch_name;        // e.g. 60 FPS Unlock
    std::string author;
    std::string patch_ver;
    std::string app_ver;           // e.g. 01.36
    std::string app_elf;           // e.g. eboot.bin
    std::string xml_path;          // Full path e.g. /data/GoldHEN/patches/xml/CUSA02557.xml
    uint64_t hash = 0;             // Exact GoldHEN game_patch.prx djb2 64-bit hash
    bool enabled = false;
    std::string search_blob;       // Lowercased search index
};

struct CheatModLine {
    std::string name;
    std::string type;
    std::string description;
};

struct CheatGameEntry {
    std::string title_id;          // e.g. CUSA28986
    std::string game_name;         // e.g. Fatal Frame: Maiden of Black Water
    std::string version;           // e.g. 01.03
    std::string format;            // "JSON", "SHN", "MC4"
    std::string file_path;         // Full local file path
    std::string search_blob;
};

struct GoldHenTaskProgress {
    bool active = false;
    float progress = 0.0f;         // 0..1
    std::string stage;
    std::string last_message;
    bool last_error = false;
};

class GoldHenManager {
public:
    GoldHenManager(const std::string& goldhen_root, SettingsManager& settings, HttpClient& http);
    ~GoldHenManager();

    void init();
    void shutdown();

    // Refresh local installed state from /data/GoldHEN/{plugins,patches,cheats,plugins.ini}
    void refresh_local_state();

    // Plugins API
    std::vector<PluginEntry> plugins() const;
    bool toggle_plugin_enabled(const std::string& plugin_id, std::string& out_msg);
    bool set_plugin_enabled_in_ini(const std::string& prx_filename, bool enable);
    std::size_t active_plugin_count() const;
    std::size_t installed_plugin_count() const;

    // 60 FPS & Game Patches API (bit-for-bit compatible with GoldHEN game_patch.prx)
    static uint64_t compute_patch_hash(const std::string& game_title,
                                       const std::string& patch_name,
                                       const std::string& app_ver,
                                       const std::string& xml_path,
                                       const std::string& app_elf);
    std::vector<GamePatchItem> query_patches(const std::string& search_query, bool only_60fps = false) const;
    bool toggle_game_patch(uint64_t hash, bool& out_now_enabled, std::string& out_msg);
    std::size_t total_patch_count() const;
    std::size_t enabled_patch_count() const;
    std::string patches_version() const;

    // Cheats API (/data/GoldHEN/cheats/{json,shn,mc4})
    std::vector<CheatGameEntry> query_cheats(const std::string& search_query) const;
    bool load_cheat_details(const CheatGameEntry& entry,
                            std::vector<CheatModLine>& out_mods,
                            std::string& out_credits,
                            std::string& out_process) const;
    std::size_t total_cheat_count() const;
    std::string cheats_version() const;

    // Async Live Updaters (fetch absolute latest GitHub releases + extract to /data/GoldHEN/)
    void update_all_plugins_async();
    void update_single_plugin_async(const std::string& plugin_id);
    void install_60fps_preset_async();
    void update_patches_pack_async();
    void update_cheats_pack_async();
    void update_everything_async();

    GoldHenTaskProgress task_progress() const;
    bool is_busy() const { return task_running_.load(); }
    const std::string& goldhen_root() const { return root_; }

    /// Validates a plugin filename against path traversal and unsafe characters.
    /// Allows alphanumeric, . _ - + space, and ISO-8859-1 Latin-1 characters.
    static bool is_safe_plugin_filename(const std::string& name);

private:
    void build_builtin_plugin_catalog();
    void load_plugins_ini_locked();
    bool set_plugin_enabled_in_ini_locked(const std::string& prx_filename, bool enable);
    bool save_plugins_ini_locked();
    void scan_patches_locked();
    void scan_cheats_locked();
    bool is_patch_hash_enabled_on_disk(uint64_t hash) const;

    // Live GitHub release resolver (returns latest tag & matching asset download URL)
    bool resolve_github_release(const std::string& repo,
                                bool include_prereleases,
                                const std::string& asset_suffix,
                                std::string& out_tag,
                                std::string& out_url,
                                std::string& out_sha256);

    bool download_and_install_official_plugins_zip(std::string& out_msg);
    bool download_and_install_standalone_plugin(const PluginEntry& p, std::string& out_msg);
    bool download_and_install_patches_zip(std::string& out_msg);
    bool download_and_install_cheats_zip(std::string& out_msg);

    void set_progress(bool active, float prog, const std::string& stage,
                      const std::string& msg = "", bool is_err = false);

    std::string root_;             // /data/GoldHEN on PS4, <data_root>/GoldHEN on Host
    std::string plugins_dir_;
    std::string plugins_ini_path_;
    std::string patches_dir_;
    std::string patches_xml_dir_;
    std::string patches_settings_dir_;
    std::string cheats_dir_;

    SettingsManager& settings_;
    HttpClient& http_;

    mutable std::mutex mu_;
    std::vector<PluginEntry> plugins_;
    std::vector<std::string> ini_lines_;
    std::vector<GamePatchItem> patches_;
    std::vector<CheatGameEntry> cheats_;
    std::string patches_version_;
    std::string cheats_version_;

    mutable std::mutex prog_mu_;
    GoldHenTaskProgress progress_;

    std::atomic<bool> task_running_{false};
    std::atomic<bool> cancel_flag_{false};
    mutable std::mutex worker_mu_;
    std::thread worker_;
};

} // namespace pkgi
