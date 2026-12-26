#include "pkgi/goldhen/goldhen_manager.hpp"

#include "pkgi/core/crypto.hpp"
#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "pkgi/core/ps4_notify.hpp"
#include "pkgi/core/url_validator.hpp"
#include "pkgi/core/zip_extractor.hpp"
#include "yyjson.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <sys/stat.h>
#include <unordered_set>

namespace pkgi {

namespace {

constexpr const char* kOfficialPluginsRepo = "GoldHEN/GoldHEN_Plugins_Repository";
constexpr const char* kOfficialPluginsFallbackTag = "1.210-998fe03f";
constexpr const char* kOfficialPluginsFallbackUrl =
    "https://github.com/GoldHEN/GoldHEN_Plugins_Repository/releases/download/1.210-998fe03f/GoldPlugins-1.210-998fe03f.zip";
constexpr const char* kOfficialPluginsFallbackSha256 =
    "8c8ead11927fdf1f5b144599c390411e005dbb32a292f7860afbce68247ad2fd";

constexpr const char* kPatchesRepo = "illusionyy/PS-Game-Patch";
constexpr const char* kPatchesFallbackTag = "2026-12-10";
constexpr const char* kPatchesFallbackUrl =
    "https://github.com/illusionyy/PS-Game-Patch/releases/download/1796900448/patch1.zip";
constexpr const char* kPatchesFallbackSha256 =
    "d6e0380b5f4106a2fe7c7ba5b7fef3b20e69d41b53d9f7aa2b93cefa82e5bc6d";

constexpr const char* kCheatsMainZipUrl =
    "https://github.com/GoldHEN/GoldHEN_Cheat_Repository/archive/refs/heads/main.zip";

std::string to_lower_str(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool ends_with_ci(const std::string& s, const char* suffix) {
    const std::size_t slen = std::strlen(suffix);
    if (s.size() < slen) return false;
    return to_lower_str(s.substr(s.size() - slen)) == to_lower_str(suffix);
}

std::string trim_ws(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    std::size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

uint64_t djb2_hash_step(const char* str, uint64_t hash) {
    while (unsigned char c = static_cast<unsigned char>(*str++)) {
        hash = (hash * 33ULL) ^ static_cast<uint64_t>(c);
    }
    return hash;
}

std::string extract_xml_attr(const std::string& tag, const char* attr_name) {
    std::string needle = std::string(attr_name) + "=\"";
    std::size_t p = tag.find(needle);
    if (p == std::string::npos) return {};
    p += needle.size();
    std::size_t q = tag.find('"', p);
    if (q == std::string::npos) return {};
    return tag.substr(p, q - p);
}

std::string unescape_xml_basic(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            if (s.compare(i, 5, "&amp;") == 0) { out.push_back('&'); i += 4; continue; }
            if (s.compare(i, 4, "&lt;") == 0) { out.push_back('<'); i += 3; continue; }
            if (s.compare(i, 4, "&gt;") == 0) { out.push_back('>'); i += 3; continue; }
            if (s.compare(i, 6, "&quot;") == 0) { out.push_back('"'); i += 5; continue; }
            if (s.compare(i, 6, "&apos;") == 0) { out.push_back('\''); i += 5; continue; }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string format_hash_filename(uint64_t hash) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "0x%016llx.txt", static_cast<unsigned long long>(hash));
    return std::string(buf);
}

} // namespace

bool GoldHenManager::is_safe_plugin_filename(const std::string& name) {
    if (name.empty() || name.size() > 128) return false;
    if (name == "." || name == "..") return false;
    for (unsigned char c : name) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == '+' || c == ' ' ||
                        c == '(' || c == ')' ||
                        // UTF-8 continuation bytes (0x80-0xBF) for multibyte chars
                        (c >= 0x80 && c <= 0xBF) ||
                        // ISO-8859-1 Latin-1 lead bytes
                        (c >= 0xC0 && c <= 0xD7) || (c >= 0xD8 && c <= 0xF6) || (c >= 0xF8 && c <= 0xFF);
        if (!ok) return false;
    }
    return true;
}

GoldHenManager::GoldHenManager(const std::string& goldhen_root, SettingsManager& settings, HttpClient& http)
    : root_(goldhen_root),
      plugins_dir_(fs::join_path(goldhen_root, "plugins")),
      plugins_ini_path_(fs::join_path(goldhen_root, "plugins.ini")),
      patches_dir_(fs::join_path(goldhen_root, "patches")),
      patches_xml_dir_(fs::join_path(fs::join_path(goldhen_root, "patches"), "xml")),
      patches_settings_dir_(fs::join_path(fs::join_path(goldhen_root, "patches"), "settings")),
      cheats_dir_(fs::join_path(goldhen_root, "cheats")),
      settings_(settings),
      http_(http) {}

GoldHenManager::~GoldHenManager() {
    shutdown();
}

void GoldHenManager::init() {
    fs::mkdir_p(root_);
    fs::mkdir_p(plugins_dir_);
    fs::mkdir_p(patches_xml_dir_);
    fs::mkdir_p(patches_settings_dir_);
    fs::mkdir_p(cheats_dir_);
    build_builtin_plugin_catalog();
    refresh_local_state();
}

void GoldHenManager::shutdown() {
    cancel_flag_.store(true);
    std::lock_guard<std::mutex> wl(worker_mu_);
    if (worker_.joinable()) {
        worker_.join();
    }
    task_running_.store(false);
}

void GoldHenManager::build_builtin_plugin_catalog() {
    std::lock_guard<std::mutex> lock(mu_);
    plugins_.clear();

    auto add_official = [&](const char* id, const char* name, const char* file,
                            const char* cat, const char* desc, const char* sha, bool rec60) {
        PluginEntry p;
        p.id = id;
        p.name = name;
        p.filename = file;
        p.category = cat;
        p.description = desc;
        p.version = kOfficialPluginsFallbackTag;
        p.repo = kOfficialPluginsRepo;
        p.fallback_url = kOfficialPluginsFallbackUrl;
        p.expected_sha256 = sha;
        p.source_kind = PluginSourceKind::OfficialGoldHenZip;
        p.recommended_60fps = rec60;
        plugins_.push_back(std::move(p));
    };

    // Official GoldHEN_Plugins_Repository v1.210-998fe03f (live-updated via GitHub Releases API)
    add_official("game_patch",
                 "Game Patch Engine (60 FPS & Resolution Patches)",
                 "game_patch.prx",
                 "60 FPS / Patches",
                 "Core GoldHEN patch engine that applies XML 60 FPS, 720p/1080p/4K resolution, aspect ratio, and skip-intro patches from /data/GoldHEN/patches/.",
                 "26284badb7dc09bcd251bdcab3b931f25a75dd17b747aa2de903022ef26a61ba",
                 true);

    add_official("fliprate_remover",
                 "Fliprate Remover (Global 60 FPS Unlock)",
                 "fliprate_remover.prx",
                 "60 FPS / Performance",
                 "Uncaps the PS4 display fliprate lock across games locked to 30 FPS so supported titles can run up to 60 FPS globally.",
                 "b03f5a1816eb9bb90dd1d8b5b6db992397598df8eaee10e4ad6bba6b89e896e1",
                 true);

    add_official("afr",
                 "Application File Redirector (AFR Mod Loader)",
                 "afr.prx",
                 "Game Mods",
                 "Redirects game file reads to /data/GoldHEN/AFR/<TITLE_ID>/ so you can load mods, translations, and custom textures without rebuilding PKGs.",
                 "dbb0dc92ddf5ac57ce13fd54147edf59ad4b2c20462c912a011093c92bdeb44c",
                 false);

    add_official("force_1080p_display",
                 "Force 1080p Display Output",
                 "force_1080p_display.prx",
                 "Display",
                 "Forces 1080p video output mode for games that otherwise lock or downscale on certain displays or PS4 Pro supersampling modes.",
                 "70224965f56c6dbb40b02eb6c3ec3a249cf082f600aa547747786964b1824eef",
                 false);

    add_official("force_30_fps",
                 "Force 30 FPS Frame Pacing Lock",
                 "force_30_fps.prx",
                 "Performance",
                 "Locks unstable unlocked-framerate games to consistent 30 FPS frame pacing for quieter fans and smoother frametimes.",
                 "7ad17d9d852db0b05230db83de38d08723058933c68544bb0dac79ee9e3cf4e5",
                 false);

    add_official("no_share_watermark",
                 "No Share Watermark & Capture Unblocker",
                 "no_share_watermark.prx",
                 "Capture / Share",
                 "Removes forced publisher watermarks and blocked-scene restrictions on PS4 screenshots and gameplay video recordings.",
                 "af1eaf80b343e55a43561e5ee6a505625a418fc04dfd6431e290f978175c19f4",
                 false);

    add_official("button_swap",
                 "Cross / Circle Button Swap",
                 "button_swap.prx",
                 "Controller",
                 "Swaps [X] and [O] confirm/cancel assignments in games (ideal for Japanese/Asian region titles on Western consoles).",
                 "e6eeacefdb3ce00dae299ebff7bc8d1da5257958ab82bea28a49f02076c72488",
                 false);

    add_official("gamepad_helper",
                 "Gamepad Helper",
                 "gamepad_helper.prx",
                 "Controller",
                 "Official GoldHEN controller utility plugin for DualShock 4 input helpers and remapping hooks.",
                 "d5f8dca2271ac8eaadf35a0e151468e0d582b3f3c5415b1c655c543f1c715cb9",
                 false);

    add_official("aio_fix_505",
                 "Firmware 5.05 AIO Fix",
                 "aio_fix_505.prx",
                 "Compatibility",
                 "All-in-one compatibility shim plugin specifically for consoles running PS4 firmware 5.05.",
                 "41fb691ca977fd45bbd79511ec051b4b0731f0c7c93442d03762f4a200890ca1",
                 false);

    add_official("frame_logger",
                 "Frame Time & FPS Logger",
                 "frame_logger.prx",
                 "Diagnostics",
                 "Logs live frame times and FPS telemetry to help benchmark 60 FPS patches and game performance.",
                 "9c7ce6ed94b2ac6a8d8089d1a4e7a217b596d6b80036650e897f9cf1ee321550",
                 false);

    add_official("plugin_loader",
                 "GoldHEN Plugin Loader Module",
                 "plugin_loader.prx",
                 "Core",
                 "Official GoldHEN plugin_loader.prx supporting true/false states and per-TitleID sections in /data/GoldHEN/plugins.ini.",
                 "2fe53a756527b2bd4c1d67537f79f71a15af756b4daa534dd3b7713f84e2331b",
                 false);

    // Verified Community Open-Source GoldHEN Plugins (live GitHub API auto-updated)
    {
        PluginEntry p;
        p.id = "yt_adblock";
        p.name = "YouTube Ad-Skip & SponsorBlock";
        p.filename = "yt_adblock.prx";
        p.category = "Media";
        p.description = "Blocks YouTube ads and skips sponsored segments inside the PS4 YouTube app (earthonion/yt_adskip_ps4).";
        p.version = "v1.35-ca34ebf4";
        p.repo = "earthonion/yt_adskip_ps4";
        p.fallback_url = "https://github.com/earthonion/yt_adskip_ps4/releases/download/v1.35-ca34ebf4/yt_adblock.prx";
        p.expected_sha256 = "c73bf6dfd46ebb7db4fdf460e5493c1428c9d96bfee85b90ed702afa34ea9b8a";
        p.source_kind = PluginSourceKind::StandalonePrx;
        plugins_.push_back(std::move(p));
    }
    {
        PluginEntry p;
        p.id = "gyro_aim";
        p.name = "DualShock 4 Gyro-Aim Everywhere";
        p.filename = "gyro_aim.prx";
        p.category = "Controller";
        p.description = "Adds DualShock 4 motion gyro-assisted camera aiming to PS4 games that lack native gyro support (pushkar97/gyro-aim-plugin).";
        p.version = "v0.0.2";
        p.repo = "pushkar97/gyro-aim-plugin";
        p.fallback_url = "https://github.com/pushkar97/gyro-aim-plugin/releases/download/v0.0.2/gyro_aim.prx";
        p.expected_sha256 = "dd3aebd1f93f4acbf9cd482ba620ee5c0f213e9b9e2b58cdbeab57695cc5462e";
        p.source_kind = PluginSourceKind::StandalonePrx;
        plugins_.push_back(std::move(p));
    }
    {
        PluginEntry p;
        p.id = "orbis_instrumentalizer";
        p.name = "OrbisInstrumentalizer (USB Instruments)";
        p.filename = "OrbisInstrumentalizer.prx";
        p.category = "Controller";
        p.description = "Enables cross-platform USB guitar/drum controllers in Rock Band 4 and Guitar Hero Live (InvoxiPlayGames).";
        p.version = "1.0";
        p.repo = "InvoxiPlayGames/OrbisInstrumentalizer";
        p.fallback_url = "https://github.com/InvoxiPlayGames/OrbisInstrumentalizer/releases/download/1.0/OrbisInstrumentalizer.prx";
        p.source_kind = PluginSourceKind::StandalonePrx;
        plugins_.push_back(std::move(p));
    }
}

void GoldHenManager::refresh_local_state() {
    std::lock_guard<std::mutex> lock(mu_);
    load_plugins_ini_locked();
    scan_patches_locked();
    scan_cheats_locked();
}

void GoldHenManager::load_plugins_ini_locked() {
    ini_lines_.clear();
    std::string raw;
    if (fs::read_file_bytes(plugins_ini_path_, raw, 512 * 1024)) {
        std::istringstream iss(raw);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            ini_lines_.push_back(line);
        }
    }

