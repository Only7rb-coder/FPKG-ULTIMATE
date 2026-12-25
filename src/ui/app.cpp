#include "pkgi/ui/app.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "pkgi/core/ps4_notify.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pkgi {

namespace {

constexpr int kSidebarW = 320;
constexpr int kHeaderH  = 92;
constexpr int kFooterH  = 58;
constexpr int kMainX    = kSidebarW;
constexpr int kMainW    = UiRenderer::kLogicalWidth - kSidebarW; // 1600
constexpr int kContentY = kHeaderH + 6;
constexpr int kContentH = UiRenderer::kLogicalHeight - kHeaderH - kFooterH - 12; // 918

const char* settings_tab_name(SettingsTab tab) {
    switch (tab) {
        case SettingsTab::Theme:         return "Theme";
        case SettingsTab::Network:       return "Network";
        case SettingsTab::Catalogs:      return "Catalogs";
        case SettingsTab::CustomSources: return "Custom JSON";
        case SettingsTab::Downloads:     return "Downloads";
        case SettingsTab::StorageCache:  return "Storage & Cache";
        case SettingsTab::AppInfo:       return "App Info";
        case SettingsTab::DebugLogs:     return "Debug Logs";
        default:                         return "Settings";
    }
}

SDL_Color accent_for_category(CategoryId cat, const ThemePalette& theme) {
    switch (cat) {
        case CategoryId::PS1:
        case CategoryId::PS2:
        case CategoryId::PSP:          return {99, 102, 241, 255};
        case CategoryId::Games:        return theme.accent_primary;
        case CategoryId::Homebrew:     return theme.accent_secondary;
        case CategoryId::Emulators:    return {56, 189, 248, 255};
        case CategoryId::DLC:
        case CategoryId::Updates:      return {168, 85, 247, 255};
        case CategoryId::Favorites:    return {245, 158, 11, 255};
        case CategoryId::Downloads:    return theme.status_ok;
        default:                       return theme.accent_primary;
    }
}

} // namespace

Application::Application(const std::string& data_root, const std::string& asset_root)
    : data_root_(data_root),
      asset_root_(asset_root),
      settings_(data_root),
      db_(data_root),
      http_(),
      catalog_(db_, settings_, http_),
      downloads_(db_, settings_, http_),
#if defined(__PS4__)
      goldhen_("/data/GoldHEN", settings_, http_),
#else
      goldhen_(fs::join_path(data_root, "GoldHEN"), settings_, http_),
#endif
      images_(fs::join_path(fs::join_path(data_root, "cache"), "images"), settings_, http_) {}

Application::~Application() {
    shutdown();
}

bool Application::init(bool headless, bool allow_localhost) {
    if (initialized_) return true;

    if (!fs::mkdir_p(data_root_)) {
        std::fprintf(stderr, "Failed to create data directory: %s\n", data_root_.c_str());
        return false;
    }
    Logger::instance().init(fs::join_path(data_root_, "pkgi_ultimate.log"), false);
    Logger::instance().info("App", "Starting PKGi+ Ultimate v1.0.0 (data=" + data_root_ + ")");

    initialized_ = true; // Allows shutdown() to clean up partially initialized subsystems.
    settings_.load();

    if (!db_.init() || !http_.init()) {
        Logger::instance().error("App", "Failed to initialize local database or HTTP backend");
        shutdown();
        return false;
    }
    catalog_.init(allow_localhost);
    downloads_.start(allow_localhost);
#if defined(__PS4__)
    send_ps4_notification("PKGi+ Ultimate: loading GoldHEN manager...");
#endif
    goldhen_.init();

    if (!ui_.init(asset_root_, headless)) {
        Logger::instance().error("App", "UiRenderer initialization failed");
#if defined(__PS4__)
        send_ps4_notification("PKGi+ Ultimate: UI initialization failed; check log");
#endif
        shutdown();
        return false;
    }
    images_.start();
    input_.init();

    AppSettings cfg = settings_.get();
    view_mode_ = cfg.default_view;

    storage_info_ = fs::query_storage_info(data_root_, db_.cache_root(), cfg.download_dir);
    activate_sidebar_index(sidebar_idx_);
    refresh_catalog_view();
    refresh_goldhen_views();

    // Auto-sync on first run or stale cache only in interactive mode.
    auto_sync_allowed_ = !headless && cfg.auto_update_catalogs;
    if (auto_sync_allowed_) {
        catalog_.check_auto_sync();
    }
    if (!headless) {
        send_ps4_notification("PKGi+ Ultimate Ready (" +
                              std::to_string(catalog_.total_entry_count()) + " cached items)");
    }

    return true;
}

void Application::shutdown() {
    if (!initialized_) return;
    if (net_test_thread_.joinable()) {
        net_test_thread_.join();
    }
    catalog_.shutdown();
    downloads_.stop();
    goldhen_.shutdown();
    images_.stop(); // Must run before ui_.shutdown() -> SDL_Quit()
    input_.shutdown();
    ui_.shutdown();
    http_.shutdown();
    Logger::instance().info("App", "Shutdown complete");
    Logger::instance().shutdown();
    initialized_ = false;
}

int Application::run() {
    if (!initialized_) return 1;
    Logger::instance().info("App", "Entering UI event/render loop");
    uint32_t last_ticks = SDL_GetTicks();
    bool first_frame = true;

    while (!quit_requested_) {
        uint32_t now = SDL_GetTicks();
        float dt = static_cast<float>(now - last_ticks) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        last_ticks = now;

        auto actions = input_.poll(now);
        for (NavAction act : actions) {
            if (act == NavAction::Quit) {
                quit_requested_ = true;
                break;
            }
            dispatch_action(act);
        }

        update(dt);
        render_frame();
        if (first_frame) {
            first_frame = false;
            Logger::instance().info("App", "First UI frame completed");
#if defined(__PS4__)
            send_ps4_notification("PKGi+ Ultimate: first UI frame rendered");
#endif
        }

        uint32_t frame_ms = SDL_GetTicks() - now;
        if (frame_ms < 16) {
            SDL_Delay(16 - frame_ms);
        }
    }
    return 0;
}

void Application::show_toast(const std::string& msg, bool is_error) {
    toast_msg_ = msg;
    toast_is_error_ = is_error;
    toast_timer_ = 3.5f;
}

void Application::refresh_catalog_view() {
    displayed_entries_ = catalog_.query(current_category_, filter_);
    last_total_entries_ = catalog_.total_entry_count();
    if (displayed_entries_.empty()) {
        catalog_sel_ = 0;
        catalog_scroll_y_ = 0.0f;
        catalog_target_scroll_y_ = 0.0f;
        return;
    }
    if (catalog_sel_ < 0) catalog_sel_ = 0;
    if (catalog_sel_ >= static_cast<int>(displayed_entries_.size())) {
        catalog_sel_ = static_cast<int>(displayed_entries_.size()) - 1;
    }
    // Clamp scroll offset to the newly filtered viewport so the list never goes blank.
    const int cols = (view_mode_ == ViewMode::Grid) ? 4 : 1;
    const int stride = (view_mode_ == ViewMode::Grid) ? (286 + 22) : (74 + 10);
    const int total_rows = (static_cast<int>(displayed_entries_.size()) + cols - 1) / cols;
    const float max_scroll = std::max(0.0f, static_cast<float>(total_rows * stride - (kContentH - 12)));
    if (catalog_target_scroll_y_ > max_scroll) catalog_target_scroll_y_ = max_scroll;
    if (catalog_scroll_y_ > max_scroll) catalog_scroll_y_ = max_scroll;
}

void Application::refresh_goldhen_views() {
    displayed_patches_ = goldhen_.query_patches(cheats_search_, patches_only_60fps_);
    if (displayed_patches_.empty()) {
        patch_sel_ = 0;
        patch_scroll_ = 0;
    } else if (patch_sel_ >= static_cast<int>(displayed_patches_.size())) {
        patch_sel_ = static_cast<int>(displayed_patches_.size()) - 1;
    }

    displayed_cheats_ = goldhen_.query_cheats(cheats_search_);
    if (displayed_cheats_.empty()) {
        cheat_sel_ = 0;
        cheat_scroll_ = 0;
    } else if (cheat_sel_ >= static_cast<int>(displayed_cheats_.size())) {
        cheat_sel_ = static_cast<int>(displayed_cheats_.size()) - 1;
    }
}

void Application::activate_sidebar_index(int idx) {
    sidebar_idx_ = std::max(0, std::min(kSidebarTotalCount - 1, idx));
    if (sidebar_idx_ == kSidebarPluginsIdx) {
        current_screen_ = PrimaryScreen::Plugins;
        goldhen_.refresh_local_state();
    } else if (sidebar_idx_ == kSidebarCheatsIdx) {
        current_screen_ = PrimaryScreen::Cheats;
        goldhen_.refresh_local_state();
        refresh_goldhen_views();
    } else if (sidebar_idx_ == kSidebarSyncIdx) {
        current_screen_ = PrimaryScreen::CatalogSync;
    } else if (sidebar_idx_ == kSidebarSettingsIdx) {
        current_screen_ = PrimaryScreen::Settings;
    } else {
        CategoryId cat = static_cast<CategoryId>(sidebar_idx_);
        current_category_ = cat;
        if (cat == CategoryId::Downloads) {
            current_screen_ = PrimaryScreen::Downloads;
        } else {
            current_screen_ = PrimaryScreen::Catalog;
            catalog_sel_ = 0;
            catalog_scroll_y_ = 0.0f;
            catalog_target_scroll_y_ = 0.0f;
            refresh_catalog_view();
        }
    }
}

void Application::update(float dt_sec) {
    // Refresh catalog view automatically when background sync completes/adds entries
    std::size_t now_total = catalog_.total_entry_count();
    if (now_total != last_total_entries_ && current_screen_ == PrimaryScreen::Catalog) {
        refresh_catalog_view();
    }

    if (auto_sync_allowed_) {
        catalog_.check_auto_sync();
    }

    // Surface background network test result on the UI thread.
    if (net_test_was_running_ && !net_test_running_.load()) {
        net_test_was_running_ = false;
        if (net_test_ok_) {
            show_toast("Connectivity OK: GitHub reachable (" + http_.local_ip_address() + ")");
            send_ps4_notification("PKGi+ Ultimate: Network Test OK (" + http_.local_ip_address() + ")");
        } else {
            show_toast("Network test failed: " + net_test_status_, true);
        }
    }

    // Detect GoldHEN async worker completion -> refresh lists & notify user
    bool gh_busy = goldhen_.is_busy();
    if (goldhen_was_busy_ && !gh_busy) {
        refresh_goldhen_views();
        auto gp = goldhen_.task_progress();
        if (!gp.last_message.empty()) {
            show_toast(gp.last_message, gp.last_error);
        }
    }
    goldhen_was_busy_ = gh_busy;

    // Smooth scroll interpolation
    if (settings_.get().smooth_animations) {
        float alpha = std::min(1.0f, dt_sec * 14.0f);
        catalog_scroll_y_ += (catalog_target_scroll_y_ - catalog_scroll_y_) * alpha;
    } else {
        catalog_scroll_y_ = catalog_target_scroll_y_;
    }

    // Periodic storage space refresh (every 3 seconds)
    storage_refresh_timer_ += dt_sec;
    if (storage_refresh_timer_ >= 3.0f) {
        storage_refresh_timer_ = 0.0f;
        storage_info_ = fs::query_storage_info(data_root_, db_.cache_root(), settings_.get().download_dir);
    }

    if (toast_timer_ > 0.0f) {
        toast_timer_ = std::max(0.0f, toast_timer_ - dt_sec);
    }

    images_.pump_uploads(ui_.sdl_renderer(), 3);
}

void Application::dispatch_action(NavAction action) {
    if (action == NavAction::None) return;

    // Modal priority: VirtualKeyboard -> Options Menu -> Details Modal -> Main Screen
    if (vkbd_.is_open()) {
        vkbd_.handle_action(action);
        return;
    }
    if (options_open_) {
        handle_options_action(action);
        return;
    }
    if (cheat_modal_open_) {
        handle_cheat_modal_action(action);
        return;
    }
    if (details_open_) {
        handle_details_action(action);
        return;
    }

    // Global L1/R1 category or tab navigation
    if (current_screen_ == PrimaryScreen::Cheats && focus_zone_ == FocusZone::MainContent) {
        if (action == NavAction::L1 || action == NavAction::R1) {
            int t = (static_cast<int>(cheats_subtab_) + 1) % static_cast<int>(CheatsSubTab::COUNT);
            cheats_subtab_ = static_cast<CheatsSubTab>(t);
            refresh_goldhen_views();
            return;
        }
    } else if (current_screen_ == PrimaryScreen::Settings && focus_zone_ == FocusZone::MainContent) {
        if (action == NavAction::L1) {
            int t = (static_cast<int>(settings_tab_) - 1 + static_cast<int>(SettingsTab::COUNT)) %
                    static_cast<int>(SettingsTab::COUNT);
            settings_tab_ = static_cast<SettingsTab>(t);
            settings_row_ = 0;
            custom_src_scroll_ = 0;
            return;
        }
        if (action == NavAction::R1) {
            int t = (static_cast<int>(settings_tab_) + 1) % static_cast<int>(SettingsTab::COUNT);
            settings_tab_ = static_cast<SettingsTab>(t);
            settings_row_ = 0;
            custom_src_scroll_ = 0;
            return;
        }
    } else if (action == NavAction::L1) {
        int next = (sidebar_idx_ - 1 + kSidebarCatalogCount) % kSidebarCatalogCount;
        activate_sidebar_index(next);
        return;
    } else if (action == NavAction::R1) {
        int next = (sidebar_idx_ + 1) % kSidebarCatalogCount;
        activate_sidebar_index(next);
        return;
    }

    if (action == NavAction::Options) {
        options_open_ = true;
        options_sel_ = 0;
        return;
    }

    if (focus_zone_ == FocusZone::Sidebar) {
        handle_sidebar_action(action);
        return;
    }

    switch (current_screen_) {
        case PrimaryScreen::Catalog:     handle_catalog_action(action); break;
        case PrimaryScreen::Downloads:   handle_downloads_action(action); break;
        case PrimaryScreen::Plugins:     handle_plugins_action(action); break;
        case PrimaryScreen::Cheats:      handle_cheats_action(action); break;
        case PrimaryScreen::CatalogSync: handle_sync_action(action); break;
        case PrimaryScreen::Settings:    handle_settings_action(action); break;
    }
}

void Application::handle_sidebar_action(NavAction action) {
    switch (action) {
        case NavAction::Up:
            activate_sidebar_index((sidebar_idx_ - 1 + kSidebarTotalCount) % kSidebarTotalCount);
            break;
        case NavAction::Down:
            activate_sidebar_index((sidebar_idx_ + 1) % kSidebarTotalCount);
            break;
        case NavAction::Right:
        case NavAction::Confirm:
            focus_zone_ = FocusZone::MainContent;
            break;
        case NavAction::Triangle:
            if (current_screen_ == PrimaryScreen::Catalog) open_search_keyboard();
            else if (current_screen_ == PrimaryScreen::Plugins) {
                goldhen_.update_all_plugins_async();
                show_toast("Downloading latest GoldHEN Plugins from GitHub...");
            } else if (current_screen_ == PrimaryScreen::Cheats) {
                open_cheats_search_keyboard();
            }
            else if (current_screen_ == PrimaryScreen::CatalogSync) {
                catalog_.start_sync_all_async();
                show_toast("Synchronizing all enabled JSON catalogs...");
            }
            break;
        default:
            break;
    }
}

