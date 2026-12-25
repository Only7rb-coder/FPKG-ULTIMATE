#pragma once

#include "pkgi/catalog/catalog_manager.hpp"
#include "pkgi/core/types.hpp"
#include "pkgi/download/download_manager.hpp"
#include "pkgi/goldhen/goldhen_manager.hpp"
#include "pkgi/input/input_manager.hpp"
#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/image_cache.hpp"
#include "pkgi/storage/local_database.hpp"
#include "pkgi/storage/settings_manager.hpp"
#include "pkgi/ui/renderer.hpp"
#include "pkgi/ui/virtual_keyboard.hpp"

#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace pkgi {

enum class FocusZone : uint8_t {
    Sidebar = 0,
    MainContent
};

enum class SettingsTab : uint8_t {
    Theme = 0,
    Network,
    Catalogs,
    CustomSources,
    Downloads,
    StorageCache,
    AppInfo,
    DebugLogs,
    COUNT
};

enum class CheatsSubTab : uint8_t {
    Patches60Fps = 0,
    CheatManager,
    COUNT
};

class Application {
public:
    Application(const std::string& data_root, const std::string& asset_root);
    ~Application();

    bool init(bool headless = false, bool allow_localhost = false);
    void shutdown();

    // Runs main PS4/host interactive loop until quit.
    int run();

    // Single-step hooks for deterministic testing & headless screenshot capture.
    void dispatch_action(NavAction action);
    void update(float dt_sec);
    void render_frame();

    // Accessors for testing and automation
    CatalogManager& catalog() { return catalog_; }
    DownloadManager& downloads() { return downloads_; }
    GoldHenManager& goldhen() { return goldhen_; }
    SettingsManager& settings() { return settings_; }
    UiRenderer& renderer() { return ui_; }

    int sidebar_index() const { return sidebar_idx_; }
    FocusZone focus_zone() const { return focus_zone_; }
    PrimaryScreen current_screen() const { return current_screen_; }
    CategoryId current_category() const { return current_category_; }
    ViewMode view_mode() const { return view_mode_; }
    bool is_details_open() const { return details_open_; }
    bool is_options_open() const { return options_open_; }
    SettingsTab settings_tab() const { return settings_tab_; }
    std::size_t visible_catalog_count() const { return displayed_entries_.size(); }

    void refresh_catalog_view();
    void refresh_goldhen_views();
    void show_toast(const std::string& msg, bool is_error = false);

private:
    static constexpr int kSidebarCatalogCount = static_cast<int>(CategoryId::COUNT); // 14
    static constexpr int kSidebarPluginsIdx = kSidebarCatalogCount;                  // 14
    static constexpr int kSidebarCheatsIdx = kSidebarCatalogCount + 1;               // 15
    static constexpr int kSidebarSyncIdx = kSidebarCatalogCount + 2;                 // 16
    static constexpr int kSidebarSettingsIdx = kSidebarCatalogCount + 3;             // 17
    static constexpr int kSidebarTotalCount = kSidebarCatalogCount + 4;              // 18

    void activate_sidebar_index(int idx);
    void handle_sidebar_action(NavAction action);
    void handle_catalog_action(NavAction action);
    void handle_downloads_action(NavAction action);
    void handle_plugins_action(NavAction action);
    void handle_cheats_action(NavAction action);
    void handle_cheat_modal_action(NavAction action);
    void handle_sync_action(NavAction action);
    void handle_settings_action(NavAction action);
    void handle_details_action(NavAction action);
    void handle_options_action(NavAction action);

    void open_search_keyboard();
    void open_cheats_search_keyboard();
    void open_add_custom_source_flow();
    void import_sources_from_usb_or_data();
    void run_network_self_test();
    void cycle_sort();
    void cycle_region_filter();