    // Determine which plugins are enabled under [default]
    std::unordered_set<std::string> enabled_files;
    bool in_default = false;
    for (const auto& line : ini_lines_) {
        std::string t = trim_ws(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') continue;
        if (t.front() == '[' && t.back() == ']') {
            std::string sec = to_lower_str(trim_ws(t.substr(1, t.size() - 2)));
            in_default = (sec == "default");
            continue;
        }
        if (!in_default) continue;

        bool is_on = true;
        std::string path_part = t;
        std::size_t eq = t.find('=');
        if (eq != std::string::npos) {
            path_part = trim_ws(t.substr(0, eq));
            std::string val = to_lower_str(trim_ws(t.substr(eq + 1)));
            if (val == "false" || val == "0" || val == "off") is_on = false;
        }
        std::size_t slash = path_part.find_last_of('/');
        std::string fname = (slash == std::string::npos) ? path_part : path_part.substr(slash + 1);
        if (is_on && !fname.empty()) {
            enabled_files.insert(to_lower_str(fname));
        }
    }

    for (auto& p : plugins_) {
        std::string full = fs::join_path(plugins_dir_, p.filename);
        p.installed = fs::is_regular_file(full);
        p.installed_size = p.installed ? fs::file_size(full) : 0;
        p.enabled = p.installed && (enabled_files.count(to_lower_str(p.filename)) > 0);
    }
}

bool GoldHenManager::save_plugins_ini_locked() {
    std::ostringstream oss;
    for (std::size_t i = 0; i < ini_lines_.size(); ++i) {
        oss << ini_lines_[i] << "\n";
    }
    std::string err;
    bool ok = fs::atomic_write_string(plugins_ini_path_, oss.str(), err);
    if (!ok) {
        Logger::instance().error("GoldHEN", "Failed writing plugins.ini: " + err);
    }
    return ok;
}

bool GoldHenManager::set_plugin_enabled_in_ini(const std::string& prx_filename, bool enable) {
    std::lock_guard<std::mutex> lock(mu_);
    return set_plugin_enabled_in_ini_locked(prx_filename, enable);
}

bool GoldHenManager::set_plugin_enabled_in_ini_locked(const std::string& prx_filename, bool enable) {
    if (!is_safe_plugin_filename(prx_filename)) {
        Logger::instance().warn("GoldHEN", "Rejected unsafe plugin filename for plugins.ini");
        return false;
    }
    load_plugins_ini_locked();

    const std::string target_lower = to_lower_str(prx_filename);
    const std::string canonical_entry = "/data/GoldHEN/plugins/" + prx_filename;

    // Ensure [default] section exists
    int default_hdr_idx = -1;
    int default_end_idx = static_cast<int>(ini_lines_.size());
    for (int i = 0; i < static_cast<int>(ini_lines_.size()); ++i) {
        std::string t = trim_ws(ini_lines_[static_cast<std::size_t>(i)]);
        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            std::string sec = to_lower_str(trim_ws(t.substr(1, t.size() - 2)));
            if (sec == "default") {
                default_hdr_idx = i;
            } else if (default_hdr_idx >= 0) {
                default_end_idx = i;
                break;
            }
        }
    }