void Application::handle_catalog_action(NavAction action) {
    const int count = static_cast<int>(displayed_entries_.size());
    const int cols = (view_mode_ == ViewMode::Grid) ? 4 : 1;

    switch (action) {
        case NavAction::Back:
            if (!filter_.search_query.empty() || !filter_.region_filter.empty()) {
                filter_.search_query.clear();
                filter_.region_filter.clear();
                refresh_catalog_view();
                show_toast("Cleared active search & region filters");
            } else {
                focus_zone_ = FocusZone::Sidebar;
            }
            break;

        case NavAction::Left:
            if (count == 0 || (catalog_sel_ % cols == 0)) {
                focus_zone_ = FocusZone::Sidebar;
            } else {
                catalog_sel_--;
            }
            break;

        case NavAction::Right:
            if (count > 0 && catalog_sel_ + 1 < count) {
                catalog_sel_++;
            }
            break;

        case NavAction::Up:
            if (count > 0 && catalog_sel_ - cols >= 0) {
                catalog_sel_ -= cols;
            }
            break;

        case NavAction::Down:
            if (count > 0) {
                catalog_sel_ = std::min(count - 1, catalog_sel_ + cols);
            }
            break;

        case NavAction::Confirm:
            if (count > 0 && catalog_sel_ >= 0 && catalog_sel_ < count) {
                details_entry_ = displayed_entries_[static_cast<std::size_t>(catalog_sel_)];
                details_open_ = true;
                details_btn_idx_ = 0;
                catalog_.record_viewed(details_entry_.uid);
            }
            break;

        case NavAction::Square:
            if (count > 0 && catalog_sel_ >= 0 && catalog_sel_ < count) {
                const auto& e = displayed_entries_[static_cast<std::size_t>(catalog_sel_)];
                bool fav = catalog_.toggle_favorite(e.uid);
                show_toast(fav ? ("Added '" + e.name + "' to Favorites") : ("Removed '" + e.name + "' from Favorites"));
                if (current_category_ == CategoryId::Favorites) {
                    refresh_catalog_view();
                }
            }
            break;

        case NavAction::Triangle:
            open_search_keyboard();
            break;

        case NavAction::L2:
            cycle_sort();
            break;

        case NavAction::R2:
            view_mode_ = (view_mode_ == ViewMode::Grid) ? ViewMode::List : ViewMode::Grid;
            catalog_scroll_y_ = 0.0f;
            catalog_target_scroll_y_ = 0.0f;
            show_toast(view_mode_ == ViewMode::Grid ? "Switched to Grid View" : "Switched to List View");
            break;

        default:
            break;
    }

    // Update target scroll to keep focused card/row comfortably inside viewport
    if (count > 0) {
        if (view_mode_ == ViewMode::Grid) {
            int row = catalog_sel_ / 4;
            int row_stride = 286 + 22;
            float item_top = static_cast<float>(row * row_stride);
            float item_bot = item_top + 286.0f;
            if (item_top < catalog_target_scroll_y_) {
                catalog_target_scroll_y_ = item_top;
            } else if (item_bot > catalog_target_scroll_y_ + static_cast<float>(kContentH - 12)) {
                catalog_target_scroll_y_ = item_bot - static_cast<float>(kContentH - 12);
            }
        } else {
            int row_stride = 74 + 10;
            float item_top = static_cast<float>(catalog_sel_ * row_stride);
            float item_bot = item_top + 74.0f;
            if (item_top < catalog_target_scroll_y_) {
                catalog_target_scroll_y_ = item_top;
            } else if (item_bot > catalog_target_scroll_y_ + static_cast<float>(kContentH - 12)) {
                catalog_target_scroll_y_ = item_bot - static_cast<float>(kContentH - 12);
            }
        }
        if (catalog_target_scroll_y_ < 0.0f) catalog_target_scroll_y_ = 0.0f;
    }
}

void Application::handle_downloads_action(NavAction action) {
    auto tasks = downloads_.tasks();
    int count = static_cast<int>(tasks.size());
    if (download_sel_ >= count) download_sel_ = std::max(0, count - 1);

    switch (action) {
        case NavAction::Back:
        case NavAction::Left:
            focus_zone_ = FocusZone::Sidebar;
            break;
        case NavAction::Up:
            if (download_sel_ > 0) download_sel_--;
            break;
        case NavAction::Down:
            if (download_sel_ + 1 < count) download_sel_++;
            break;
        case NavAction::Confirm:
            if (count > 0) {
                const auto& t = tasks[static_cast<std::size_t>(download_sel_)];
                if (t.state == DownloadState::Downloading || t.state == DownloadState::Queued) {
                    downloads_.pause(t.task_id);
                    show_toast("Paused: " + t.name);
                } else if (t.state == DownloadState::Paused) {
                    downloads_.resume(t.task_id);
                    show_toast("Resumed: " + t.name);
                } else if (t.state == DownloadState::Failed || t.state == DownloadState::Cancelled) {
                    downloads_.retry(t.task_id);
                    show_toast("Retrying: " + t.name);
                }
            }
            break;
        case NavAction::Square:
            if (count > 0) {
                const auto& t = tasks[static_cast<std::size_t>(download_sel_)];
                if (t.state == DownloadState::Downloading || t.state == DownloadState::Queued ||
                    t.state == DownloadState::Paused) {
                    downloads_.cancel(t.task_id);
                    show_toast("Cancelled: " + t.name);
                } else {
                    downloads_.remove_history_entry(t.task_id);
                    show_toast("Removed from history");
                }
            }
            break;
        case NavAction::Triangle:
            downloads_.clear_completed_history();
            show_toast("Cleared completed/cancelled download history");
            break;
        default:
            break;
    }
}

void Application::handle_sync_action(NavAction action) {
    auto srcs = catalog_.sources();
    int count = static_cast<int>(srcs.size());
    if (sync_sel_ >= count) sync_sel_ = std::max(0, count - 1);

    switch (action) {
        case NavAction::Back:
        case NavAction::Left:
            focus_zone_ = FocusZone::Sidebar;
            break;
        case NavAction::Up:
            if (sync_sel_ > 0) sync_sel_--;
            break;
        case NavAction::Down:
            if (sync_sel_ + 1 < count) sync_sel_++;
            break;
        case NavAction::Confirm:
            if (count > 0) {
                const auto& s = srcs[static_cast<std::size_t>(sync_sel_)];
                if (!s.enabled) {
                    show_toast("Enable source first with [[]]", true);
                } else {
                    catalog_.start_sync_source_async(s.id);
                    show_toast("Updating " + s.display_name + "...");
                }
            }
            break;
        case NavAction::Triangle:
            catalog_.start_sync_all_async();
            show_toast("Synchronizing all enabled JSON catalogs...");
            break;
        case NavAction::Square:
            if (count > 0) {
                const auto& s = srcs[static_cast<std::size_t>(sync_sel_)];
                catalog_.set_source_enabled(s.id, !s.enabled);
                show_toast((!s.enabled ? "Enabled " : "Disabled ") + s.display_name);
            }
            break;
        case NavAction::L2:
            open_add_custom_source_flow();
            break;
        case NavAction::R2:
            if (count > 0) {
                const auto& s = srcs[static_cast<std::size_t>(sync_sel_)];
                std::string err;
                if (catalog_.remove_custom_source(s.id, err)) {
                    show_toast("Removed custom source: " + s.display_name);
                } else {
                    show_toast(err, true);
                }
            }
            break;
        default:
            break;
    }
}

void Application::handle_settings_action(NavAction action) {
    AppSettings cfg = settings_.get();

    auto row_count_for_tab = [&]() -> int {
        switch (settings_tab_) {
            case SettingsTab::Theme:         return 3;
            case SettingsTab::Network:       return 5;
            case SettingsTab::Catalogs:      return 5;
            case SettingsTab::CustomSources: return 2 + static_cast<int>(catalog_.sources().size());
            case SettingsTab::Downloads:     return 4;
            case SettingsTab::StorageCache:  return 3;
            case SettingsTab::AppInfo:       return 1;
            case SettingsTab::DebugLogs:     return 2;
            default:                         return 1;
        }
    };

    int rows = row_count_for_tab();
    if (settings_row_ >= rows) settings_row_ = std::max(0, rows - 1);

    switch (action) {
        case NavAction::Back:
        case NavAction::Left:
            focus_zone_ = FocusZone::Sidebar;
            break;
        case NavAction::Up:
            if (settings_tab_ == SettingsTab::DebugLogs && log_scroll_ > 0) {
                log_scroll_--;
            } else if (settings_row_ > 0) {
                settings_row_--;
            }
            break;
        case NavAction::Down:
            if (settings_tab_ == SettingsTab::DebugLogs && settings_row_ == 1) {
                log_scroll_++;
            } else if (settings_row_ + 1 < rows) {
                settings_row_++;
            }
            break;
        case NavAction::Confirm:
        case NavAction::Right: {
            bool changed = false;
            if (settings_tab_ == SettingsTab::Theme) {
                if (settings_row_ == 0) {
                    cfg.theme = static_cast<ThemePreset>((static_cast<int>(cfg.theme) + 1) % 3);
                    changed = true;
                } else if (settings_row_ == 1) {
                    cfg.default_view = (cfg.default_view == ViewMode::Grid) ? ViewMode::List : ViewMode::Grid;
                    view_mode_ = cfg.default_view;
                    changed = true;
                } else if (settings_row_ == 2) {
                    cfg.smooth_animations = !cfg.smooth_animations;
                    changed = true;
                }
            } else if (settings_tab_ == SettingsTab::Network) {
                if (settings_row_ == 0) {
                    static constexpr int kT[] = {5, 10, 15, 30, 60};
                    int idx = 0;
                    for (int i = 0; i < 5; ++i) if (kT[i] == cfg.connect_timeout_sec) idx = i;
                    cfg.connect_timeout_sec = kT[(idx + 1) % 5];
                    changed = true;
                } else if (settings_row_ == 1) {
                    static constexpr int kT[] = {15, 30, 60, 120};
                    int idx = 0;
                    for (int i = 0; i < 4; ++i) if (kT[i] == cfg.transfer_timeout_sec) idx = i;
                    cfg.transfer_timeout_sec = kT[(idx + 1) % 4];
                    changed = true;
                } else if (settings_row_ == 2) {
                    cfg.max_retries = (cfg.max_retries + 1) % 6;
                    changed = true;
                } else if (settings_row_ == 3) {
                    cfg.verify_tls = !cfg.verify_tls;
                    changed = true;
                } else if (settings_row_ == 4) {
                    run_network_self_test();
                }
            } else if (settings_tab_ == SettingsTab::Catalogs) {
                if (settings_row_ == 0) {
                    cfg.auto_update_catalogs = !cfg.auto_update_catalogs;
                    changed = true;
                } else if (settings_row_ == 1) {
                    static constexpr int kFreq[] = {1, 6, 12, 24, 168};
                    int idx = 0;
                    for (int i = 0; i < 5; ++i) if (kFreq[i] == cfg.update_frequency_hours) idx = i;
                    cfg.update_frequency_hours = kFreq[(idx + 1) % 5];
                    changed = true;
                } else if (settings_row_ == 2) {
                    cfg.auto_sync_on_reconnect = !cfg.auto_sync_on_reconnect;
                    changed = true;
                } else if (settings_row_ == 3) {
                    cfg.max_catalog_json_mb = (cfg.max_catalog_json_mb >= 64) ? 16 : cfg.max_catalog_json_mb * 2;
                    changed = true;
                } else if (settings_row_ == 4) {
                    catalog_.start_sync_all_async();
                    show_toast("Started full catalog synchronization");
                }
            } else if (settings_tab_ == SettingsTab::CustomSources) {
                if (settings_row_ == 0) {
                    open_add_custom_source_flow();
                } else if (settings_row_ == 1) {
                    import_sources_from_usb_or_data();
                } else {
                    auto srcs = catalog_.sources();
                    int si = settings_row_ - 2;
                    if (si >= 0 && si < static_cast<int>(srcs.size())) {
                        catalog_.set_source_enabled(srcs[static_cast<std::size_t>(si)].id,
                                                    !srcs[static_cast<std::size_t>(si)].enabled);
                        show_toast("Toggled source: " + srcs[static_cast<std::size_t>(si)].display_name);
                    }
                }
            } else if (settings_tab_ == SettingsTab::Downloads) {
                if (settings_row_ == 0) {
                    cfg.max_concurrent_downloads = (cfg.max_concurrent_downloads % 4) + 1;
                    changed = true;
                } else if (settings_row_ == 1) {
                    cfg.verify_integrity_hash = !cfg.verify_integrity_hash;
                    changed = true;
                } else if (settings_row_ == 2) {
                    static constexpr uint64_t kRes[] = {128, 256, 512, 1024, 2048};
                    int idx = 0;
                    for (int i = 0; i < 5; ++i) if (kRes[i] == cfg.min_free_space_mb) idx = i;
                    cfg.min_free_space_mb = kRes[(idx + 1) % 5];
                    changed = true;
                } else if (settings_row_ == 3) {
                    std::vector<std::string> targets;
                    targets.push_back(fs::join_path(data_root_, "downloads"));
#if defined(__PS4__)
                    targets.push_back("/data/pkg");
                    for (int u = 0; u < 4; ++u) {
                        std::string mount = "/mnt/usb" + std::to_string(u);
                        if (fs::exists(mount)) {
                            targets.push_back(mount + "/pkg");
                        }
                    }
#else
                    targets.push_back(fs::join_path(data_root_, "pkg"));
#endif
                    std::size_t cur = 0;
                    for (std::size_t i = 0; i < targets.size(); ++i) {
                        if (targets[i] == cfg.download_dir) {
                            cur = i;
                            break;
                        }
                    }
                    cfg.download_dir = targets[(cur + 1) % targets.size()];
                    fs::mkdir_p(cfg.download_dir);
                    storage_info_ = fs::query_storage_info(data_root_, db_.cache_root(), cfg.download_dir);
                    changed = true;
                }
            } else if (settings_tab_ == SettingsTab::StorageCache) {
                if (settings_row_ == 0) {
                    std::size_t n = images_.clear_disk_cache();
                    storage_info_ = fs::query_storage_info(data_root_, db_.cache_root(), cfg.download_dir);
                    show_toast("Cleared image cache (" + std::to_string(n) + " files removed)");
                } else if (settings_row_ == 1) {
                    images_.clear_memory_cache();
                    show_toast("Flushed in-memory texture LRU cache");
                } else if (settings_row_ == 2) {
                    cfg.max_image_cache_mb = (cfg.max_image_cache_mb >= 512) ? 64 : cfg.max_image_cache_mb * 2;
                    changed = true;
                }
            } else if (settings_tab_ == SettingsTab::DebugLogs) {
                if (settings_row_ == 0) {
                    cfg.verbose_debug_logs = !cfg.verbose_debug_logs;
                    changed = true;
                } else if (settings_row_ == 1) {
                    Logger::instance().clear_memory();
                    log_scroll_ = 0;
                    show_toast("Cleared in-memory debug log buffer");
                }
            }
            if (changed) {
                settings_.update(cfg);
                show_toast("Settings saved");
            }
            break;
        }
        case NavAction::Square:
            if (settings_tab_ == SettingsTab::CustomSources && settings_row_ >= 2) {
                auto srcs = catalog_.sources();
                int si = settings_row_ - 2;
                if (si >= 0 && si < static_cast<int>(srcs.size())) {
                    std::string err;
                    if (catalog_.remove_custom_source(srcs[static_cast<std::size_t>(si)].id, err)) {
                        show_toast("Removed custom source");
                    } else {
                        show_toast(err, true);
                    }
                }
            }
            break;
        default:
            break;
    }
}

