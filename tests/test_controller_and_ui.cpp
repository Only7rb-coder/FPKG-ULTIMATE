#include "test_harness.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/input/input_manager.hpp"
#include "pkgi/ui/app.hpp"

#include "test_platform.hpp"

#include <cmath>
#include <cstdlib>

using namespace pkgi;

PKGI_TEST(controller_keyboard_direction_release_stops_repeat) {
    if (!SDL_WasInit(SDL_INIT_EVENTS)) {
        PKGI_EXPECT(SDL_InitSubSystem(SDL_INIT_EVENTS) == 0);
    }
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    SDL_Event down{};
    down.type = SDL_KEYDOWN;
    down.key.keysym.sym = SDLK_UP;
    down.key.repeat = 0;
    PKGI_EXPECT(SDL_PushEvent(&down) == 1);

    auto has_up = [](const std::vector<NavAction>& acts) {
        for (auto a : acts) if (a == NavAction::Up) return true;
        return false;
    };

    InputManager in;
    PKGI_EXPECT(has_up(in.poll(1000)));
    PKGI_EXPECT(!has_up(in.poll(1100)));
    PKGI_EXPECT(has_up(in.poll(1500)));

    SDL_Event up{};
    up.type = SDL_KEYUP;
    up.key.keysym.sym = SDLK_UP;
    PKGI_EXPECT(SDL_PushEvent(&up) == 1);
    PKGI_EXPECT(!has_up(in.poll(1520)));
    // After release, no further repeats should ever be emitted (stuck-moving guard).
    PKGI_EXPECT(!has_up(in.poll(2000)));
    PKGI_EXPECT(!has_up(in.poll(5000)));
}

PKGI_TEST(controller_circular_deadzone_math) {
    float ox = 0.0f, oy = 0.0f;
    // Inside deadzone -> clamped cleanly to zero
    InputManager::apply_circular_deadzone(0.15f, -0.10f, 0.30f, 0.05f, ox, oy);
    PKGI_EXPECT(std::fabs(ox) < 1e-5f && std::fabs(oy) < 1e-5f);

    // Full deflection -> normalized to 1.0
    InputManager::apply_circular_deadzone(1.0f, 0.0f, 0.30f, 0.05f, ox, oy);
    PKGI_EXPECT(ox > 0.99f && std::fabs(oy) < 1e-5f);
}

PKGI_TEST(ui_controller_navigation_and_settings_persistence) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_ui");

    // Seed a cached homebrew catalog before launching headless Application
    {
        LocalDatabase seed_db(tmp_root);
        PKGI_EXPECT(seed_db.init());
        std::string err;
        PKGI_EXPECT(seed_db.save_catalog_cache("homebrew", R"({
          "DATA": {
            "https://example.org/a.pkg": {"title_id":"HB00001","name":"Alpha HB","region":"USA","size":1048576,"version":"1.00","min_fw":"5.05+"},
            "https://example.org/b.pkg": {"title_id":"HB00002","name":"Beta HB","region":"EUR","size":2097152,"version":"1.05","min_fw":"9.00+"}
          }
        })", err));
    }

    Application app(tmp_root, pkgi_test_platform::asset_dir());
    PKGI_EXPECT(app.init(true, false));

    // Starts on Homebrew with 2 cached entries
    PKGI_EXPECT(app.current_category() == CategoryId::Homebrew);
    PKGI_EXPECT_EQ(app.visible_catalog_count(), static_cast<std::size_t>(2));
    PKGI_EXPECT(app.focus_zone() == FocusZone::Sidebar);

    // Navigate into Grid View -> Toggle List View -> Toggle Favorite -> Open Details -> Close
    app.dispatch_action(NavAction::Confirm);
    PKGI_EXPECT(app.focus_zone() == FocusZone::MainContent);
    PKGI_EXPECT(app.view_mode() == ViewMode::Grid);

    app.dispatch_action(NavAction::R2);
    PKGI_EXPECT(app.view_mode() == ViewMode::List);

    app.dispatch_action(NavAction::Square); // Favorite first item
    PKGI_EXPECT_EQ(app.catalog().category_count(CategoryId::Favorites), static_cast<std::size_t>(1));

    app.dispatch_action(NavAction::Confirm); // Open details modal
    PKGI_EXPECT(app.is_details_open());
    app.render_frame();
    app.dispatch_action(NavAction::Back);
    PKGI_EXPECT(!app.is_details_open());

    // Open & close Options menu
    app.dispatch_action(NavAction::Options);
    PKGI_EXPECT(app.is_options_open());
    app.render_frame();
    app.dispatch_action(NavAction::Back);
    PKGI_EXPECT(!app.is_options_open());

    // Cycle through all 14 categories with R1
    for (int i = 0; i < static_cast<int>(CategoryId::COUNT); ++i) {
        app.dispatch_action(NavAction::R1);
        app.render_frame();
    }
    PKGI_EXPECT(app.current_category() == CategoryId::Homebrew);

    // Jump to Settings -> switch tabs with R1 -> toggle theme preset -> verify persisted
    app.dispatch_action(NavAction::Back); // back to sidebar
    while (app.current_screen() != PrimaryScreen::Settings) {
        app.dispatch_action(NavAction::Down);
    }
    app.dispatch_action(NavAction::Confirm); // focus settings
    ThemePreset before = app.settings().get().theme;
    app.dispatch_action(NavAction::Confirm); // cycle theme preset
    PKGI_EXPECT(app.settings().get().theme != before);

    app.dispatch_action(NavAction::R1);
    PKGI_EXPECT(app.settings_tab() == SettingsTab::Network);
    app.render_frame();

    app.shutdown();
    pkgi_test_platform::remove_temp_dir(tmp_root);
}