    if (default_hdr_idx < 0) {
        if (!ini_lines_.empty() && !ini_lines_.back().empty()) ini_lines_.push_back("");
        ini_lines_.push_back("; Managed by PKGi+ Ultimate — GoldHEN Plugins");
        default_hdr_idx = static_cast<int>(ini_lines_.size());
        ini_lines_.push_back("[default]");
        default_end_idx = static_cast<int>(ini_lines_.size());
    }

    // Remove any existing active or commented lines for this plugin inside [default]
    std::vector<std::string> rebuilt;
    rebuilt.reserve(ini_lines_.size() + 2);
    for (int i = 0; i < static_cast<int>(ini_lines_.size()); ++i) {
        if (i > default_hdr_idx && i < default_end_idx) {
            std::string t = trim_ws(ini_lines_[static_cast<std::size_t>(i)]);
            std::string check = t;
            if (!check.empty() && (check[0] == ';' || check[0] == '#')) {
                check = trim_ws(check.substr(1));
            }
            std::size_t eq = check.find('=');
            if (eq != std::string::npos) check = trim_ws(check.substr(0, eq));
            std::size_t sl = check.find_last_of('/');
            std::string fname = (sl == std::string::npos) ? check : check.substr(sl + 1);
            if (to_lower_str(fname) == target_lower) {
                continue; // replace cleanly below
            }
        }
        rebuilt.push_back(ini_lines_[static_cast<std::size_t>(i)]);
        if (i == default_hdr_idx && enable) {
            rebuilt.push_back(canonical_entry);
        }
    }

    ini_lines_ = std::move(rebuilt);
    bool saved = save_plugins_ini_locked();
    load_plugins_ini_locked();
    return saved;
}

bool GoldHenManager::toggle_plugin_enabled(const std::string& plugin_id, std::string& out_msg) {
    PluginEntry target;
    bool next_state = false;
    {
        // Hold mu_ across snapshot + INI mutation so concurrent refreshes cannot
        // cause lost updates or toggle based on stale state.
        std::lock_guard<std::mutex> lock(mu_);
        bool found = false;
        for (const auto& p : plugins_) {
            if (p.id == plugin_id) {
                target = p;
                found = true;
                break;
            }
        }
        if (!found) {
            out_msg = "Unknown plugin ID";
            return false;
        }
        if (!target.installed) {
            out_msg = target.filename + " is not installed yet";
            return false;
        }
        if (!is_safe_plugin_filename(target.filename)) {
            out_msg = "Refusing unsafe plugin filename";
            return false;
        }
        next_state = !target.enabled;
        if (!set_plugin_enabled_in_ini_locked(target.filename, next_state)) {
            out_msg = "Failed to update " + plugins_ini_path_;
            return false;
        }
    }

    out_msg = target.name + (next_state ? " ENABLED in plugins.ini" : " DISABLED in plugins.ini");
    Logger::instance().info("GoldHEN", out_msg);
    send_ps4_notification("PKGi+ Ultimate: " + target.filename + (next_state ? " enabled" : " disabled"));
    return true;
}

std::vector<PluginEntry> GoldHenManager::plugins() const {
    std::lock_guard<std::mutex> lock(mu_);
    return plugins_;
}

std::size_t GoldHenManager::active_plugin_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    for (const auto& p : plugins_) if (p.enabled) ++n;
    return n;
}

std::size_t GoldHenManager::installed_plugin_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    for (const auto& p : plugins_) if (p.installed) ++n;
    return n;
}