void Application::handle_details_action(NavAction action) {
    switch (action) {
        case NavAction::Back:
            details_open_ = false;
            break;
        case NavAction::Left:
            details_btn_idx_ = (details_btn_idx_ + 2) % 3;
            break;
        case NavAction::Right:
            details_btn_idx_ = (details_btn_idx_ + 1) % 3;
            break;
        case NavAction::Square: {
            bool fav = catalog_.toggle_favorite(details_entry_.uid);
            show_toast(fav ? "Added to Favorites" : "Removed from Favorites");
            break;
        }
        case NavAction::Confirm:
            if (details_btn_idx_ == 0) {
                std::string err;
                std::string tid = downloads_.enqueue(details_entry_, err);
                if (!tid.empty()) {
                    show_toast("Queued download: " + details_entry_.name);
                    details_open_ = false;
                } else {
                    show_toast(err.empty() ? "Download rejected" : err, true);
                }
            } else if (details_btn_idx_ == 1) {
                bool fav = catalog_.toggle_favorite(details_entry_.uid);
                show_toast(fav ? "Added to Favorites" : "Removed from Favorites");
            } else {
                details_open_ = false;
            }
            break;
        default:
            break;
    }
}

void Application::handle_options_action(NavAction action) {
    constexpr int kOptCount = 7;
    switch (action) {
        case NavAction::Back:
        case NavAction::Options:
            options_open_ = false;
            break;
        case NavAction::Up:
            options_sel_ = (options_sel_ - 1 + kOptCount) % kOptCount;
            break;
        case NavAction::Down:
            options_sel_ = (options_sel_ + 1) % kOptCount;
            break;
        case NavAction::Confirm:
            options_open_ = false;
            switch (options_sel_) {
                case 0: open_search_keyboard(); break;
                case 1: cycle_sort(); break;
                case 2: cycle_region_filter(); break;
                case 3:
                    view_mode_ = (view_mode_ == ViewMode::Grid) ? ViewMode::List : ViewMode::Grid;
                    show_toast(view_mode_ == ViewMode::Grid ? "Switched to Grid View" : "Switched to List View");
                    break;
                case 4:
                    activate_sidebar_index(kSidebarSyncIdx);
                    focus_zone_ = FocusZone::MainContent;
                    break;
                case 5:
                    open_add_custom_source_flow();
                    break;
                case 6:
                    activate_sidebar_index(kSidebarSettingsIdx);
                    focus_zone_ = FocusZone::MainContent;
                    break;
            }
            break;
        default:
            break;
    }
}

void Application::open_search_keyboard() {
    vkbd_.open("Search " + std::string(category_display_name(current_category_)),
               filter_.search_query,
               "Type title, Content ID, firmware, or developer...",
               96,
               [this](const std::string& text) {
                   filter_.search_query = text;
                   catalog_sel_ = 0;
                   catalog_scroll_y_ = 0.0f;
                   catalog_target_scroll_y_ = 0.0f;
                   refresh_catalog_view();
                   if (text.empty()) show_toast("Search cleared");
                   else show_toast("Filtered by: " + text);
               });
}

void Application::open_cheats_search_keyboard() {
    vkbd_.open("Search 60 FPS Patches & Cheats",
               cheats_search_,
               "Type Game Name or CUSA Title ID (e.g. CUSA02557, Bloodborne, 60 FPS)...",
               64,
               [this](const std::string& text) {
                   cheats_search_ = text;
                   patch_sel_ = 0;
                   patch_scroll_ = 0;
                   cheat_sel_ = 0;
                   cheat_scroll_ = 0;
                   refresh_goldhen_views();
                   if (text.empty()) show_toast("Patch/Cheat search cleared");
                   else show_toast("Filtered Patches & Cheats: " + text);
               });
}

void Application::open_add_custom_source_flow() {
    vkbd_.open("Add Custom JSON Source (Step 1/2: Display Name)",
               "",
               "e.g. Community Homebrew Mirror",
               64,
               [this](const std::string& name) {
                   if (name.empty()) {
                       show_toast("Cancelled adding custom source");
                       return;
                   }
                   pending_custom_name_ = name;
                   pending_custom_cat_ = is_catalog_category(current_category_) ? current_category_ : CategoryId::Homebrew;
                   vkbd_.open("Add Custom JSON Source (Step 2/2: HTTPS JSON URL)",
                              "https://",
                              "https://example.com/catalog.json",
                              512,
                              [this](const std::string& url) {
                                  std::string err;
                                  if (catalog_.add_custom_source(pending_custom_name_, pending_custom_cat_, url, err)) {
                                      show_toast("Added custom source: " + pending_custom_name_);
                                      activate_sidebar_index(kSidebarSyncIdx);
                                      focus_zone_ = FocusZone::MainContent;
                                  } else {
                                      show_toast("Invalid source: " + err, true);
                                  }
                              });
               });
}

void Application::import_sources_from_usb_or_data() {
    std::vector<std::string> candidates;
#if defined(__PS4__)
    for (int u = 0; u < 4; ++u) {
        candidates.push_back("/mnt/usb" + std::to_string(u) + "/pkgi_sources.json");
    }
    candidates.push_back("/data/pkgi_sources.json");
#endif
    candidates.push_back(fs::join_path(data_root_, "pkgi_sources.json"));

    std::string found_path;
    for (const auto& p : candidates) {
        if (fs::exists(p)) {
            found_path = p;
            break;
        }
    }
    if (found_path.empty()) {
        show_toast("No pkgi_sources.json found on USB (/mnt/usb0..3) or data folder", true);
        return;
    }

    std::string summary;
    std::size_t added = catalog_.import_sources_from_json_file(found_path, summary);
    show_toast(summary, added == 0);
    if (added > 0) {
        send_ps4_notification("PKGi+ Ultimate: " + summary);
    }
}

void Application::run_network_self_test() {
    if (net_test_running_.load()) {
        show_toast("Network test already in progress");
        return;
    }
    if (!http_.is_network_available()) {
        net_test_status_ = "Offline (no active IP)";
        show_toast("PS4 network interface is offline", true);
        return;
    }
    if (net_test_thread_.joinable()) net_test_thread_.join();

    net_test_running_.store(true);
    net_test_was_running_ = true;
    net_test_status_ = "Testing connectivity...";

    // Never block the UI render thread on network I/O.
    net_test_thread_ = std::thread([this]() {
        AppSettings cfg = settings_.get();
        HttpRequestConfig hcfg;
        hcfg.connect_timeout_sec = std::min(cfg.connect_timeout_sec, 10);
        hcfg.transfer_timeout_sec = 10;
        hcfg.verify_tls = cfg.verify_tls;
        hcfg.max_response_bytes = 256U * 1024U;

        const char* probe_url =
            "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/homebrew.json";
        HttpResponse resp = http_.get_memory(probe_url, hcfg);
        if (resp.ok && (resp.status_code == 200 || resp.status_code == 304)) {
            net_test_status_ = "OK (HTTP " + std::to_string(resp.status_code) + ", " +
                               format_bytes(resp.body.size()) + ")";
            net_test_ok_ = true;
        } else {
            net_test_status_ = "Failed: " +
                               (resp.error.empty() ? ("HTTP " + std::to_string(resp.status_code)) : resp.error);
            net_test_ok_ = false;
        }
        net_test_running_.store(false);
    });
}

void Application::cycle_sort() {
    int next = (static_cast<int>(filter_.sort) + 1) % 6;
    filter_.sort = static_cast<SortField>(next);
    refresh_catalog_view();
    show_toast(std::string("Sort: ") + sort_field_name(filter_.sort));
}

void Application::cycle_region_filter() {
    auto regs = catalog_.available_regions(current_category_);
    if (regs.empty()) {
        filter_.region_filter.clear();
        show_toast("No regions available in this category");
        return;
    }
    if (filter_.region_filter.empty()) {
        filter_.region_filter = regs.front();
    } else {
        auto it = std::find(regs.begin(), regs.end(), filter_.region_filter);
        if (it == regs.end() || (it + 1) == regs.end()) {
            filter_.region_filter.clear();
        } else {
            filter_.region_filter = *(it + 1);
        }
    }
    catalog_sel_ = 0;
    refresh_catalog_view();
    show_toast("Region filter: " + (filter_.region_filter.empty() ? std::string("All") : filter_.region_filter));
}

// ============================================================================
// RENDERING
// ============================================================================

void Application::render_frame() {
    ThemePalette theme = get_theme_palette(settings_.get().theme);
    ui_.begin_frame(theme);

    render_sidebar(theme);
    render_header(theme);

    switch (current_screen_) {
        case PrimaryScreen::Catalog:     render_catalog_view(theme); break;
        case PrimaryScreen::Downloads:   render_downloads_view(theme); break;
        case PrimaryScreen::Plugins:     render_plugins_view(theme); break;
        case PrimaryScreen::Cheats:      render_cheats_view(theme); break;
        case PrimaryScreen::CatalogSync: render_sync_view(theme); break;
        case PrimaryScreen::Settings:    render_settings_view(theme); break;
    }

    render_footer_hints(theme);

    if (details_open_) render_details_modal(theme);
    if (cheat_modal_open_) render_cheat_modal(theme);
    if (options_open_) render_options_modal(theme);
    if (vkbd_.is_open()) vkbd_.render(ui_, theme);
    if (toast_timer_ > 0.0f) render_toast(theme);

    ui_.end_frame();
}

void Application::render_sidebar(const ThemePalette& theme) {
    ui_.fill_rect(0, 0, kSidebarW, UiRenderer::kLogicalHeight, theme.panel_sidebar);
    ui_.fill_rect(kSidebarW - 1, 0, 1, UiRenderer::kLogicalHeight, theme.border_subtle);

    // Brand block
    ui_.fill_rounded_rect(18, 16, 46, 46, 12, theme.accent_primary);
    ui_.draw_text_centered(41, 25, "P+", FontStyle::Bold, 24, theme.text_primary);
    ui_.draw_text(76, 16, "PKGi+ Ultimate", FontStyle::Bold, 24, theme.text_primary);
    ui_.draw_text(76, 45, "PS4 Catalog Manager", FontStyle::Regular, 15, theme.text_muted);

    // 14 Category items + 2 GoldHEN views (Plugins, Cheats & 60 FPS) + 2 system views
    int y = 74;
    for (int i = 0; i < kSidebarTotalCount; ++i) {
        if (i == kSidebarPluginsIdx) {
            y += 4;
            ui_.fill_rect(20, y, kSidebarW - 40, 1, theme.border_subtle);
            y += 8;
        }

        const int row_h = 42;
        bool selected = (sidebar_idx_ == i);
        bool focused = selected && (focus_zone_ == FocusZone::Sidebar);

        if (focused) {
            ui_.fill_rounded_rect(14, y, kSidebarW - 28, row_h, 10, theme.card_hover);
            ui_.draw_rounded_rect(14, y, kSidebarW - 28, row_h, 10, theme.accent_primary, 2);
            ui_.fill_rounded_rect(14, y + 7, 5, row_h - 14, 3, theme.accent_secondary);
        } else if (selected) {
            ui_.fill_rounded_rect(14, y, kSidebarW - 28, row_h, 10, theme.panel_surface);
            ui_.fill_rounded_rect(14, y + 8, 4, row_h - 16, 2, theme.accent_primary);
        }

        std::string label;
        std::string badge;
        SDL_Color icon_col = selected ? theme.accent_primary : theme.text_muted;

        if (i < kSidebarCatalogCount) {
            CategoryId cat = static_cast<CategoryId>(i);
            label = category_display_name(cat);
            if (cat == CategoryId::Downloads) {
                std::size_t active = downloads_.active_count() + downloads_.queued_count();
                badge = active > 0 ? std::to_string(active) : std::to_string(downloads_.tasks().size());
            } else {
                badge = std::to_string(catalog_.category_count(cat));
            }
            ui_.draw_category_glyph(28, y + 10, 20, cat, icon_col);
        } else if (i == kSidebarPluginsIdx) {
            label = "Plugins (60 FPS)";
            auto act = goldhen_.active_plugin_count();
            auto inst = goldhen_.installed_plugin_count();
            badge = goldhen_.is_busy() ? "..." : (std::to_string(act) + "/" + std::to_string(inst));
            ui_.fill_rounded_rect(29, y + 12, 18, 18, 5, selected ? theme.accent_secondary : theme.accent_primary);
            ui_.draw_text_centered(38, y + 12, "P", FontStyle::Bold, 13, theme.bg_midnight);
        } else if (i == kSidebarCheatsIdx) {
            label = "Cheat Manager";
            std::size_t total_c = goldhen_.total_patch_count() + goldhen_.total_cheat_count();
            badge = goldhen_.is_busy() ? "..." : std::to_string(total_c);
            ui_.fill_rounded_rect(29, y + 12, 18, 18, 5, selected ? theme.status_warn : theme.status_ok);
            ui_.draw_text_centered(38, y + 12, "C", FontStyle::Bold, 13, theme.bg_midnight);
        } else if (i == kSidebarSyncIdx) {
            label = "Catalog Sync";
            auto sp = catalog_.sync_progress();
            badge = sp.active ? "..." : std::to_string(catalog_.sources().size());
            ui_.fill_circle(38, y + 21, 7, sp.active ? theme.status_warn : theme.accent_secondary);
        } else {
            label = "Settings";
            ui_.draw_rounded_rect(29, y + 12, 18, 18, 9, icon_col, 2);
            ui_.fill_circle(38, y + 21, 3, icon_col);
        }

        ui_.draw_text(58, y + 10, label, selected ? FontStyle::Bold : FontStyle::Regular, 19,
                      selected ? theme.text_primary : theme.text_secondary);

        if (!badge.empty()) {
            int bw = ui_.measure_text(badge, FontStyle::Mono, 14) + 14;
            ui_.fill_rounded_rect(kSidebarW - 24 - bw, y + 10, bw, 22, 11,
                                  selected ? theme.accent_primary : theme.bg_midnight);
            ui_.draw_text_centered(kSidebarW - 24 - bw / 2, y + 12, badge, FontStyle::Mono, 14,
                                   selected ? theme.text_primary : theme.text_muted);
        }

        y += row_h + 4;
    }

    // Bottom storage & connectivity card
    int fy = UiRenderer::kLogicalHeight - 92;
    ui_.fill_rounded_rect(16, fy, kSidebarW - 32, 76, 12, theme.panel_surface);
    bool offline = catalog_.is_offline_mode();
    ui_.fill_circle(32, fy + 22, 5, offline ? theme.status_warn : theme.status_ok);
    ui_.draw_text(44, fy + 13, offline ? "Offline Cache Mode" : "Online Ready",
                  FontStyle::Bold, 16, offline ? theme.status_warn : theme.status_ok);

    float used_ratio = 0.0f;
    std::string free_lbl = "Storage: --";
    if (storage_info_.valid && storage_info_.total_bytes > 0) {
        used_ratio = 1.0f - static_cast<float>(storage_info_.available_bytes) /
                                static_cast<float>(storage_info_.total_bytes);
        free_lbl = "Free: " + format_bytes(storage_info_.available_bytes);
    }
    ui_.draw_text(30, fy + 38, free_lbl, FontStyle::Mono, 14, theme.text_secondary);
    ui_.draw_progress_bar(30, fy + 59, kSidebarW - 60, 7, used_ratio,
                         theme.bg_midnight, theme.accent_primary, theme.accent_secondary);
}