    // Rendering helpers
    void render_sidebar(const ThemePalette& theme);
    void render_header(const ThemePalette& theme);
    void render_footer_hints(const ThemePalette& theme);
    void render_catalog_view(const ThemePalette& theme);
    void render_catalog_grid(const ThemePalette& theme, int x, int y, int w, int h);
    void render_catalog_list(const ThemePalette& theme, int x, int y, int w, int h);
    void render_downloads_view(const ThemePalette& theme);
    void render_plugins_view(const ThemePalette& theme);
    void render_cheats_view(const ThemePalette& theme);
    void render_cheat_modal(const ThemePalette& theme);
    void render_sync_view(const ThemePalette& theme);
    void render_settings_view(const ThemePalette& theme);
    void render_details_modal(const ThemePalette& theme);
    void render_options_modal(const ThemePalette& theme);
    void render_toast(const ThemePalette& theme);

    std::string data_root_;
    std::string asset_root_;

    SettingsManager settings_;
    LocalDatabase db_;
    HttpClient http_;
    CatalogManager catalog_;
    DownloadManager downloads_;
    GoldHenManager goldhen_;
    ImageCache images_;
    UiRenderer ui_;
    InputManager input_;
    VirtualKeyboard vkbd_;

    bool initialized_ = false;
    bool quit_requested_ = false;
    bool auto_sync_allowed_ = false; // Disabled in headless/screenshot mode unless --sync-live

    // Navigation state
    FocusZone focus_zone_ = FocusZone::Sidebar;
    int sidebar_idx_ = static_cast<int>(CategoryId::Homebrew); // Start on populated Homebrew section
    PrimaryScreen current_screen_ = PrimaryScreen::Catalog;
    CategoryId current_category_ = CategoryId::Homebrew;
    ViewMode view_mode_ = ViewMode::Grid;
    FilterOptions filter_{};

    // Catalog view state
    std::vector<CatalogEntry> displayed_entries_;
    int catalog_sel_ = 0;
    float catalog_scroll_y_ = 0.0f;
    float catalog_target_scroll_y_ = 0.0f;
    std::size_t last_total_entries_ = 0;

    // Downloads view state
    int download_sel_ = 0;
    int download_scroll_ = 0;

    // Sync view state
    int sync_sel_ = 0;
    int sync_scroll_ = 0;

    // GoldHEN Plugins & Cheat Manager view state
    int plugin_sel_ = 0;
    int plugin_scroll_ = 0;
    CheatsSubTab cheats_subtab_ = CheatsSubTab::Patches60Fps;
    std::string cheats_search_;
    bool patches_only_60fps_ = false;
    int patch_sel_ = 0;
    int patch_scroll_ = 0;
    int cheat_sel_ = 0;
    int cheat_scroll_ = 0;
    std::vector<GamePatchItem> displayed_patches_;
    std::vector<CheatGameEntry> displayed_cheats_;
    bool cheat_modal_open_ = false;
    CheatGameEntry cheat_modal_entry_;
    std::vector<CheatModLine> cheat_modal_mods_;
    std::string cheat_modal_credits_;
    std::string cheat_modal_process_;
    int cheat_modal_scroll_ = 0;
    bool goldhen_was_busy_ = false;

    // Settings view state
    SettingsTab settings_tab_ = SettingsTab::Theme;
    int settings_row_ = 0;
    int custom_src_scroll_ = 0;
    int log_scroll_ = 0;
    std::string net_test_status_;
    std::thread net_test_thread_;
    std::atomic<bool> net_test_running_{false};
    bool net_test_was_running_ = false;
    bool net_test_ok_ = false;

    // Details modal state
    bool details_open_ = false;
    CatalogEntry details_entry_;
    int details_btn_idx_ = 0; // 0=Download, 1=Favorite, 2=Close

    // Options context menu modal state
    bool options_open_ = false;
    int options_sel_ = 0;

    // Custom source multi-step creation state
    std::string pending_custom_name_;
    CategoryId pending_custom_cat_ = CategoryId::Homebrew;

    // Cached storage info refreshed periodically
    StorageInfo storage_info_{};
    float storage_refresh_timer_ = 0.0f;

    // Toast notification
    std::string toast_msg_;
    bool toast_is_error_ = false;
    float toast_timer_ = 0.0f;
};

} // namespace pkgi