uint64_t GoldHenManager::compute_patch_hash(const std::string& game_title,
                                            const std::string& patch_name,
                                            const std::string& app_ver,
                                            const std::string& xml_path,
                                            const std::string& app_elf) {
    uint64_t h = 0x1505ULL;
    h = djb2_hash_step(game_title.c_str(), h);
    h = djb2_hash_step(patch_name.c_str(), h);
    h = djb2_hash_step(app_ver.c_str(), h);
    h = djb2_hash_step(xml_path.c_str(), h);
    h = djb2_hash_step(app_elf.c_str(), h);
    return h;
}

bool GoldHenManager::is_patch_hash_enabled_on_disk(uint64_t hash) const {
    std::string p = fs::join_path(patches_settings_dir_, format_hash_filename(hash));
    std::string raw;
    if (!fs::read_file_bytes(p, raw, 64)) return false;
    return !raw.empty() && raw[0] == '1';
}

void GoldHenManager::scan_patches_locked() {
    patches_.clear();

    // Read patch version banner if present
    patches_version_.clear();
    std::string ver_raw;
    if (fs::read_file_bytes(fs::join_path(patches_dir_, "misc/patch_ver.txt"), ver_raw, 512) ||
        fs::read_file_bytes(fs::join_path(patches_dir_, "build.txt"), ver_raw, 512)) {
        patches_version_ = trim_ws(ver_raw);
    }

    auto files = fs::list_files(patches_xml_dir_);
    std::sort(files.begin(), files.end());

    for (const auto& full_path : files) {
        std::size_t slash = full_path.find_last_of('/');
        std::string fname = (slash == std::string::npos) ? full_path : full_path.substr(slash + 1);
        if (fname.size() < 5 || fname.substr(fname.size() - 4) != ".xml") continue;
        std::string title_id = fname.substr(0, fname.size() - 4);

        // On PS4, game_patch.prx computes hash against canonical /data/GoldHEN/patches/xml/<CUSA>.xml
        std::string hash_xml_path = full_path;
#if defined(__PS4__)
        hash_xml_path = "/data/GoldHEN/patches/xml/" + fname;
#endif

        std::string raw;
        if (!fs::read_file_bytes(full_path, raw, 1024 * 1024)) continue;

        std::size_t pos = 0;
        while ((pos = raw.find("<Metadata", pos)) != std::string::npos) {
            std::size_t close = raw.find('>', pos);
            if (close == std::string::npos) break;
            std::string tag = raw.substr(pos, close - pos + 1);
            pos = close + 1;

            GamePatchItem item;
            item.title_id = title_id;
            item.game_title = unescape_xml_basic(extract_xml_attr(tag, "Title"));
            item.patch_name = unescape_xml_basic(extract_xml_attr(tag, "Name"));
            item.author = unescape_xml_basic(extract_xml_attr(tag, "Author"));
            item.patch_ver = extract_xml_attr(tag, "PatchVer");
            item.app_ver = extract_xml_attr(tag, "AppVer");
            item.app_elf = extract_xml_attr(tag, "AppElf");
            if (item.app_elf.empty()) item.app_elf = "eboot.bin";
            item.xml_path = hash_xml_path;

            if (item.game_title.empty() || item.patch_name.empty()) continue;

            item.hash = compute_patch_hash(item.game_title, item.patch_name, item.app_ver,
                                           item.xml_path, item.app_elf);
            item.enabled = is_patch_hash_enabled_on_disk(item.hash);
            item.search_blob = to_lower_str(item.game_title + " " + item.title_id + " " +
                                            item.patch_name + " " + item.app_ver + " " + item.author);
            patches_.push_back(std::move(item));
        }
    }

    // Sort: 60 FPS patches & enabled patches easily searchable alphabetically by game title
    std::sort(patches_.begin(), patches_.end(), [](const GamePatchItem& a, const GamePatchItem& b) {
        if (a.enabled != b.enabled) return a.enabled > b.enabled;
        int cmp = to_lower_str(a.game_title).compare(to_lower_str(b.game_title));
        if (cmp != 0) return cmp < 0;
        return a.patch_name < b.patch_name;
    });
}

std::vector<GamePatchItem> GoldHenManager::query_patches(const std::string& search_query,
                                                         bool only_60fps) const {
    std::lock_guard<std::mutex> lock(mu_);
    std::string q = to_lower_str(trim_ws(search_query));
    std::vector<GamePatchItem> out;
    out.reserve(std::min<std::size_t>(patches_.size(), 512));
    for (const auto& p : patches_) {
        if (only_60fps) {
            std::string pl = to_lower_str(p.patch_name);
            if (pl.find("60") == std::string::npos && pl.find("fps") == std::string::npos &&
                pl.find("unlock") == std::string::npos) {
                continue;
            }
        }
        if (!q.empty() && p.search_blob.find(q) == std::string::npos) continue;
        out.push_back(p);
    }
    return out;
}

bool GoldHenManager::toggle_game_patch(uint64_t hash, bool& out_now_enabled, std::string& out_msg) {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& p : patches_) {
        if (p.hash != hash) continue;
        bool next = !p.enabled;
        fs::mkdir_p(patches_settings_dir_);
        std::string setting_path = fs::join_path(patches_settings_dir_, format_hash_filename(hash));
        std::string payload = next ? "1\n" : "0\n";
        std::string werr;
        if (!fs::atomic_write_string(setting_path, payload, werr)) {
            out_msg = "Failed to write patch toggle: " + werr;
            return false;
        }
        p.enabled = next;
        out_now_enabled = next;
        out_msg = p.game_title + " — " + p.patch_name + (next ? " [ENABLED]" : " [DISABLED]");
        Logger::instance().info("GoldHEN", out_msg + " (" + format_hash_filename(hash) + ")");
        send_ps4_notification("PKGi+ Ultimate: " + out_msg);
        return true;
    }
    out_msg = "Patch entry not found";
    return false;
}

std::size_t GoldHenManager::total_patch_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return patches_.size();
}

std::size_t GoldHenManager::enabled_patch_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    for (const auto& p : patches_) if (p.enabled) ++n;
    return n;
}

std::string GoldHenManager::patches_version() const {
    std::lock_guard<std::mutex> lock(mu_);
    return patches_version_;
}