void Application::render_header(const ThemePalette& theme) {
    ui_.fill_rect(kMainX, 0, kMainW, kHeaderH, theme.panel_sidebar);
    ui_.fill_rect(kMainX, kHeaderH - 1, kMainW, 1, theme.border_subtle);

    std::string title;
    std::string subtitle;
    if (current_screen_ == PrimaryScreen::Catalog) {
        title = category_display_name(current_category_);
        subtitle = std::to_string(displayed_entries_.size()) + " items";
    } else if (current_screen_ == PrimaryScreen::Downloads) {
        title = "Download Manager";
        subtitle = std::to_string(downloads_.active_count()) + " active, " +
                   std::to_string(downloads_.queued_count()) + " queued";
    } else if (current_screen_ == PrimaryScreen::Plugins) {
        title = "GoldHEN Plugins";
        subtitle = std::to_string(goldhen_.active_plugin_count()) + " enabled / " +
                   std::to_string(goldhen_.installed_plugin_count()) + " installed (" +
                   goldhen_.goldhen_root() + ")";
    } else if (current_screen_ == PrimaryScreen::Cheats) {
        title = "Cheat Manager & 60 FPS Patches";
        subtitle = std::to_string(goldhen_.total_patch_count()) + " patches (" +
                   std::to_string(goldhen_.enabled_patch_count()) + " active), " +
                   std::to_string(goldhen_.total_cheat_count()) + " cheats";
    } else if (current_screen_ == PrimaryScreen::CatalogSync) {
        title = "Catalog Synchronization";
        subtitle = std::to_string(catalog_.total_entry_count()) + " indexed entries across " +
                   std::to_string(catalog_.sources().size()) + " sources";
    } else {
        title = "Settings";
        subtitle = settings_tab_name(settings_tab_);
    }

    ui_.draw_text(kMainX + 34, 18, title, FontStyle::Bold, 34, theme.text_primary);
    int tw = ui_.measure_text(title, FontStyle::Bold, 34);
    ui_.draw_pill(kMainX + 50 + tw, 24, subtitle, 16, theme.card_bg, theme.text_secondary);

    // Right-side status chips for Catalog view
    int rx = UiRenderer::kLogicalWidth - 34;
    auto sp = catalog_.sync_progress();
    if (sp.active) {
        std::string s = "Syncing " + std::to_string(sp.completed) + "/" + std::to_string(sp.total) +
                        " (" + sp.current_source + ")";
        int pw = ui_.measure_text(s, FontStyle::Bold, 16) + 28;
        rx -= pw;
        ui_.draw_pill(rx, 28, s, 16, theme.status_warn, theme.bg_midnight);
        rx -= 12;
    }
    auto gp = goldhen_.task_progress();
    if (gp.active) {
        std::string gs = gp.stage.empty() ? "Updating GoldHEN..." : gp.stage;
        int gpw = ui_.measure_text(gs, FontStyle::Bold, 16) + 28;
        rx -= gpw;
        ui_.draw_pill(rx, 28, gs, 16, theme.accent_secondary, theme.bg_midnight);
        rx -= 12;
    }

    if (current_screen_ == PrimaryScreen::Catalog) {
        std::string vstr = (view_mode_ == ViewMode::Grid) ? "Grid View" : "List View";
        int vw = ui_.measure_text(vstr, FontStyle::Bold, 16) + 24;
        rx -= vw;
        ui_.draw_pill(rx, 28, vstr, 16, theme.card_bg, theme.accent_primary);
        rx -= 12;

        std::string sstr = std::string("Sort: ") + sort_field_name(filter_.sort);
        int sw = ui_.measure_text(sstr, FontStyle::Bold, 16) + 24;
        rx -= sw;
        ui_.draw_pill(rx, 28, sstr, 16, theme.card_bg, theme.text_secondary);
        rx -= 12;

        if (!filter_.region_filter.empty()) {
            std::string rstr = "Region: " + filter_.region_filter;
            int rw = ui_.measure_text(rstr, FontStyle::Bold, 16) + 24;
            rx -= rw;
            ui_.draw_pill(rx, 28, rstr, 16, theme.accent_secondary, theme.text_primary);
            rx -= 12;
        }
        if (!filter_.search_query.empty()) {
            std::string qstr = "Search: \"" + filter_.search_query + "\"";
            int qw = ui_.measure_text(qstr, FontStyle::Bold, 16) + 24;
            rx -= qw;
            ui_.draw_pill(rx, 28, qstr, 16, theme.accent_primary, theme.text_primary);
        }
    }
}

void Application::render_footer_hints(const ThemePalette& theme) {
    int fy = UiRenderer::kLogicalHeight - kFooterH;
    ui_.fill_rect(kMainX, fy, kMainW, kFooterH, theme.panel_sidebar);
    ui_.fill_rect(kMainX, fy, kMainW, 1, theme.border_subtle);

    int x = kMainX + 34;
    int y = fy + 15;
    auto hint = [&](const std::string& btn, const std::string& lbl) {
        int w = 0;
        ui_.draw_button_hint(x, y, btn, lbl, theme, &w);
        x += w + 24;
    };

    if (current_screen_ == PrimaryScreen::Catalog) {
        hint("X", "Details");
        hint("O", "Sidebar");
        hint("[]", "Favorite");
        hint("/\\", "Search");
        hint("L1/R1", "Category");
        hint("L2", "Sort");
        hint("R2", "Grid/List");
        hint("OPTIONS", "Menu");
    } else if (current_screen_ == PrimaryScreen::Downloads) {
        hint("X", "Pause / Resume / Retry");
        hint("[]", "Cancel / Remove");
        hint("/\\", "Clear History");
        hint("O", "Sidebar");
        hint("OPTIONS", "Menu");
    } else if (current_screen_ == PrimaryScreen::Plugins) {
        hint("X", "Install / Toggle ON-OFF");
        hint("/\\", "Update All Plugins (Latest)");
        hint("[]", "60 FPS All-Games Setup");
        hint("R2", "Force Update Selected");
        hint("O", "Sidebar");
    } else if (current_screen_ == PrimaryScreen::Cheats) {
        hint("X", cheats_subtab_ == CheatsSubTab::Patches60Fps ? "Toggle Patch ON/OFF" : "View Cheats");
        hint("L1/R1", "Patches / Cheats");
        hint("/\\", "Search");
        hint("[]", "Update ALL Packs");
        hint("L2", cheats_subtab_ == CheatsSubTab::Patches60Fps ? "60 FPS Filter" : "Refresh");
        hint("R2", cheats_subtab_ == CheatsSubTab::Patches60Fps ? "Update Patches" : "Update Cheats");
        hint("O", "Sidebar");
    } else if (current_screen_ == PrimaryScreen::CatalogSync) {
        hint("X", "Update Source");
        hint("/\\", "Sync All");
        hint("[]", "Enable / Disable");
        hint("L2", "Add Custom JSON");
        hint("R2", "Remove Custom");
        hint("O", "Sidebar");
    } else {
        hint("X", "Change / Activate");
        hint("L1/R1", "Switch Tab");
        hint("O", "Sidebar");
        hint("OPTIONS", "Menu");
    }
}

void Application::render_catalog_view(const ThemePalette& theme) {
    const int x = kMainX + 34;
    const int y = kContentY + 14;
    const int w = kMainW - 68;
    const int h = kContentH - 20;

    if (displayed_entries_.empty()) {
        ui_.fill_rounded_rect(x + 260, y + 220, w - 520, 260, 18, theme.panel_surface);
        ui_.draw_rounded_rect(x + 260, y + 220, w - 520, 260, 18, theme.border_subtle, 1);
        std::string heading = filter_.search_query.empty()
                                  ? ("No entries in " + std::string(category_display_name(current_category_)))
                                  : ("No matches for \"" + filter_.search_query + "\"");
        ui_.draw_text_centered(x + w / 2, y + 286, heading, FontStyle::Bold, 28, theme.text_primary);
        std::string sub = filter_.search_query.empty()
                              ? "Press [OPTIONS] -> Catalog Sync to fetch remote JSON catalogs, or add a custom JSON source."
                              : "Press [O] to clear search filters or [/\\] to enter a different query.";
        ui_.draw_text_centered(x + w / 2, y + 340, sub, FontStyle::Regular, 20, theme.text_secondary);
        return;
    }

    if (view_mode_ == ViewMode::Grid) {
        render_catalog_grid(theme, x, y, w, h);
    } else {
        render_catalog_list(theme, x, y, w, h);
    }
}

void Application::render_catalog_grid(const ThemePalette& theme, int x, int y, int w, int h) {
    ui_.set_clip(x - 6, y - 6, w + 12, h + 12);

    const int cols = 4;
    const int gap = 22;
    const int card_w = (w - gap * (cols - 1)) / cols; // ~362
    const int card_h = 286;
    const int row_stride = card_h + gap;

    int first_row = std::max(0, static_cast<int>(catalog_scroll_y_) / row_stride - 1);
    int last_row = first_row + (h / row_stride) + 3;
    int total_rows = (static_cast<int>(displayed_entries_.size()) + cols - 1) / cols;
    last_row = std::min(total_rows - 1, last_row);

    for (int r = first_row; r <= last_row; ++r) {
        for (int c = 0; c < cols; ++c) {
            int idx = r * cols + c;
            if (idx >= static_cast<int>(displayed_entries_.size())) break;

            const auto& e = displayed_entries_[static_cast<std::size_t>(idx)];
            int cx = x + c * (card_w + gap);
            int cy = y + r * row_stride - static_cast<int>(catalog_scroll_y_);
            bool focused = (focus_zone_ == FocusZone::MainContent && idx == catalog_sel_);

            ui_.fill_rounded_rect(cx, cy, card_w, card_h, 16, focused ? theme.card_hover : theme.card_bg);
            if (focused) {
                ui_.draw_rounded_rect(cx - 2, cy - 2, card_w + 4, card_h + 4, 18, theme.accent_primary, 3);
                ui_.fill_rounded_rect(cx + 16, cy + card_h - 5, card_w - 32, 4, 2, theme.accent_secondary);
            } else {
                ui_.draw_rounded_rect(cx, cy, card_w, card_h, 16, theme.border_subtle, 1);
            }

            // Cover artwork panel
            int art_x = cx + 12;
            int art_y = cy + 12;
            int art_w = card_w - 24;
            int art_h = 154;
            ui_.fill_rounded_rect(art_x, art_y, art_w, art_h, 11, theme.bg_midnight);

            SDL_Texture* tex = images_.request_texture(ui_.sdl_renderer(), e.cover_url);
            if (tex) {
                int tw = 0, th = 0;
                SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
                if (tw > 0 && th > 0) {
                    float scale = std::min(static_cast<float>(art_w) / static_cast<float>(tw),
                                           static_cast<float>(art_h) / static_cast<float>(th));
                    int dw = static_cast<int>(tw * scale);
                    int dh = static_cast<int>(th * scale);
                    SDL_Rect dst{art_x + (art_w - dw) / 2, art_y + (art_h - dh) / 2, dw, dh};
                    SDL_RenderCopy(ui_.sdl_renderer(), tex, nullptr, &dst);
                }
            } else {
                // Sleek procedural placeholder with category accent
                SDL_Color cat_acc = accent_for_category(e.category, theme);
                SDL_Color top_c{static_cast<uint8_t>(cat_acc.r / 5), static_cast<uint8_t>(cat_acc.g / 5),
                                static_cast<uint8_t>(cat_acc.b / 4), 255};
                ui_.fill_gradient_v(art_x + 2, art_y + 2, art_w - 4, art_h - 4, top_c, theme.panel_sidebar);
                std::string emblem = !e.content_id.empty() ? e.content_id.substr(0, 9) : category_display_name(e.category);
                ui_.draw_text_centered(art_x + art_w / 2, art_y + art_h / 2 - 14, emblem, FontStyle::Mono, 20, theme.text_secondary);
            }

            // Region pill & Favorite star overlay on cover
            ui_.draw_pill(art_x + 8, art_y + 8, e.region, 13, {10, 13, 22, 220}, theme.text_primary);
            if (catalog_.is_favorite(e.uid)) {
                ui_.draw_pill(art_x + art_w - 58, art_y + 8, "FAV", 13, theme.status_warn, theme.bg_midnight);
            }

            // Metadata lines below cover
            std::string title_s = ui_.truncate_text(e.name, FontStyle::Bold, 21, card_w - 28);
            ui_.draw_text(cx + 14, cy + 176, title_s, FontStyle::Bold, 21, theme.text_primary);

            std::string sub_left = (e.content_id.empty() ? "NO-ID" : e.content_id) + "  v" + e.version;
            ui_.draw_text(cx + 14, cy + 208, ui_.truncate_text(sub_left, FontStyle::Mono, 15, card_w - 28),
                          FontStyle::Mono, 15, theme.text_secondary);

            // Footer row inside card: FW pill + File Size
            if (!e.compatibility.empty()) {
                ui_.draw_pill(cx + 14, cy + 240, "FW " + e.compatibility, 13, theme.panel_surface, theme.accent_secondary);
            }
            ui_.draw_text_right(cx + card_w - 14, cy + 244, format_bytes(e.file_size),
                                FontStyle::Bold, 16, theme.accent_primary);
        }
    }

    ui_.clear_clip();
}