void GoldHenManager::scan_cheats_locked() {
    cheats_.clear();
    cheats_version_.clear();

    std::string ver_raw;
    if (fs::read_file_bytes(fs::join_path(cheats_dir_, "misc/cheat_ver.txt"), ver_raw, 512)) {
        cheats_version_ = trim_ws(ver_raw);
    }

    auto parse_index_txt = [&](const std::string& txt_name, const std::string& subdir, const char* fmt) {
        std::string raw;
        if (!fs::read_file_bytes(fs::join_path(cheats_dir_, txt_name), raw, 4 * 1024 * 1024)) {
            return;
        }
        std::istringstream iss(raw);
        std::string line;
        while (std::getline(iss, line)) {
            line = trim_ws(line);
            if (line.empty()) continue;
            std::size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string fname = trim_ws(line.substr(0, eq));
            std::string gname = trim_ws(line.substr(eq + 1));
            if (fname.empty()) continue;

            std::string full = fs::join_path(fs::join_path(cheats_dir_, subdir), fname);
            if (!fs::is_regular_file(full)) continue;

            CheatGameEntry c;
            c.format = fmt;
            c.file_path = full;
            c.game_name = gname.empty() ? fname : gname;

            // Parse CUSAxxxxx_01.00.json
            std::size_t us = fname.find('_');
            if (us != std::string::npos) {
                c.title_id = fname.substr(0, us);
                std::size_t dot = fname.find_last_of('.');
                if (dot != std::string::npos && dot > us + 1) {
                    c.version = fname.substr(us + 1, dot - us - 1);
                }
            } else {
                c.title_id = fname.substr(0, std::min<std::size_t>(9, fname.size()));
            }
            c.search_blob = to_lower_str(c.game_name + " " + c.title_id + " " + c.version + " " + c.format);
            cheats_.push_back(std::move(c));
        }
    };

    parse_index_txt("json.txt", "json", "JSON");
    parse_index_txt("shn.txt", "shn", "SHN");
    parse_index_txt("mc4.txt", "mc4", "MC4");

    // Fallback scan of cheats/json/ if json.txt index wasn't present
    if (cheats_.empty()) {
        auto scan_fallback_dir = [&](const std::string& subdir, const std::string& ext, const char* fmt) {
            std::string dir = fs::join_path(cheats_dir_, subdir);
            auto files = fs::list_files(dir);
            for (const auto& full_path : files) {
                std::size_t slash = full_path.find_last_of('/');
                std::string f = (slash == std::string::npos) ? full_path : full_path.substr(slash + 1);
                if (f.size() <= ext.size() || f.substr(f.size() - ext.size()) != ext) continue;
                CheatGameEntry c;
                c.format = fmt;
                c.file_path = full_path;
                c.game_name = f;
                std::size_t us = f.find('_');
                if (us != std::string::npos) {
                    c.title_id = f.substr(0, us);
                    c.version = f.substr(us + 1, f.size() - us - 1 - ext.size());
                } else {
                    c.title_id = f.substr(0, std::min<std::size_t>(9, f.size()));
                }
                std::string raw;
                if (fs::read_file_bytes(full_path, raw, 8192)) {
                    if (std::strcmp(fmt, "JSON") == 0) {
                        yyjson_doc* doc = yyjson_read(raw.data(), raw.size(), 0);
                        if (doc) {
                            yyjson_val* root = yyjson_doc_get_root(doc);
                            yyjson_val* nm = yyjson_obj_get(root, "name");
                            if (nm && yyjson_is_str(nm)) c.game_name = yyjson_get_str(nm);
                            yyjson_doc_free(doc);
                        }
                    } else if (std::strcmp(fmt, "SHN") == 0) {
                        std::string gn = extract_xml_attr(raw, "Game");
                        if (!gn.empty()) c.game_name = unescape_xml_basic(gn);
                    }
                }
                c.search_blob = to_lower_str(c.game_name + " " + c.title_id + " " + c.version + " " + c.format);
                cheats_.push_back(std::move(c));
            }
        };
        scan_fallback_dir("json", ".json", "JSON");
        scan_fallback_dir("shn", ".shn", "SHN");
        scan_fallback_dir("mc4", ".mc4", "MC4");
    }

    std::sort(cheats_.begin(), cheats_.end(), [](const CheatGameEntry& a, const CheatGameEntry& b) {
        int cmp = to_lower_str(a.game_name).compare(to_lower_str(b.game_name));
        if (cmp != 0) return cmp < 0;
        return a.title_id < b.title_id;
    });
}

std::vector<CheatGameEntry> GoldHenManager::query_cheats(const std::string& search_query) const {
    std::lock_guard<std::mutex> lock(mu_);
    std::string q = to_lower_str(trim_ws(search_query));
    std::vector<CheatGameEntry> out;
    out.reserve(std::min<std::size_t>(cheats_.size(), 1024));
    for (const auto& c : cheats_) {
        if (!q.empty() && c.search_blob.find(q) == std::string::npos) continue;
        out.push_back(c);
    }
    return out;
}

bool GoldHenManager::load_cheat_details(const CheatGameEntry& entry,
                                        std::vector<CheatModLine>& out_mods,
                                        std::string& out_credits,
                                        std::string& out_process) const {
    out_mods.clear();
    out_credits.clear();
    out_process = "eboot.bin";

    std::string raw;
    if (!fs::read_file_bytes(entry.file_path, raw, 2 * 1024 * 1024)) return false;

    if (entry.format == "JSON") {
        yyjson_doc* doc = yyjson_read(raw.data(), raw.size(), 0);
        if (!doc) return false;
        yyjson_val* root = yyjson_doc_get_root(doc);
        if (yyjson_val* pv = yyjson_obj_get(root, "process"); pv && yyjson_is_str(pv)) {
            out_process = yyjson_get_str(pv);
        }
        if (yyjson_val* creds = yyjson_obj_get(root, "credits"); creds && yyjson_is_arr(creds)) {
            std::size_t i = 0, m = 0;
            yyjson_val* v = nullptr;
            yyjson_arr_foreach(creds, i, m, v) {
                if (yyjson_is_str(v)) {
                    if (!out_credits.empty()) out_credits += ", ";
                    out_credits += yyjson_get_str(v);
                }
            }
        }
        if (yyjson_val* mods = yyjson_obj_get(root, "mods"); mods && yyjson_is_arr(mods)) {
            std::size_t i = 0, m = 0;
            yyjson_val* mv = nullptr;
            yyjson_arr_foreach(mods, i, m, mv) {
                if (!yyjson_is_obj(mv)) continue;
                CheatModLine line;
                if (yyjson_val* n = yyjson_obj_get(mv, "name"); n && yyjson_is_str(n)) line.name = yyjson_get_str(n);
                if (yyjson_val* t = yyjson_obj_get(mv, "type"); t && yyjson_is_str(t)) line.type = yyjson_get_str(t);
                if (yyjson_val* d = yyjson_obj_get(mv, "description"); d && yyjson_is_str(d)) line.description = yyjson_get_str(d);
                if (!line.name.empty()) out_mods.push_back(std::move(line));
            }
        }
        yyjson_doc_free(doc);
        return true;
    }

    // SHN / XML-based cheat list fallback: extract <Cheat Text="..."> entries
    std::size_t pos = 0;
    while ((pos = raw.find("<Cheat", pos)) != std::string::npos) {
        std::size_t end = raw.find('>', pos);
        if (end == std::string::npos) break;
        std::string tag = raw.substr(pos, end - pos + 1);
        pos = end + 1;
        std::string cname = unescape_xml_basic(extract_xml_attr(tag, "Text"));
        if (!cname.empty()) {
            CheatModLine line;
            line.name = cname;
            line.type = entry.format;
            line.description = unescape_xml_basic(extract_xml_attr(tag, "Description"));
            out_mods.push_back(std::move(line));
        }
    }
    return true;
}