void Application::render_catalog_list(const ThemePalette& theme, int x, int y, int w, int h) {
    ui_.set_clip(x - 4, y - 4, w + 8, h + 8);

    const int row_h = 74;
    const int gap = 10;
    const int stride = row_h + gap;
    int first = std::max(0, static_cast<int>(catalog_scroll_y_) / stride - 1);
    int last = std::min(static_cast<int>(displayed_entries_.size()) - 1, first + (h / stride) + 3);

    for (int i = first; i <= last; ++i) {
        const auto& e = displayed_entries_[static_cast<std::size_t>(i)];
        int ry = y + i * stride - static_cast<int>(catalog_scroll_y_);
        bool focused = (focus_zone_ == FocusZone::MainContent && i == catalog_sel_);

        ui_.fill_rounded_rect(x, ry, w, row_h, 12, focused ? theme.card_hover : theme.card_bg);
        if (focused) {
            ui_.draw_rounded_rect(x, ry, w, row_h, 12, theme.accent_primary, 2);
            ui_.fill_rounded_rect(x, ry + 12, 5, row_h - 24, 2, theme.accent_secondary);
        } else {
            ui_.draw_rounded_rect(x, ry, w, row_h, 12, theme.border_subtle, 1);
        }

        // Mini thumbnail
        SDL_Rect thumb{x + 14, ry + 11, 52, 52};
        ui_.fill_rounded_rect(thumb.x, thumb.y, thumb.w, thumb.h, 8, theme.bg_midnight);
        SDL_Texture* tex = images_.request_texture(ui_.sdl_renderer(), e.cover_url);
        if (tex) {
            SDL_RenderCopy(ui_.sdl_renderer(), tex, nullptr, &thumb);
        } else {
            ui_.draw_category_glyph(thumb.x + 15, thumb.y + 15, 22, e.category, theme.accent_primary);
        }

        // Name & ID
        ui_.draw_text(x + 82, ry + 14, ui_.truncate_text(e.name, FontStyle::Bold, 22, 680),
                      FontStyle::Bold, 22, theme.text_primary);
        std::string meta = (e.content_id.empty() ? "NO-ID" : e.content_id) +
                           "  |  v" + e.version +
                           (e.release_date.empty() ? "" : ("  |  " + e.release_date));
        ui_.draw_text(x + 82, ry + 44, meta, FontStyle::Mono, 15, theme.text_secondary);

        // Pills
        ui_.draw_pill(x + 820, ry + 23, e.region, 14, theme.panel_surface, theme.text_primary);
        if (!e.compatibility.empty()) {
            ui_.draw_pill(x + 930, ry + 23, "FW " + e.compatibility, 14, theme.panel_surface, theme.accent_secondary);
        }
        if (catalog_.is_favorite(e.uid)) {
            ui_.draw_pill(x + 1090, ry + 23, "FAV", 14, theme.status_warn, theme.bg_midnight);
        }

        ui_.draw_text_right(x + w - 24, ry + 24, format_bytes(e.file_size),
                            FontStyle::Bold, 20, theme.accent_primary);
    }

    ui_.clear_clip();
}

void Application::render_downloads_view(const ThemePalette& theme) {
    const int x = kMainX + 34;
    const int y = kContentY + 14;
    const int w = kMainW - 68;
    auto tasks = downloads_.tasks();

    // Summary stats cards
    std::size_t active = 0, queued = 0, completed = 0;
    for (const auto& t : tasks) {
        if (t.state == DownloadState::Downloading || t.state == DownloadState::Verifying) ++active;
        else if (t.state == DownloadState::Queued) ++queued;
        else if (t.state == DownloadState::Completed) ++completed;
    }

    const int cw = (w - 48) / 4;
    auto stat_card = [&](int idx, const std::string& lbl, const std::string& val, SDL_Color accent) {
        int sx = x + idx * (cw + 16);
        ui_.fill_rounded_rect(sx, y, cw, 92, 14, theme.panel_surface);
        ui_.draw_rounded_rect(sx, y, cw, 92, 14, theme.border_subtle, 1);
        ui_.fill_rounded_rect(sx, y + 18, 5, 56, 2, accent);
        ui_.draw_text(sx + 22, y + 16, lbl, FontStyle::Regular, 17, theme.text_secondary);
        ui_.draw_text(sx + 22, y + 44, val, FontStyle::Bold, 28, theme.text_primary);
    };

    stat_card(0, "Active Transfers", std::to_string(active), theme.accent_primary);
    stat_card(1, "Queued", std::to_string(queued), theme.accent_secondary);
    stat_card(2, "Completed", std::to_string(completed), theme.status_ok);
    stat_card(3, "Free Storage",
              storage_info_.valid ? format_bytes(storage_info_.available_bytes) : "N/A",
              theme.status_warn);

    int list_y = y + 114;
    if (tasks.empty()) {
        ui_.fill_rounded_rect(x + 260, list_y + 160, w - 520, 220, 18, theme.panel_surface);
        ui_.draw_text_centered(x + w / 2, list_y + 220, "Download Queue is Empty", FontStyle::Bold, 28, theme.text_primary);
        ui_.draw_text_centered(x + w / 2, list_y + 270,
                               "Browse any catalog category, open Content Details with [X], and select Download Package.",
                               FontStyle::Regular, 20, theme.text_secondary);
        return;
    }

    int max_visible = 6;
    if (download_sel_ < download_scroll_) download_scroll_ = download_sel_;
    if (download_sel_ >= download_scroll_ + max_visible) download_scroll_ = download_sel_ - max_visible + 1;

    for (int i = download_scroll_; i < static_cast<int>(tasks.size()) && i < download_scroll_ + max_visible; ++i) {
        const auto& t = tasks[static_cast<std::size_t>(i)];
        int ry = list_y + (i - download_scroll_) * 126;
        bool focused = (focus_zone_ == FocusZone::MainContent && i == download_sel_);

        ui_.fill_rounded_rect(x, ry, w, 114, 14, focused ? theme.card_hover : theme.card_bg);
        ui_.draw_rounded_rect(x, ry, w, 114, 14, focused ? theme.accent_primary : theme.border_subtle, focused ? 2 : 1);

        ui_.draw_text(x + 22, ry + 14, ui_.truncate_text(t.name, FontStyle::Bold, 22, 820),
                      FontStyle::Bold, 22, theme.text_primary);

        SDL_Color st_col = theme.text_secondary;
        if (t.state == DownloadState::Completed) st_col = theme.status_ok;
        else if (t.state == DownloadState::Downloading || t.state == DownloadState::Verifying) st_col = theme.accent_primary;
        else if (t.state == DownloadState::Paused || t.state == DownloadState::Queued) st_col = theme.status_warn;
        else if (t.state == DownloadState::Failed || t.state == DownloadState::Cancelled) st_col = theme.status_err;

        ui_.draw_pill(x + w - 190, ry + 14, download_state_name(t.state), 15, st_col, theme.bg_midnight);

        float pct = (t.total_bytes > 0)
                        ? std::min(1.0f, static_cast<float>(t.downloaded_bytes) / static_cast<float>(t.total_bytes))
                        : (t.state == DownloadState::Completed ? 1.0f : 0.0f);
        ui_.draw_progress_bar(x + 22, ry + 54, w - 44, 14, pct,
                             theme.bg_midnight, theme.accent_primary, theme.accent_secondary);

        char pct_buf[32];
        std::snprintf(pct_buf, sizeof(pct_buf), "%.1f%%", pct * 100.0f);
        std::string stats = std::string(pct_buf) + "  |  " +
                            format_bytes(t.downloaded_bytes) + " / " + format_bytes(t.total_bytes);
        if (t.state == DownloadState::Downloading) {
            stats += "  |  " + format_speed(t.speed_bps) + "  |  ETA " + format_duration(t.eta_seconds);
        } else if (!t.computed_sha256.empty() && t.state == DownloadState::Completed) {
            stats += "  |  SHA-256: " + t.computed_sha256.substr(0, 16) + "...";
        } else if (!t.error_message.empty()) {
            stats += "  |  " + t.error_message;
        }
        ui_.draw_text(x + 22, ry + 78, ui_.truncate_text(stats, FontStyle::Mono, 16, w - 44),
                      FontStyle::Mono, 16,
                      t.state == DownloadState::Failed ? theme.status_err : theme.text_secondary);
    }
}

void Application::render_sync_view(const ThemePalette& theme) {
    const int x = kMainX + 34;
    const int y = kContentY + 14;
    const int w = kMainW - 68;
    auto sp = catalog_.sync_progress();
    auto srcs = catalog_.sources();

    // Top Sync Status Banner
    ui_.fill_rounded_rect(x, y, w, 108, 16, theme.panel_surface);
    ui_.draw_rounded_rect(x, y, w, 108, 16, sp.active ? theme.accent_primary : theme.border_subtle, sp.active ? 2 : 1);

    std::string top_msg = sp.active
                              ? ("Synchronizing " + sp.current_source + " (" + std::to_string(sp.completed) + "/" + std::to_string(sp.total) + ")...")
                              : (sp.last_summary.empty() ? "All 11 FPKGi built-in JSON sources preconfigured. Press [/\\] to sync all." : sp.last_summary);
    ui_.draw_text(x + 24, y + 18, top_msg, FontStyle::Bold, 22, theme.text_primary);

    float prog = (sp.total > 0) ? static_cast<float>(sp.completed) / static_cast<float>(sp.total) : 0.0f;
    ui_.draw_progress_bar(x + 24, y + 58, w - 48, 14, sp.active ? prog : 1.0f,
                         theme.bg_midnight,
                         sp.active ? theme.status_warn : theme.accent_primary,
                         theme.accent_secondary);
    ui_.draw_text(x + 24, y + 80,
                  "Security Policy: Untrusted JSON validated via RFC 8259 before caching; failed updates never overwrite working caches.",
                  FontStyle::Regular, 15, theme.text_muted);

    // Sources table
    int ty = y + 118;
    int max_visible = 11;
    if (sync_sel_ < sync_scroll_) sync_scroll_ = sync_sel_;
    if (sync_sel_ >= sync_scroll_ + max_visible) sync_scroll_ = sync_sel_ - max_visible + 1;

    for (int i = sync_scroll_; i < static_cast<int>(srcs.size()) && i < sync_scroll_ + max_visible; ++i) {
        const auto& s = srcs[static_cast<std::size_t>(i)];
        int ry = ty + (i - sync_scroll_) * 67;
        bool focused = (focus_zone_ == FocusZone::MainContent && i == sync_sel_);

        ui_.fill_rounded_rect(x, ry, w, 60, 11, focused ? theme.card_hover : theme.card_bg);
        ui_.draw_rounded_rect(x, ry, w, 60, 11, focused ? theme.accent_primary : theme.border_subtle, focused ? 2 : 1);

        // Enable indicator dot
        ui_.fill_circle(x + 24, ry + 30, 6, s.enabled ? theme.status_ok : theme.text_muted);
        ui_.draw_text(x + 44, ry + 9, s.display_name + (s.builtin ? "" : " [Custom]"),
                      FontStyle::Bold, 19, s.enabled ? theme.text_primary : theme.text_muted);
        ui_.draw_text(x + 44, ry + 34, ui_.truncate_text(s.url, FontStyle::Mono, 14, 640),
                      FontStyle::Mono, 14, theme.text_muted);

        ui_.draw_pill(x + 710, ry + 16, category_display_name(s.category), 14, theme.panel_surface, theme.text_secondary);

        SDL_Color scol = theme.text_muted;
        if (s.status == SyncStatus::SyncedOnline) scol = theme.status_ok;
        else if (s.status == SyncStatus::Syncing || s.status == SyncStatus::UsingCache) scol = theme.status_warn;
        else if (s.status == SyncStatus::Failed) scol = theme.status_err;
        ui_.draw_pill(x + 870, ry + 16, sync_status_name(s.status), 14, scol, theme.bg_midnight);

        ui_.draw_text(x + 1050, ry + 19, std::to_string(s.item_count) + " items",
                      FontStyle::Bold, 17, theme.text_primary);
        ui_.draw_text_right(x + w - 22, ry + 20, format_timestamp(s.last_updated),
                            FontStyle::Mono, 15, theme.text_secondary);
    }
}

void Application::render_settings_view(const ThemePalette& theme) {
    const int x = kMainX + 34;
    const int y = kContentY + 14;
    const int w = kMainW - 68;
    AppSettings cfg = settings_.get();

    // Horizontal tab bar
    int tab_count = static_cast<int>(SettingsTab::COUNT);
    int tab_w = (w - (tab_count - 1) * 10) / tab_count;
    for (int i = 0; i < tab_count; ++i) {
        int tx = x + i * (tab_w + 10);
        bool active = (static_cast<int>(settings_tab_) == i);
        ui_.fill_rounded_rect(tx, y, tab_w, 46, 10, active ? theme.accent_primary : theme.panel_surface);
        ui_.draw_text_centered(tx + tab_w / 2, y + 12, settings_tab_name(static_cast<SettingsTab>(i)),
                               FontStyle::Bold, 16, active ? theme.text_primary : theme.text_secondary);
    }

    int py = y + 66;
    auto draw_setting_row = [&](int idx, const std::string& label, const std::string& desc, const std::string& value) {
        int ry = py + idx * 86;
        bool focused = (focus_zone_ == FocusZone::MainContent && settings_row_ == idx);
        ui_.fill_rounded_rect(x, ry, w, 74, 12, focused ? theme.card_hover : theme.card_bg);
        ui_.draw_rounded_rect(x, ry, w, 74, 12, focused ? theme.accent_primary : theme.border_subtle, focused ? 2 : 1);
        ui_.draw_text(x + 24, ry + 13, label, FontStyle::Bold, 21, theme.text_primary);
        ui_.draw_text(x + 24, ry + 43, desc, FontStyle::Regular, 16, theme.text_muted);
        ui_.draw_pill(x + w - ui_.measure_text(value, FontStyle::Bold, 17) - 50, ry + 20,
                      value, 17, focused ? theme.accent_primary : theme.panel_surface, theme.text_primary);
    };

    switch (settings_tab_) {
        case SettingsTab::Theme:
            draw_setting_row(0, "Color Accent Theme", "Midnight black base with selectable blue/purple accents",
                             theme_preset_name(cfg.theme));
            draw_setting_row(1, "Default Catalog View", "Choose between large Grid Cards or compact List Rows",
                             cfg.default_view == ViewMode::Grid ? "Grid View" : "List View");
            draw_setting_row(2, "Smooth UI Transitions", "Interpolated scrolling and animated focus changes",
                             cfg.smooth_animations ? "Enabled" : "Disabled");
            break;

        case SettingsTab::Network:
            draw_setting_row(0, "Connection Timeout", "Maximum wait time to establish TCP/TLS connection",
                             std::to_string(cfg.connect_timeout_sec) + "s");
            draw_setting_row(1, "Transfer Stall Timeout", "Abort stalled transfers after this duration",
                             std::to_string(cfg.transfer_timeout_sec) + "s");
            draw_setting_row(2, "Automatic Retry Count", "Retries on transient network interruptions",
                             std::to_string(cfg.max_retries));
            draw_setting_row(3, "TLS Certificate Verification", "Strict HTTPS verification (toggle off on legacy PS4 FW CAs)",
                             cfg.verify_tls ? "Strict" : "PS4 Compat");
            draw_setting_row(4, "Test Internet & GitHub Connectivity",
                             "Local IP: " + http_.local_ip_address() +
                                 (net_test_status_.empty() ? "  |  Press [X] to probe FPKGi GitHub endpoint" : ("  |  " + net_test_status_)),
                             "Run Test");
            break;

        case SettingsTab::Catalogs:
            draw_setting_row(0, "Automatic Catalog Updates", "Sync stale catalogs automatically on startup",
                             cfg.auto_update_catalogs ? "Enabled" : "Disabled");
            draw_setting_row(1, "Update Frequency", "Minimum age before automatic re-synchronization",
                             std::to_string(cfg.update_frequency_hours) + " hours");
            draw_setting_row(2, "Sync on Reconnect", "Automatically synchronize when internet connectivity returns",
                             cfg.auto_sync_on_reconnect ? "Enabled" : "Disabled");
            draw_setting_row(3, "Max JSON Payload Limit", "Hard memory ceiling for untrusted remote JSON catalogs",
                             std::to_string(cfg.max_catalog_json_mb) + " MB");
            draw_setting_row(4, "Synchronize All Catalogs Now", "Immediately fetch and validate all enabled sources",
                             "Run Sync");
            break;

        case SettingsTab::CustomSources: {
            auto srcs = catalog_.sources();
            const int total_rows = 2 + static_cast<int>(srcs.size());
            const int max_visible = 9;
            if (settings_row_ < custom_src_scroll_) custom_src_scroll_ = settings_row_;
            if (settings_row_ >= custom_src_scroll_ + max_visible) {
                custom_src_scroll_ = settings_row_ - max_visible + 1;
            }
            int max_scroll = std::max(0, total_rows - max_visible);
            if (custom_src_scroll_ > max_scroll) custom_src_scroll_ = max_scroll;

            for (int vis = 0; vis < max_visible && (custom_src_scroll_ + vis) < total_rows; ++vis) {
                int row_idx = custom_src_scroll_ + vis;
                int ry = py + vis * 86;
                bool focused = (focus_zone_ == FocusZone::MainContent && settings_row_ == row_idx);
                std::string label;
                std::string desc;
                std::string value;
                if (row_idx == 0) {
                    label = "Add Custom JSON Catalog Source";
                    desc = "Launch controller keyboard to register a new HTTPS JSON URL";
                    value = "+ Add Source";
                } else if (row_idx == 1) {
                    label = "Import Sources from USB / Data (pkgi_sources.json)";
                    desc = "Scans /mnt/usb0..3/pkgi_sources.json and " + fs::join_path(data_root_, "pkgi_sources.json");
                    value = "Import JSON";
                } else {
                    const auto& s = srcs[static_cast<std::size_t>(row_idx - 2)];
                    label = s.display_name + (s.builtin ? " (Built-in)" : " (Custom - [[]] Delete)");
                    desc = ui_.truncate_text(s.url, FontStyle::Mono, 14, 960);
                    value = s.enabled ? "Enabled" : "Disabled";
                }
                ui_.fill_rounded_rect(x, ry, w, 74, 12, focused ? theme.card_hover : theme.card_bg);
                ui_.draw_rounded_rect(x, ry, w, 74, 12, focused ? theme.accent_primary : theme.border_subtle, focused ? 2 : 1);
                ui_.draw_text(x + 24, ry + 13, label, FontStyle::Bold, 21, theme.text_primary);
                ui_.draw_text(x + 24, ry + 43, desc, FontStyle::Regular, 16, theme.text_muted);
                ui_.draw_pill(x + w - ui_.measure_text(value, FontStyle::Bold, 17) - 50, ry + 20,
                              value, 17, focused ? theme.accent_primary : theme.panel_surface, theme.text_primary);
            }
            break;
        }

        case SettingsTab::Downloads:
            draw_setting_row(0, "Concurrent Downloads", "Maximum parallel download workers (takes effect on restart)",
                             std::to_string(cfg.max_concurrent_downloads));
            draw_setting_row(1, "SHA-256 Integrity Verification", "Verify completed files against catalog integrity hash when available",
                             cfg.verify_integrity_hash ? "Enabled" : "Disabled");
            draw_setting_row(2, "Minimum Free Space Reserve", "Block downloads if available storage would fall below reserve",
                             std::to_string(cfg.min_free_space_mb) + " MB");
            draw_setting_row(3, "Download Destination Folder",
                             "Cycle between internal app storage, GoldHEN /data/pkg, and mounted USB drives (/mnt/usb0..3/pkg)",
                             cfg.download_dir);
            break;

        case SettingsTab::StorageCache: {
            draw_setting_row(0, "Clear Disk Image Cache", "Remove cached cover images (re-fetched lazily as needed)",
                             format_bytes(images_.disk_cache_bytes()));
            draw_setting_row(1, "Flush In-Memory Texture Cache", "Immediately release decoded SDL textures from RAM",
                             std::to_string(images_.memory_texture_count()) + " textures");
            draw_setting_row(2, "Max Disk Image Cache Limit", "Disk quota for cached artwork thumbnails",
                             std::to_string(cfg.max_image_cache_mb) + " MB");

            int sy = py + 280;
            ui_.fill_rounded_rect(x, sy, w, 190, 14, theme.panel_surface);
            ui_.draw_text(x + 24, sy + 18, "Storage Breakdown", FontStyle::Bold, 22, theme.text_primary);
            ui_.draw_text(x + 24, sy + 56, "Data Root: " + data_root_, FontStyle::Mono, 16, theme.text_secondary);
            ui_.draw_text(x + 24, sy + 86,
                          "Total: " + format_bytes(storage_info_.total_bytes) +
                              "   |   Available: " + format_bytes(storage_info_.available_bytes) +
                              "   |   Catalog + Image Cache: " + format_bytes(storage_info_.cache_bytes) +
                              "   |   Downloads: " + format_bytes(storage_info_.downloads_bytes),
                          FontStyle::Mono, 16, theme.text_primary);
            float used = (storage_info_.valid && storage_info_.total_bytes > 0)
                             ? (1.0f - static_cast<float>(storage_info_.available_bytes) / static_cast<float>(storage_info_.total_bytes))
                             : 0.0f;
            ui_.draw_progress_bar(x + 24, sy + 132, w - 48, 18, used,
                                 theme.bg_midnight, theme.accent_primary, theme.accent_secondary);
            break;
        }

        case SettingsTab::AppInfo: {
            ui_.fill_rounded_rect(x, py, w, 460, 16, theme.panel_surface);
            ui_.draw_text(x + 32, py + 26, "PKGi+ Ultimate — PS4 Content Catalog & Homebrew Manager",
                          FontStyle::Bold, 28, theme.text_primary);
            ui_.draw_text(x + 32, py + 72, "Version: 1.0.0   |   Toolchain: OpenOrbis PS4 SDK v0.5.4 (LLVM 18)",
                          FontStyle::Mono, 18, theme.accent_primary);
#if defined(__PS4__)
            ui_.draw_text(x + 32, py + 104, "Runtime Target: PlayStation 4 (x86_64-pc-freebsd12-elf / Orbis OS)",
                          FontStyle::Mono, 18, theme.text_secondary);
#else
            ui_.draw_text(x + 32, py + 104, "Runtime Target: Native Linux Host Simulator (PS4 Cross-Build Verified)",
                          FontStyle::Mono, 18, theme.text_secondary);
#endif
            ui_.draw_text(x + 32, py + 144, "Controller Input: " + std::string(input_.controller_name()),
                          FontStyle::Mono, 18, theme.text_secondary);
            ui_.draw_text(x + 32, py + 172, "Network / Local IP: " + http_.local_ip_address(),
                          FontStyle::Mono, 18, theme.accent_secondary);
            ui_.draw_text(x + 32, py + 214,
                          "Authorized Content & Security Architecture:", FontStyle::Bold, 20, theme.text_primary);
            ui_.draw_text_wrapped(x + 32, py + 250, w - 64, 6, 30,
                                  "Designed for legally distributed PS4 homebrew, open-source software, and user-authorized catalogs. "
                                  "All remote JSON catalogs are treated as untrusted input, strictly validated via RFC 8259 before atomic caching, "
                                  "checked for safe HTTP/HTTPS URLs, and verified with FIPS 180-4 SHA-256 when hashes are provided. "
                                  "No DRM circumvention or PSN security bypass functionality is implemented.",
                                  FontStyle::Regular, 18, theme.text_secondary);
            break;
        }

        case SettingsTab::DebugLogs: {
            draw_setting_row(0, "Verbose Debug Logging", "Record low-level HTTP, JSON parser, and cache diagnostics",
                             cfg.verbose_debug_logs ? "Enabled" : "Disabled");
            draw_setting_row(1, "Clear Log Buffer", "Log file: " + Logger::instance().log_path(), "Clear");

            int ly = py + 184;
            int lh = kContentH - 270;
            ui_.fill_rounded_rect(x, ly, w, lh, 12, theme.bg_midnight);
            ui_.draw_rounded_rect(x, ly, w, lh, 12, theme.border_subtle, 1);

            auto logs = Logger::instance().recent(120);
            int max_lines = (lh - 24) / 24;
            int start = std::max(0, static_cast<int>(logs.size()) - max_lines - log_scroll_);
            int end = std::min(static_cast<int>(logs.size()), start + max_lines);
            int line_y = ly + 12;
            for (int i = start; i < end; ++i) {
                const auto& rec = logs[static_cast<std::size_t>(i)];
                SDL_Color lc = theme.text_secondary;
                if (rec.level == LogLevel::Error) lc = theme.status_err;
                else if (rec.level == LogLevel::Warn) lc = theme.status_warn;
                else if (rec.level == LogLevel::Debug) lc = theme.text_muted;
                std::string s = "[" + format_timestamp(rec.timestamp) + "] [" +
                                Logger::level_str(rec.level) + "] [" + rec.tag + "] " + rec.message;
                ui_.draw_text(x + 16, line_y, ui_.truncate_text(s, FontStyle::Mono, 14, w - 32),
                              FontStyle::Mono, 14, lc);
                line_y += 24;
            }
            break;
        }
        default:
            break;
    }
}

void Application::render_details_modal(const ThemePalette& theme) {
    ui_.fill_rect(0, 0, UiRenderer::kLogicalWidth, UiRenderer::kLogicalHeight, theme.modal_backdrop);

    const int mw = 1360;
    const int mh = 820;
    const int mx = (UiRenderer::kLogicalWidth - mw) / 2;
    const int my = (UiRenderer::kLogicalHeight - mh) / 2;

    ui_.fill_rounded_rect(mx, my, mw, mh, 22, theme.panel_surface);
    ui_.draw_rounded_rect(mx, my, mw, mh, 22, theme.accent_primary, 2);

    // Left column: large artwork + key pills
    int ax = mx + 36;
    int ay = my + 36;
    int aw = 380;
    int ah = 380;
    ui_.fill_rounded_rect(ax, ay, aw, ah, 16, theme.bg_midnight);
    SDL_Texture* tex = images_.request_texture(ui_.sdl_renderer(), details_entry_.cover_url);
    if (tex) {
        int tw = 0, th = 0;
        SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
        if (tw > 0 && th > 0) {
            float sc = std::min(static_cast<float>(aw - 16) / tw, static_cast<float>(ah - 16) / th);
            int dw = static_cast<int>(tw * sc);
            int dh = static_cast<int>(th * sc);
            SDL_Rect dst{ax + (aw - dw) / 2, ay + (ah - dh) / 2, dw, dh};
            SDL_RenderCopy(ui_.sdl_renderer(), tex, nullptr, &dst);
        }
    } else {
        ui_.draw_text_centered(ax + aw / 2, ay + ah / 2 - 16,
                               details_entry_.content_id.empty() ? "PKG" : details_entry_.content_id,
                               FontStyle::Mono, 28, theme.accent_primary);
    }

    // Left metadata summary card below cover
    int ly = ay + ah + 20;
    ui_.fill_rounded_rect(ax, ly, aw, 240, 14, theme.card_bg);
    auto meta_kv = [&](int row, const std::string& k, const std::string& v) {
        int ry = ly + 16 + row * 35;
        ui_.draw_text(ax + 16, ry, k, FontStyle::Bold, 16, theme.text_muted);
        ui_.draw_text_right(ax + aw - 16, ry, ui_.truncate_text(v.empty() ? "Not specified" : v, FontStyle::Mono, 16, 220),
                            FontStyle::Mono, 16, theme.text_primary);
    };
    meta_kv(0, "Content ID", details_entry_.content_id);
    meta_kv(1, "Category", category_display_name(details_entry_.category));
    meta_kv(2, "Version", details_entry_.version);
    meta_kv(3, "Region", details_entry_.region);
    meta_kv(4, "File Size", format_bytes(details_entry_.file_size));
    meta_kv(5, "Firmware", details_entry_.compatibility);

    // Right column: Title, Developer, Release Date, Description, Dependencies, Install Instructions, Hash, URL
    int rx = ax + aw + 36;
    int rw = mw - aw - 108;
    int ry = my + 36;

    ui_.draw_text(rx, ry, ui_.truncate_text(details_entry_.name, FontStyle::Bold, 34, rw),
                  FontStyle::Bold, 34, theme.text_primary);
    ry += 48;

    std::string sub = "Developer: " + (details_entry_.developer.empty() ? "Unknown / Community" : details_entry_.developer) +
                      "   |   Released: " + (details_entry_.release_date.empty() ? "N/A" : details_entry_.release_date);
    ui_.draw_text(rx, ry, sub, FontStyle::Regular, 18, theme.text_secondary);
    ry += 40;

    // Description box
    ui_.fill_rounded_rect(rx, ry, rw, 150, 14, theme.card_bg);
    ui_.draw_text(rx + 18, ry + 12, "Description", FontStyle::Bold, 16, theme.accent_primary);
    std::string desc = details_entry_.description.empty()
                           ? "No extended description provided by this catalog entry."
                           : details_entry_.description;
    ui_.draw_text_wrapped(rx + 18, ry + 40, rw - 36, 4, 24, desc, FontStyle::Regular, 18, theme.text_primary);
    ry += 166;

    // Dependencies & Install Instructions
    ui_.fill_rounded_rect(rx, ry, rw, 166, 14, theme.card_bg);
    ui_.draw_text(rx + 18, ry + 12, "Dependencies & Installation Notes", FontStyle::Bold, 16, theme.accent_secondary);
    std::string deps_str = "Dependencies: ";
    if (details_entry_.dependencies.empty()) {
        deps_str += "None listed";
    } else {
        for (std::size_t i = 0; i < details_entry_.dependencies.size(); ++i) {
            if (i > 0) deps_str += ", ";
            deps_str += details_entry_.dependencies[i];
        }
    }
    ui_.draw_text(rx + 18, ry + 40, ui_.truncate_text(deps_str, FontStyle::Regular, 17, rw - 36),
                  FontStyle::Regular, 17, theme.text_secondary);
    std::string inst = details_entry_.install_instructions.empty()
                           ? "Download to local storage and install via authorized PS4 homebrew package manager."
                           : details_entry_.install_instructions;
    ui_.draw_text_wrapped(rx + 18, ry + 72, rw - 36, 3, 24, inst, FontStyle::Regular, 17, theme.text_primary);
    ry += 182;

    // Source & Integrity Hash
    ui_.fill_rounded_rect(rx, ry, rw, 108, 14, theme.bg_midnight);
    ui_.draw_text(rx + 18, ry + 14, "Source URL:", FontStyle::Bold, 15, theme.text_muted);
    ui_.draw_text(rx + 130, ry + 14, ui_.truncate_text(details_entry_.source_url, FontStyle::Mono, 15, rw - 150),
                  FontStyle::Mono, 15, theme.text_secondary);
    ui_.draw_text(rx + 18, ry + 46, "SHA-256:", FontStyle::Bold, 15, theme.text_muted);
    ui_.draw_text(rx + 130, ry + 46,
                  details_entry_.integrity_hash.empty() ? "Not provided by catalog" : details_entry_.integrity_hash,
                  FontStyle::Mono, 15,
                  details_entry_.integrity_hash.empty() ? theme.text_muted : theme.status_ok);
    ui_.draw_text(rx + 18, ry + 76, "Catalog ID:", FontStyle::Bold, 15, theme.text_muted);
    ui_.draw_text(rx + 130, ry + 76, details_entry_.source_id, FontStyle::Mono, 15, theme.text_secondary);

    // Action buttons row
    int by = my + mh - 86;
    bool fav = catalog_.is_favorite(details_entry_.uid);
    const std::string btns[3] = {
        "Download Package",
        fav ? "Remove Favorite" : "Add to Favorites",
        "Close"
    };
    int bw = 270;
    for (int i = 0; i < 3; ++i) {
        int bx = rx + i * (bw + 20);
        bool focused = (details_btn_idx_ == i);
        SDL_Color bg = focused ? theme.accent_primary : theme.card_bg;
        ui_.fill_rounded_rect(bx, by, bw, 54, 12, bg);
        ui_.draw_rounded_rect(bx, by, bw, 54, 12, focused ? theme.text_primary : theme.border_subtle, focused ? 2 : 1);
        ui_.draw_text_centered(bx + bw / 2, by + 16, btns[i], FontStyle::Bold, 20, theme.text_primary);
    }
}