std::size_t GoldHenManager::total_cheat_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return cheats_.size();
}

std::string GoldHenManager::cheats_version() const {
    std::lock_guard<std::mutex> lock(mu_);
    return cheats_version_;
}

void GoldHenManager::set_progress(bool active, float prog, const std::string& stage,
                                  const std::string& msg, bool is_err) {
    std::lock_guard<std::mutex> lock(prog_mu_);
    progress_.active = active;
    progress_.progress = prog;
    progress_.stage = stage;
    if (!msg.empty()) {
        progress_.last_message = msg;
        progress_.last_error = is_err;
    }
}

GoldHenTaskProgress GoldHenManager::task_progress() const {
    std::lock_guard<std::mutex> lock(prog_mu_);
    return progress_;
}

bool GoldHenManager::resolve_github_release(const std::string& repo,
                                            bool include_prereleases,
                                            const std::string& asset_suffix,
                                            std::string& out_tag,
                                            std::string& out_url,
                                            std::string& out_sha256) {
    AppSettings cfg = settings_.get();
    HttpRequestConfig req;
    req.connect_timeout_sec = std::min(cfg.connect_timeout_sec, 12);
    req.transfer_timeout_sec = 20;
    req.verify_tls = cfg.verify_tls;
    req.proxy_url = cfg.proxy_url;
    req.max_response_bytes = 512 * 1024;
    req.user_agent = "PKGiPlusUltimate/1.0";

    std::string api_url = "https://api.github.com/repos/" + repo +
                          (include_prereleases ? "/releases?per_page=1" : "/releases/latest");
    HttpResponse resp = http_.get_memory(api_url, req, &cancel_flag_);
    if (!resp.ok || resp.status_code != 200 || resp.body.empty()) {
        return false;
    }

    yyjson_doc* doc = yyjson_read(resp.body.data(), resp.body.size(), 0);
    if (!doc) return false;
    yyjson_val* root = yyjson_doc_get_root(doc);
    yyjson_val* rel = yyjson_is_arr(root) ? yyjson_arr_get_first(root) : root;
    if (!rel || !yyjson_is_obj(rel)) {
        yyjson_doc_free(doc);
        return false;
    }

    if (yyjson_val* tv = yyjson_obj_get(rel, "tag_name"); tv && yyjson_is_str(tv)) {
        out_tag = yyjson_get_str(tv);
    }

    bool found = false;
    if (yyjson_val* assets = yyjson_obj_get(rel, "assets"); assets && yyjson_is_arr(assets)) {
        std::size_t idx = 0, max = 0;
        yyjson_val* a = nullptr;
        yyjson_arr_foreach(assets, idx, max, a) {
            if (!yyjson_is_obj(a)) continue;
            yyjson_val* nv = yyjson_obj_get(a, "name");
            yyjson_val* uv = yyjson_obj_get(a, "browser_download_url");
            if (!nv || !yyjson_is_str(nv) || !uv || !yyjson_is_str(uv)) continue;
            std::string aname = to_lower_str(yyjson_get_str(nv));
            std::string suf = to_lower_str(asset_suffix);
            if (aname.size() >= suf.size() && aname.compare(aname.size() - suf.size(), suf.size(), suf) == 0) {
                out_url = yyjson_get_str(uv);
                if (yyjson_val* dv = yyjson_obj_get(a, "digest"); dv && yyjson_is_str(dv)) {
                    std::string dig = yyjson_get_str(dv);
                    if (dig.rfind("sha256:", 0) == 0) out_sha256 = dig.substr(7);
                }
                found = true;
                break;
            }
        }
    }

    yyjson_doc_free(doc);
    return found && !out_url.empty();
}

bool GoldHenManager::download_and_install_official_plugins_zip(std::string& out_msg) {
    set_progress(true, 0.10f, "Checking latest GoldHEN Plugins release on GitHub...");

    std::string tag = kOfficialPluginsFallbackTag;
    std::string url = kOfficialPluginsFallbackUrl;
    std::string expected_sha = kOfficialPluginsFallbackSha256;

    std::string live_tag, live_url, live_sha;
    if (resolve_github_release(kOfficialPluginsRepo, true, ".zip", live_tag, live_url, live_sha)) {
        tag = live_tag;
        url = live_url;
        expected_sha = live_sha;
    }

    std::string uerr;
    if (!UrlValidator::validate(url, nullptr, &uerr)) {
        out_msg = "Rejected unsafe plugin URL: " + uerr;
        return false;
    }

    set_progress(true, 0.30f, "Downloading GoldHEN Plugins (" + tag + ")...");
    AppSettings cfg = settings_.get();
    HttpRequestConfig req;
    req.connect_timeout_sec = cfg.connect_timeout_sec;
    req.transfer_timeout_sec = std::max(cfg.transfer_timeout_sec, 45);
    req.verify_tls = cfg.verify_tls;
    req.max_response_bytes = 32ULL * 1024ULL * 1024ULL;

    HttpResponse resp = http_.get_memory(url, req, &cancel_flag_);
    if (!resp.ok || (resp.status_code != 200 && resp.status_code != 206)) {
        out_msg = "Failed downloading GoldHEN Plugins: " + resp.error;
        return false;
    }

    if (cfg.verify_integrity_hash && Sha256::is_valid_sha256_hex(expected_sha)) {
        std::string got = Sha256::hash_bytes(resp.body.data(), resp.body.size());
        if (!Sha256::constant_time_equals(got, expected_sha)) {
            out_msg = "SHA-256 mismatch for GoldHEN Plugins ZIP!";
            return false;
        }
    }

    set_progress(true, 0.65f, "Extracting PRX plugins to " + plugins_dir_ + "...");
    ZipExtractOptions zopts;
    bool ini_exists = fs::exists(plugins_ini_path_);
    zopts.filter = [ini_exists](const std::string& rel) -> bool {
        // Never overwrite an existing user plugins.ini
        if (rel == "plugins.ini") return !ini_exists;
        return rel.rfind("plugins/", 0) == 0 && ends_with_ci(rel, ".prx");
    };

    ZipExtractResult zr = ZipExtractor::extract_memory(
        reinterpret_cast<const uint8_t*>(resp.body.data()), resp.body.size(), root_, zopts);
    if (!zr.ok) {
        out_msg = "Failed extracting GoldHEN Plugins: " + zr.error;
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& p : plugins_) {
            if (p.source_kind == PluginSourceKind::OfficialGoldHenZip) {
                p.version = tag;
            }
        }
    }
    refresh_local_state();
    out_msg = "Installed GoldHEN Plugins " + tag + " (" + std::to_string(zr.files_extracted) + " files)";
    Logger::instance().info("GoldHEN", out_msg);
    return true;
}