void Application::render_options_modal(const ThemePalette& theme) {
    ui_.fill_rect(0, 0, UiRenderer::kLogicalWidth, UiRenderer::kLogicalHeight, theme.modal_backdrop);

    const int mw = 520;
    const int mh = 510;
    const int mx = (UiRenderer::kLogicalWidth - mw) / 2;
    const int my = (UiRenderer::kLogicalHeight - mh) / 2;

    ui_.fill_rounded_rect(mx, my, mw, mh, 18, theme.panel_surface);
    ui_.draw_rounded_rect(mx, my, mw, mh, 18, theme.accent_primary, 2);
    ui_.draw_text(mx + 28, my + 22, "Quick Actions [OPTIONS]", FontStyle::Bold, 26, theme.text_primary);

    const std::string items[7] = {
        "Search Current Category",
        std::string("Cycle Sort (") + sort_field_name(filter_.sort) + ")",
        "Cycle Region Filter (" + (filter_.region_filter.empty() ? std::string("All") : filter_.region_filter) + ")",
        view_mode_ == ViewMode::Grid ? "Switch to List View" : "Switch to Grid View",
        "Open Catalog Synchronization",
        "Add Custom JSON Source",
        "Open Settings"
    };

    for (int i = 0; i < 7; ++i) {
        int iy = my + 74 + i * 58;
        bool focused = (options_sel_ == i);
        ui_.fill_rounded_rect(mx + 22, iy, mw - 44, 48, 10, focused ? theme.accent_primary : theme.card_bg);
        ui_.draw_text(mx + 40, iy + 13, items[i], FontStyle::Bold, 19, theme.text_primary);
    }
}

void Application::render_toast(const ThemePalette& theme) {
    int tw = std::min(820, ui_.measure_text(toast_msg_, FontStyle::Bold, 19) + 56);
    int tx = UiRenderer::kLogicalWidth - tw - 34;
    int ty = UiRenderer::kLogicalHeight - kFooterH - 72;
    SDL_Color border = toast_is_error_ ? theme.status_err : theme.accent_primary;
    ui_.fill_rounded_rect(tx, ty, tw, 52, 12, theme.panel_surface);
    ui_.draw_rounded_rect(tx, ty, tw, 52, 12, border, 2);
    ui_.fill_circle(tx + 22, ty + 26, 6, toast_is_error_ ? theme.status_err : theme.status_ok);
    ui_.draw_text(tx + 38, ty + 15, ui_.truncate_text(toast_msg_, FontStyle::Bold, 19, tw - 54),
                  FontStyle::Bold, 19, theme.text_primary);
}

// ============================================================================
// GOLDHEN PLUGINS & CHEAT MANAGER (60 FPS PATCHES + JSON/SHN/MC4 CHEATS)
// ============================================================================

void Application::handle_plugins_action(NavAction action) {
    auto plugins = goldhen_.plugins();
    const int count = static_cast<int>(plugins.size());
    const int visible = 7;

    switch (action) {
        case NavAction::Back:
        case NavAction::Left:
            focus_zone_ = FocusZone::Sidebar;
            break;
        case NavAction::Up:
            if (count > 0 && plugin_sel_ > 0) --plugin_sel_;
            break;
        case NavAction::Down:
            if (count > 0 && plugin_sel_ + 1 < count) ++plugin_sel_;
            break;
        case NavAction::Confirm:
            if (plugin_sel_ >= 0 && plugin_sel_ < count) {
                const auto& p = plugins[static_cast<std::size_t>(plugin_sel_)];
                if (!p.installed) {
                    goldhen_.update_single_plugin_async(p.id);
                    show_toast("Installing latest " + p.name + "...");
                } else {
                    std::string msg;
                    bool ok = goldhen_.toggle_plugin_enabled(p.id, msg);
                    show_toast(msg, !ok);
                }
            }
            break;
        case NavAction::Triangle:
            goldhen_.update_all_plugins_async();
            show_toast("Downloading all latest GoldHEN & Community plugins...");
            break;
        case NavAction::Square:
            goldhen_.install_60fps_preset_async();
            show_toast("Installing 60 FPS All-Games Setup (game_patch + fliprate_remover + 794 XML patches)...");
            break;
        case NavAction::R2:
            if (plugin_sel_ >= 0 && plugin_sel_ < count) {
                const auto& p = plugins[static_cast<std::size_t>(plugin_sel_)];
                goldhen_.update_single_plugin_async(p.id);
                show_toast("Force updating " + p.name + " from GitHub...");
            }
            break;
        case NavAction::L2:
            goldhen_.refresh_local_state();
            show_toast("Refreshed " + goldhen_.goldhen_root() + "/plugins.ini");
            break;
        default:
            break;
    }

    if (plugin_sel_ < plugin_scroll_) plugin_scroll_ = plugin_sel_;
    if (plugin_sel_ >= plugin_scroll_ + visible) plugin_scroll_ = plugin_sel_ - visible + 1;
}

void Application::handle_cheats_action(NavAction action) {
    const int visible = 10;
    if (cheats_subtab_ == CheatsSubTab::Patches60Fps) {
        const int count = static_cast<int>(displayed_patches_.size());
        switch (action) {
            case NavAction::Back:
                if (!cheats_search_.empty() || patches_only_60fps_) {
                    cheats_search_.clear();
                    patches_only_60fps_ = false;
                    refresh_goldhen_views();
                    show_toast("Cleared patch search/filter");
                } else {
                    focus_zone_ = FocusZone::Sidebar;
                }
                break;
            case NavAction::Left:
                focus_zone_ = FocusZone::Sidebar;
                break;
            case NavAction::Up:
                if (count > 0 && patch_sel_ > 0) --patch_sel_;
                break;
            case NavAction::Down:
                if (count > 0 && patch_sel_ + 1 < count) ++patch_sel_;
                break;
            case NavAction::Confirm:
                if (patch_sel_ >= 0 && patch_sel_ < count) {
                    bool now_en = false;
                    std::string msg;
                    uint64_t h = displayed_patches_[static_cast<std::size_t>(patch_sel_)].hash;
                    bool ok = goldhen_.toggle_game_patch(h, now_en, msg);
                    refresh_goldhen_views();
                    show_toast(msg, !ok);
                }
                break;
            case NavAction::Triangle:
                open_cheats_search_keyboard();
                break;
            case NavAction::Square:
                goldhen_.update_everything_async();
                show_toast("Updating Plugins + 60 FPS Patches + Cheat Repository...");
                break;
            case NavAction::L2:
                patches_only_60fps_ = !patches_only_60fps_;
                patch_sel_ = 0;
                patch_scroll_ = 0;
                refresh_goldhen_views();
                show_toast(patches_only_60fps_ ? "Filter: 60 FPS / Unlock Patches Only" : "Filter: All Game Patches");
                break;
            case NavAction::R2:
                goldhen_.update_patches_pack_async();
                show_toast("Downloading latest 60 FPS & Game Patches Pack (PS-Game-Patch)...");
                break;
            default:
                break;
        }
        if (patch_sel_ < patch_scroll_) patch_scroll_ = patch_sel_;
        if (patch_sel_ >= patch_scroll_ + visible) patch_scroll_ = patch_sel_ - visible + 1;
    } else {
        const int count = static_cast<int>(displayed_cheats_.size());
        switch (action) {
            case NavAction::Back:
                if (!cheats_search_.empty()) {
                    cheats_search_.clear();
                    refresh_goldhen_views();
                    show_toast("Cleared cheat search");
                } else {
                    focus_zone_ = FocusZone::Sidebar;
                }
                break;
            case NavAction::Left:
                focus_zone_ = FocusZone::Sidebar;
                break;
            case NavAction::Up:
                if (count > 0 && cheat_sel_ > 0) --cheat_sel_;
                break;
            case NavAction::Down:
                if (count > 0 && cheat_sel_ + 1 < count) ++cheat_sel_;
                break;
            case NavAction::Confirm:
                if (cheat_sel_ >= 0 && cheat_sel_ < count) {
                    cheat_modal_entry_ = displayed_cheats_[static_cast<std::size_t>(cheat_sel_)];
                    cheat_modal_mods_.clear();
                    cheat_modal_credits_.clear();
                    cheat_modal_process_.clear();
                    goldhen_.load_cheat_details(cheat_modal_entry_, cheat_modal_mods_,
                                                cheat_modal_credits_, cheat_modal_process_);
                    cheat_modal_scroll_ = 0;
                    cheat_modal_open_ = true;
                }
                break;
            case NavAction::Triangle:
                open_cheats_search_keyboard();
                break;
            case NavAction::Square:
                goldhen_.update_everything_async();
                show_toast("Updating Plugins + 60 FPS Patches + Cheat Repository...");
                break;
            case NavAction::L2:
                goldhen_.refresh_local_state();
                refresh_goldhen_views();
                show_toast("Rescanned " + goldhen_.goldhen_root() + "/cheats");
                break;
            case NavAction::R2:
                goldhen_.update_cheats_pack_async();
                show_toast("Downloading latest GoldHEN Cheat Repository (JSON/SHN/MC4)...");
                break;
            default:
                break;
        }
        if (cheat_sel_ < cheat_scroll_) cheat_scroll_ = cheat_sel_;
        if (cheat_sel_ >= cheat_scroll_ + visible) cheat_scroll_ = cheat_sel_ - visible + 1;
    }
}

void Application::handle_cheat_modal_action(NavAction action) {
    const int max_visible = 13;
    const int total = static_cast<int>(cheat_modal_mods_.size());
    switch (action) {
        case NavAction::Back:
        case NavAction::Confirm:
            cheat_modal_open_ = false;
            break;
        case NavAction::Up:
            if (cheat_modal_scroll_ > 0) --cheat_modal_scroll_;
            break;
        case NavAction::Down:
            if (cheat_modal_scroll_ + max_visible < total) ++cheat_modal_scroll_;
            break;
        default:
            break;
    }
}

void Application::render_plugins_view(const ThemePalette& theme) {
    const int x = kMainX + 34;
    const int y = kContentY + 14;
    const int w = kMainW - 68;
    const int h = kContentH - 20;

    // Top command & progress banner
    const int banner_h = 114;
    ui_.fill_rounded_rect(x, y, w, banner_h, 14, theme.panel_surface);
    ui_.draw_rounded_rect(x, y, w, banner_h, 14, theme.border_subtle, 1);

    ui_.draw_text(x + 22, y + 14, "GoldHEN Plugin Loader & 60 FPS All-Games Manager",
                  FontStyle::Bold, 22, theme.text_primary);
    ui_.draw_text(x + 22, y + 44,
                  "Auto-manages " + goldhen_.goldhen_root() + "/plugins/*.prx & plugins.ini  |  "
                  "Press [] for One-Click 60 FPS Setup (game_patch + fliprate_remover + 794 XML patches)",
                  FontStyle::Regular, 15, theme.text_secondary);

    auto gp = goldhen_.task_progress();
    if (gp.active) {
        ui_.draw_text(x + 22, y + 72, gp.stage, FontStyle::Bold, 15, theme.accent_secondary);
        ui_.draw_progress_bar(x + 22, y + 94, w - 44, 9, gp.progress,
                              theme.bg_midnight, theme.accent_primary, theme.accent_secondary);
    } else if (!gp.last_message.empty()) {
        ui_.draw_text(x + 22, y + 76,
                      "Last Status: " + ui_.truncate_text(gp.last_message, FontStyle::Regular, 15, w - 160),
                      FontStyle::Regular, 15, gp.last_error ? theme.status_err : theme.status_ok);
    } else {
        ui_.draw_text(x + 22, y + 76,
                      "Enable GoldHEN -> Settings -> Plugins -> Enable Plugins Loader, then reboot or relaunch game.",
                      FontStyle::Regular, 15, theme.text_muted);
    }

    auto plugins = goldhen_.plugins();
    int list_y = y + banner_h + 14;
    int row_h = 98;
    int gap = 10;
    int visible = std::max(1, (h - banner_h - 16) / (row_h + gap));
    int end = std::min(static_cast<int>(plugins.size()), plugin_scroll_ + visible);

    for (int i = plugin_scroll_; i < end; ++i) {
        const auto& p = plugins[static_cast<std::size_t>(i)];
        int ry = list_y + (i - plugin_scroll_) * (row_h + gap);
        bool sel = (i == plugin_sel_) && (focus_zone_ == FocusZone::MainContent);

        ui_.fill_rounded_rect(x, ry, w, row_h, 14, sel ? theme.card_hover : theme.card_bg);
        ui_.draw_rounded_rect(x, ry, w, row_h, 14, sel ? theme.accent_primary : theme.border_subtle, sel ? 2 : 1);

        // Left status indicator bar
        SDL_Color bar_col = p.enabled ? theme.status_ok : (p.installed ? theme.accent_secondary : theme.text_muted);
        ui_.fill_rounded_rect(x + 6, ry + 12, 5, row_h - 24, 3, bar_col);

        // Title & category badges
        ui_.draw_text(x + 24, ry + 12, p.name, FontStyle::Bold, 21, theme.text_primary);
        int nw = ui_.measure_text(p.name, FontStyle::Bold, 21);
        ui_.draw_pill(x + 38 + nw, ry + 13, p.category, 13, theme.bg_midnight, theme.text_secondary);
        int cw = ui_.measure_text(p.category, FontStyle::Bold, 13) + 22;
        if (p.recommended_60fps) {
            ui_.draw_pill(x + 48 + nw + cw, ry + 13, "60 FPS ESSENTIAL", 13, theme.status_warn, theme.bg_midnight);
        }

        // Description
        ui_.draw_text(x + 24, ry + 43, ui_.truncate_text(p.description, FontStyle::Regular, 15, w - 300),
                      FontStyle::Regular, 15, theme.text_secondary);

        // Bottom metadata line
        std::string meta = "File: " + p.filename + "   |   Latest: " + p.version +
                           "   |   Repo: " + p.repo;
        if (p.installed && p.installed_size > 0) {
            meta += "   |   " + format_bytes(p.installed_size);
        }
        ui_.draw_text(x + 24, ry + 69, ui_.truncate_text(meta, FontStyle::Mono, 13, w - 300),
                      FontStyle::Mono, 13, theme.text_muted);

        // Right-side status pill + action hint
        std::string st_txt = p.enabled ? "ENABLED" : (p.installed ? "INSTALLED (OFF)" : "NOT INSTALLED");
        SDL_Color st_bg = p.enabled ? theme.status_ok : (p.installed ? theme.accent_primary : theme.bg_midnight);
        SDL_Color st_fg = (p.enabled || p.installed) ? theme.bg_midnight : theme.text_muted;
        int stw = ui_.measure_text(st_txt, FontStyle::Bold, 15) + 26;
        ui_.draw_pill(x + w - stw - 20, ry + 18, st_txt, 15, st_bg, st_fg);

        std::string act_txt = !p.installed ? "[X] Install Latest" : (p.enabled ? "[X] Disable" : "[X] Enable");
        ui_.draw_text_right(x + w - 22, ry + 58, act_txt, FontStyle::Mono, 14,
                            sel ? theme.accent_secondary : theme.text_muted);
    }
}