bool GoldHenManager::download_and_install_standalone_plugin(const PluginEntry& p, std::string& out_msg) {
    if (!is_safe_plugin_filename(p.filename)) {
        out_msg = "Refusing unsafe plugin filename: " + p.filename;
        return false;
    }
    set_progress(true, 0.20f, "Checking latest " + p.name + " on GitHub...");

    std::string tag = p.version;
    std::string url = p.fallback_url;
    std::string expected_sha = p.expected_sha256;

    std::string live_tag, live_url, live_sha;
    if (resolve_github_release(p.repo, false, ".prx", live_tag, live_url, live_sha)) {
        tag = live_tag;
        url = live_url;
        expected_sha = live_sha;
    }

    std::string uerr;
    if (!UrlValidator::validate(url, nullptr, &uerr)) {
        out_msg = "Rejected unsafe plugin URL: " + uerr;
        return false;
    }

    set_progress(true, 0.50f, "Downloading " + p.filename + " (" + tag + ")...");
    AppSettings cfg = settings_.get();
    HttpRequestConfig req;
    req.connect_timeout_sec = cfg.connect_timeout_sec;
    req.transfer_timeout_sec = std::max(cfg.transfer_timeout_sec, 45);
    req.verify_tls = cfg.verify_tls;
    req.max_response_bytes = 16ULL * 1024ULL * 1024ULL;

    HttpResponse resp = http_.get_memory(url, req, &cancel_flag_);
    if (!resp.ok || resp.status_code != 200) {
        out_msg = "Failed downloading " + p.filename + ": " + resp.error;
        return false;
    }

    if (cfg.verify_integrity_hash && Sha256::is_valid_sha256_hex(expected_sha)) {
        std::string got = Sha256::hash_bytes(resp.body.data(), resp.body.size());
        if (!Sha256::constant_time_equals(got, expected_sha)) {
            out_msg = "SHA-256 mismatch for " + p.filename;
            return false;
        }
    }

    fs::mkdir_p(plugins_dir_);
    std::string dst = fs::join_path(plugins_dir_, p.filename);
    std::string werr;
    if (!fs::atomic_write_file(dst, resp.body.data(), resp.body.size(), werr)) {
        out_msg = "Failed writing " + dst + ": " + werr;
        return false;
    }
#if !defined(_WIN32)
    ::chmod(dst.c_str(), 0755);
#endif

    {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& item : plugins_) {
            if (item.id == p.id) item.version = tag;
        }
    }
    refresh_local_state();
    out_msg = "Installed " + p.filename + " (" + tag + ")";
    Logger::instance().info("GoldHEN", out_msg);
    return true;
}

bool GoldHenManager::download_and_install_patches_zip(std::string& out_msg) {
    set_progress(true, 0.10f, "Checking latest 60 FPS & Game Patches (illusionyy/PS-Game-Patch)...");

    std::string tag = kPatchesFallbackTag;
    std::string url = kPatchesFallbackUrl;
    std::string expected_sha = kPatchesFallbackSha256;

    std::string live_tag, live_url, live_sha;
    if (resolve_github_release(kPatchesRepo, false, ".zip", live_tag, live_url, live_sha)) {
        tag = live_tag;
        url = live_url;
        expected_sha = live_sha;
    }

    std::string uerr;
    if (!UrlValidator::validate(url, nullptr, &uerr)) {
        out_msg = "Rejected unsafe patches URL: " + uerr;
        return false;
    }

    set_progress(true, 0.30f, "Downloading 60 FPS & Game Patches Pack (" + tag + ")...");
    AppSettings cfg = settings_.get();
    HttpRequestConfig req;
    req.connect_timeout_sec = cfg.connect_timeout_sec;
    req.transfer_timeout_sec = std::max(cfg.transfer_timeout_sec, 60);
    req.verify_tls = cfg.verify_tls;
    req.max_response_bytes = 32ULL * 1024ULL * 1024ULL;

    HttpResponse resp = http_.get_memory(url, req, &cancel_flag_);
    if (!resp.ok || resp.status_code != 200) {
        out_msg = "Failed downloading 60 FPS Patches Pack: " + resp.error;
        return false;
    }

    if (cfg.verify_integrity_hash && Sha256::is_valid_sha256_hex(expected_sha)) {
        std::string got = Sha256::hash_bytes(resp.body.data(), resp.body.size());
        if (!Sha256::constant_time_equals(got, expected_sha)) {
            out_msg = "SHA-256 mismatch for patch1.zip!";
            return false;
        }
    }

    set_progress(true, 0.55f, "Extracting XML 60 FPS patches to " + patches_dir_ + "...");
    ZipExtractOptions zopts;
    zopts.filter = [](const std::string& rel) -> bool {
        return rel.rfind("patches/xml/", 0) == 0 && ends_with_ci(rel, ".xml");
    };
    zopts.on_progress = [this](std::size_t done, std::size_t tot) {
        float frac = (tot > 0) ? (0.55f + 0.40f * (static_cast<float>(done) / static_cast<float>(tot))) : 0.75f;
        set_progress(true, frac, "Extracting patches (" + std::to_string(done) + "/" + std::to_string(tot) + ")...");
    };

    // patch1.zip contains patches/xml/*.xml -> extract into root_ (/data/GoldHEN)
    ZipExtractResult zr = ZipExtractor::extract_memory(
        reinterpret_cast<const uint8_t*>(resp.body.data()), resp.body.size(), root_, zopts);
    if (!zr.ok) {
        out_msg = "Failed extracting 60 FPS Patches: " + zr.error;
        return false;
    }

    refresh_local_state();
    out_msg = "Updated 60 FPS & Game Patches: " + std::to_string(total_patch_count()) +
              " patches across " + std::to_string(zr.files_extracted) + " files";
    Logger::instance().info("GoldHEN", out_msg);
    return true;
}