void Application::render_cheats_view(const ThemePalette& theme) {
    const int x = kMainX + 34;
    const int y = kContentY + 14;
    const int w = kMainW - 68;
    const int h = kContentH - 20;

    // Sub-tab bar
    const int tab_h = 54;
    int tab_w = 430;
    const std::string tab_labels[2] = {
        "60 FPS & Game Patches (" + std::to_string(displayed_patches_.size()) + ")",
        "Cheat Manager — JSON/SHN/MC4 (" + std::to_string(displayed_cheats_.size()) + ")"
    };
    for (int t = 0; t < 2; ++t) {
        int tx = x + t * (tab_w + 14);
        bool active = (static_cast<int>(cheats_subtab_) == t);
        ui_.fill_rounded_rect(tx, y, tab_w, tab_h, 12, active ? theme.accent_primary : theme.panel_surface);
        ui_.draw_rounded_rect(tx, y, tab_w, tab_h, 12, active ? theme.text_primary : theme.border_subtle, active ? 2 : 1);
        ui_.draw_text_centered(tx + tab_w / 2, y + 16, tab_labels[t], FontStyle::Bold, 18,
                               active ? theme.text_primary : theme.text_secondary);
    }

    // Right-side search & filter status chips
    int rx = x + w;
    if (!cheats_search_.empty()) {
        std::string q = "Search: \"" + cheats_search_ + "\"";
        int qw = ui_.measure_text(q, FontStyle::Bold, 15) + 24;
        rx -= qw;
        ui_.draw_pill(rx, y + 12, q, 15, theme.accent_secondary, theme.bg_midnight);
        rx -= 10;
    }
    if (cheats_subtab_ == CheatsSubTab::Patches60Fps && patches_only_60fps_) {
        std::string f = "60 FPS ONLY";
        int fw = ui_.measure_text(f, FontStyle::Bold, 15) + 24;
        rx -= fw;
        ui_.draw_pill(rx, y + 12, f, 15, theme.status_warn, theme.bg_midnight);
    }

    // Status / progress strip
    int strip_y = y + tab_h + 12;
    int strip_h = 54;
    ui_.fill_rounded_rect(x, strip_y, w, strip_h, 12, theme.panel_surface);
    auto gp = goldhen_.task_progress();
    if (gp.active) {
        ui_.draw_text(x + 18, strip_y + 8, gp.stage, FontStyle::Bold, 15, theme.accent_secondary);
        ui_.draw_progress_bar(x + 18, strip_y + 34, w - 36, 9, gp.progress,
                              theme.bg_midnight, theme.accent_primary, theme.accent_secondary);
    } else {
        std::string info = (cheats_subtab_ == CheatsSubTab::Patches60Fps)
            ? ("Patches Dir: " + goldhen_.goldhen_root() + "/patches/xml  |  Pack: " + goldhen_.patches_version() +
               "  |  Toggle [X] writes exact game_patch.prx 0x*.txt setting")
            : ("Cheats Dir: " + goldhen_.goldhen_root() + "/cheats/{json,shn,mc4}  |  Pack: " + goldhen_.cheats_version() +
               "  |  Press [X] to inspect cheats; hold SHARE/OPTIONS in-game for GoldHEN Cheat Menu");
        ui_.draw_text(x + 18, strip_y + 17, ui_.truncate_text(info, FontStyle::Regular, 15, w - 36),
                      FontStyle::Regular, 15, theme.text_secondary);
    }

    int list_y = strip_y + strip_h + 12;
    int list_h = h - tab_h - strip_h - 24;
    const int row_h = 66;
    const int gap = 8;
    const int visible = std::max(1, list_h / (row_h + gap));

    if (cheats_subtab_ == CheatsSubTab::Patches60Fps) {
        if (displayed_patches_.empty()) {
            ui_.fill_rounded_rect(x, list_y, w, 240, 16, theme.card_bg);
            ui_.draw_text_centered(x + w / 2, list_y + 62,
                                   cheats_search_.empty() ? "No 60 FPS / Game Patches Installed Yet"
                                                          : "No Patches Match Your Search Filter",
                                   FontStyle::Bold, 26, theme.text_primary);
            ui_.draw_text_centered(x + w / 2, list_y + 114,
                                   "Press [R2] to download the latest PS-Game-Patch Pack (794+ XML 60 FPS & resolution patches)",
                                   FontStyle::Regular, 18, theme.accent_secondary);
            ui_.draw_text_centered(x + w / 2, list_y + 150,
                                   "or press [] to update Plugins + 60 FPS Patches + GoldHEN Cheat Repository all at once.",
                                   FontStyle::Regular, 17, theme.text_secondary);
            return;
        }

        int end = std::min(static_cast<int>(displayed_patches_.size()), patch_scroll_ + visible);
        for (int i = patch_scroll_; i < end; ++i) {
            const auto& item = displayed_patches_[static_cast<std::size_t>(i)];
            int ry = list_y + (i - patch_scroll_) * (row_h + gap);
            bool sel = (i == patch_sel_) && (focus_zone_ == FocusZone::MainContent);

            ui_.fill_rounded_rect(x, ry, w, row_h, 12, sel ? theme.card_hover : theme.card_bg);
            ui_.draw_rounded_rect(x, ry, w, row_h, 12, sel ? theme.accent_primary : theme.border_subtle, sel ? 2 : 1);

            // Toggle badge
            ui_.draw_pill(x + 14, ry + 18, item.enabled ? "ON" : "OFF", 14,
                          item.enabled ? theme.status_ok : theme.bg_midnight,
                          item.enabled ? theme.bg_midnight : theme.text_muted);

            // Title ID pill
            ui_.draw_pill(x + 86, ry + 18, item.title_id, 14, theme.panel_surface, theme.accent_primary);

            // Game title & patch name
            ui_.draw_text(x + 218, ry + 10, ui_.truncate_text(item.game_title, FontStyle::Bold, 18, w - 580),
                          FontStyle::Bold, 18, theme.text_primary);
            bool is60 = (to_lower_ascii(item.patch_name).find("60") != std::string::npos);
            ui_.draw_text(x + 218, ry + 36, ui_.truncate_text(item.patch_name, FontStyle::Bold, 15, w - 580),
                          FontStyle::Bold, 15, is60 ? theme.status_warn : theme.accent_secondary);

            // Right metadata: app_ver, author, hash
            char hbuf[32];
            std::snprintf(hbuf, sizeof(hbuf), "0x%016llx", static_cast<unsigned long long>(item.hash));
            std::string rmeta = "v" + item.app_ver + (item.author.empty() ? "" : ("  |  " + item.author));
            ui_.draw_text_right(x + w - 20, ry + 12, ui_.truncate_text(rmeta, FontStyle::Regular, 14, 330),
                                FontStyle::Regular, 14, theme.text_secondary);
            ui_.draw_text_right(x + w - 20, ry + 38, hbuf, FontStyle::Mono, 13, theme.text_muted);
        }
    } else {
        if (displayed_cheats_.empty()) {
            ui_.fill_rounded_rect(x, list_y, w, 240, 16, theme.card_bg);
            ui_.draw_text_centered(x + w / 2, list_y + 62,
                                   cheats_search_.empty() ? "No GoldHEN Cheats Installed Yet"
                                                          : "No Cheats Match Your Search Filter",
                                   FontStyle::Bold, 26, theme.text_primary);
            ui_.draw_text_centered(x + w / 2, list_y + 114,
                                   "Press [R2] to download the latest official GoldHEN Cheat Repository (JSON / SHN / MC4)",
                                   FontStyle::Regular, 18, theme.status_ok);
            ui_.draw_text_centered(x + w / 2, list_y + 150,
                                   "or press [] to update Plugins + 60 FPS Patches + Cheat Repository all at once.",
                                   FontStyle::Regular, 17, theme.text_secondary);
            return;
        }

        int end = std::min(static_cast<int>(displayed_cheats_.size()), cheat_scroll_ + visible);
        for (int i = cheat_scroll_; i < end; ++i) {
            const auto& c = displayed_cheats_[static_cast<std::size_t>(i)];
            int ry = list_y + (i - cheat_scroll_) * (row_h + gap);
            bool sel = (i == cheat_sel_) && (focus_zone_ == FocusZone::MainContent);

            ui_.fill_rounded_rect(x, ry, w, row_h, 12, sel ? theme.card_hover : theme.card_bg);
            ui_.draw_rounded_rect(x, ry, w, row_h, 12, sel ? theme.accent_primary : theme.border_subtle, sel ? 2 : 1);

            SDL_Color fmt_col = (c.format == "JSON") ? theme.accent_secondary
                                                     : (c.format == "SHN" ? theme.status_ok : theme.status_warn);
            ui_.draw_pill(x + 14, ry + 18, c.format, 14, fmt_col, theme.bg_midnight);
            ui_.draw_pill(x + 98, ry + 18, c.title_id, 14, theme.panel_surface, theme.accent_primary);

            ui_.draw_text(x + 230, ry + 12, ui_.truncate_text(c.game_name, FontStyle::Bold, 19, w - 500),
                          FontStyle::Bold, 19, theme.text_primary);
            ui_.draw_text(x + 230, ry + 38, "Game Version: " + c.version + "   |   File: " + c.file_path,
                          FontStyle::Mono, 13, theme.text_muted);
            ui_.draw_text_right(x + w - 20, ry + 22, "[X] View Cheats", FontStyle::Bold, 15,
                                sel ? theme.accent_secondary : theme.text_secondary);
        }
    }
}

void Application::render_cheat_modal(const ThemePalette& theme) {
    ui_.fill_rect(0, 0, UiRenderer::kLogicalWidth, UiRenderer::kLogicalHeight, theme.modal_backdrop);

    const int mw = 1220;
    const int mh = 800;
    const int mx = (UiRenderer::kLogicalWidth - mw) / 2;
    const int my = (UiRenderer::kLogicalHeight - mh) / 2;

    ui_.fill_rounded_rect(mx, my, mw, mh, 20, theme.panel_surface);
    ui_.draw_rounded_rect(mx, my, mw, mh, 20, theme.accent_primary, 2);

    ui_.draw_text(mx + 30, my + 24, ui_.truncate_text(cheat_modal_entry_.game_name, FontStyle::Bold, 28, mw - 240),
                  FontStyle::Bold, 28, theme.text_primary);
    ui_.draw_pill(mx + mw - 180, my + 26, cheat_modal_entry_.title_id + " " + cheat_modal_entry_.format,
                  15, theme.accent_secondary, theme.bg_midnight);

    std::string meta = "Version: " + cheat_modal_entry_.version +
                       "   |   Process: " + (cheat_modal_process_.empty() ? "eboot.bin" : cheat_modal_process_) +
                       "   |   Credits: " + (cheat_modal_credits_.empty() ? "GoldHEN Community" : cheat_modal_credits_);
    ui_.draw_text(mx + 30, my + 64, ui_.truncate_text(meta, FontStyle::Regular, 16, mw - 60),
                  FontStyle::Regular, 16, theme.text_secondary);
    ui_.draw_text(mx + 30, my + 90,
                  "Installed in GoldHEN cheats directory — launch game & hold SHARE (or OPTIONS) to activate cheats in-game.",
                  FontStyle::Regular, 15, theme.status_ok);

    int ly = my + 124;
    int lh = mh - 196;
    ui_.fill_rounded_rect(mx + 26, ly, mw - 52, lh, 14, theme.bg_midnight);
    ui_.draw_rounded_rect(mx + 26, ly, mw - 52, lh, 14, theme.border_subtle, 1);

    const int max_vis = 13;
    int total = static_cast<int>(cheat_modal_mods_.size());
    int end = std::min(total, cheat_modal_scroll_ + max_vis);
    for (int i = cheat_modal_scroll_; i < end; ++i) {
        const auto& m = cheat_modal_mods_[static_cast<std::size_t>(i)];
        int ry = ly + 14 + (i - cheat_modal_scroll_) * 44;
        ui_.draw_text(mx + 44, ry, std::to_string(i + 1) + ".", FontStyle::Mono, 16, theme.text_muted);
        ui_.draw_text(mx + 90, ry, ui_.truncate_text(m.name, FontStyle::Bold, 17, mw - 310),
                      FontStyle::Bold, 17, theme.text_primary);
        if (!m.type.empty()) {
            ui_.draw_text_right(mx + mw - 46, ry + 2, m.type, FontStyle::Mono, 14, theme.accent_secondary);
        }
    }

    ui_.draw_text(mx + 30, my + mh - 48,
                  "Showing " + std::to_string(total) + " mod(s)   |   Up/Down: Scroll   |   [X] or [O]: Close",
                  FontStyle::Mono, 15, theme.text_secondary);
}

} // namespace pkgi