bool GoldHenManager::download_and_install_cheats_zip(std::string& out_msg) {
    set_progress(true, 0.10f, "Downloading latest GoldHEN Cheats Repository (main.zip)...");

    AppSettings cfg = settings_.get();
    HttpRequestConfig req;
    req.connect_timeout_sec = cfg.connect_timeout_sec;
    req.transfer_timeout_sec = std::max(cfg.transfer_timeout_sec, 120);
    req.verify_tls = cfg.verify_tls;
    req.max_response_bytes = 64ULL * 1024ULL * 1024ULL;

    HttpResponse resp = http_.get_memory(kCheatsMainZipUrl, req, &cancel_flag_);
    if (!resp.ok || resp.status_code != 200) {
        out_msg = "Failed downloading GoldHEN Cheats Pack: " + resp.error;
        return false;
    }

    set_progress(true, 0.45f, "Extracting GoldHEN Cheats (JSON/SHN/MC4) to " + cheats_dir_ + "...");
    ZipExtractOptions zopts;
    zopts.strip_prefix = "*"; // Strips GoldHEN_Cheat_Repository-main/
    zopts.filter = [](const std::string& rel) -> bool {
        if (rel.rfind(".git", 0) == 0 || rel.rfind(".ci", 0) == 0) return false;
        return (rel.rfind("json/", 0) == 0 ||
                rel.rfind("shn/", 0) == 0 ||
                rel.rfind("mc4/", 0) == 0 ||
                rel.rfind("misc/", 0) == 0 ||
                rel == "json.txt" || rel == "shn.txt" || rel == "mc4.txt");
    };
    zopts.on_progress = [this](std::size_t done, std::size_t tot) {
        float frac = (tot > 0) ? (0.45f + 0.50f * (static_cast<float>(done) / static_cast<float>(tot))) : 0.70f;
        set_progress(true, frac, "Extracting cheats (" + std::to_string(done) + "/" + std::to_string(tot) + ")...");
    };

    ZipExtractResult zr = ZipExtractor::extract_memory(
        reinterpret_cast<const uint8_t*>(resp.body.data()), resp.body.size(), cheats_dir_, zopts);
    if (!zr.ok) {
        out_msg = "Failed extracting Cheats Pack: " + zr.error;
        return false;
    }

    refresh_local_state();
    out_msg = "Updated GoldHEN Cheats Pack: " + std::to_string(total_cheat_count()) +
              " game cheat files installed";
    Logger::instance().info("GoldHEN", out_msg);
    return true;
}

void GoldHenManager::update_all_plugins_async() {
    std::lock_guard<std::mutex> wl(worker_mu_);
    if (worker_.joinable()) worker_.join();
    if (task_running_.exchange(true)) return;
    cancel_flag_.store(false);
    worker_ = std::thread([this]() {
        std::string msg;
        bool ok = download_and_install_official_plugins_zip(msg);
        int extra_ok = 0;
        if (ok) {
            auto list = plugins();
            for (const auto& p : list) {
                if (cancel_flag_.load()) break;
                if (p.source_kind == PluginSourceKind::StandalonePrx) {
                    std::string smsg;
                    if (download_and_install_standalone_plugin(p, smsg)) ++extra_ok;
                }
            }
            msg += " + " + std::to_string(extra_ok) + " community plugins";
        }
        set_progress(false, 1.0f, "", msg, !ok);
        send_ps4_notification("PKGi+ Ultimate: " + msg);
        task_running_.store(false);
    });
}

void GoldHenManager::update_single_plugin_async(const std::string& plugin_id) {
    std::lock_guard<std::mutex> wl(worker_mu_);
    if (worker_.joinable()) worker_.join();
    if (task_running_.exchange(true)) return;
    cancel_flag_.store(false);
    worker_ = std::thread([this, plugin_id]() {
        PluginEntry target;
        bool found = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            for (const auto& p : plugins_) {
                if (p.id == plugin_id) { target = p; found = true; break; }
            }
        }
        std::string msg = "Plugin not found";
        bool ok = false;
        if (found) {
            if (target.source_kind == PluginSourceKind::OfficialGoldHenZip) {
                ok = download_and_install_official_plugins_zip(msg);
            } else {
                ok = download_and_install_standalone_plugin(target, msg);
            }
        }
        set_progress(false, 1.0f, "", msg, !ok);
        send_ps4_notification("PKGi+ Ultimate: " + msg);
        task_running_.store(false);
    });
}

void GoldHenManager::install_60fps_preset_async() {
    std::lock_guard<std::mutex> wl(worker_mu_);
    if (worker_.joinable()) worker_.join();
    if (task_running_.exchange(true)) return;
    cancel_flag_.store(false);
    worker_ = std::thread([this]() {
        std::string m1, m2;
        bool ok1 = download_and_install_official_plugins_zip(m1);
        bool ok2 = false;
        if (ok1 && !cancel_flag_.load()) {
            set_plugin_enabled_in_ini("game_patch.prx", true);
            set_plugin_enabled_in_ini("fliprate_remover.prx", true);
            ok2 = download_and_install_patches_zip(m2);
        }
        std::string summary = (ok1 && ok2)
                                  ? ("60 FPS Pack Active! Enabled game_patch + fliprate_remover & installed " +
                                     std::to_string(total_patch_count()) + " patches")
                                  : (!ok1 ? m1 : m2);
        set_progress(false, 1.0f, "", summary, !(ok1 && ok2));
        send_ps4_notification("PKGi+ Ultimate: " + summary);
        task_running_.store(false);
    });
}

void GoldHenManager::update_patches_pack_async() {
    std::lock_guard<std::mutex> wl(worker_mu_);
    if (worker_.joinable()) worker_.join();
    if (task_running_.exchange(true)) return;
    cancel_flag_.store(false);
    worker_ = std::thread([this]() {
        std::string msg;
        bool ok = download_and_install_patches_zip(msg);
        set_progress(false, 1.0f, "", msg, !ok);
        send_ps4_notification("PKGi+ Ultimate: " + msg);
        task_running_.store(false);
    });
}

void GoldHenManager::update_cheats_pack_async() {
    std::lock_guard<std::mutex> wl(worker_mu_);
    if (worker_.joinable()) worker_.join();
    if (task_running_.exchange(true)) return;
    cancel_flag_.store(false);
    worker_ = std::thread([this]() {
        std::string msg;
        bool ok = download_and_install_cheats_zip(msg);
        set_progress(false, 1.0f, "", msg, !ok);
        send_ps4_notification("PKGi+ Ultimate: " + msg);
        task_running_.store(false);
    });
}

void GoldHenManager::update_everything_async() {
    std::lock_guard<std::mutex> wl(worker_mu_);
    if (worker_.joinable()) worker_.join();
    if (task_running_.exchange(true)) return;
    cancel_flag_.store(false);
    worker_ = std::thread([this]() {
        std::string m1, m2, m3;
        bool ok1 = download_and_install_official_plugins_zip(m1);
        if (ok1 && !cancel_flag_.load()) {
            auto list = plugins();
            for (const auto& p : list) {
                if (cancel_flag_.load()) break;
                if (p.source_kind == PluginSourceKind::StandalonePrx) {
                    std::string tmp;
                    download_and_install_standalone_plugin(p, tmp);
                }
            }
        }
        bool ok2 = !cancel_flag_.load() && download_and_install_patches_zip(m2);
        bool ok3 = !cancel_flag_.load() && download_and_install_cheats_zip(m3);

        std::string summary = "Updated ALL: " + std::to_string(installed_plugin_count()) + " plugins, " +
                              std::to_string(total_patch_count()) + " 60FPS patches, " +
                              std::to_string(total_cheat_count()) + " game cheats";
        bool any_fail = !(ok1 && ok2 && ok3);
        if (any_fail) {
            summary = !ok1 ? m1 : (!ok2 ? m2 : m3);
        }
        set_progress(false, 1.0f, "", summary, any_fail);
        send_ps4_notification("PKGi+ Ultimate: " + summary);
        task_running_.store(false);
    });
}

} // namespace pkgi
