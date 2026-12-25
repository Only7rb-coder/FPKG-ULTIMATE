#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "pkgi/core/ps4_notify.hpp"
#include "pkgi/ui/app.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#if defined(__PS4__)
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#endif

int main(int argc, char** argv) {
    std::string data_root = pkgi::fs::default_data_root();
    std::string asset_root = pkgi::fs::default_asset_root();
    bool headless_demo = false;
    std::string screenshot_dir;
    bool sync_on_demo = false;

#if !defined(__PS4__)
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            data_root = argv[++i];
        } else if (std::strcmp(argv[i], "--asset-dir") == 0 && i + 1 < argc) {
            asset_root = argv[++i];
        } else if (std::strcmp(argv[i], "--capture-screenshots") == 0 && i + 1 < argc) {
            headless_demo = true;
            screenshot_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--sync-live") == 0) {
            sync_on_demo = true;
        }
    }
#else
    (void)argc;
    (void)argv;
    (void)sync_on_demo;
    setvbuf(stdout, nullptr, _IONBF, 0);
    pkgi::send_ps4_notification("PKGi+ Ultimate: booting...");
    sceUserServiceInitialize(nullptr);
#endif

    pkgi::Application app(data_root, asset_root);
#if defined(__PS4__)
    pkgi::send_ps4_notification("PKGi+ Ultimate: initializing catalog and UI...");
#endif
    if (!app.init(headless_demo, false)) {
        std::fprintf(stderr, "Failed to initialize PKGi+ Ultimate\n");
#if defined(__PS4__)
        // Return to the PS4 shell instead of sleeping forever on the package splash.
        pkgi::send_ps4_notification("PKGi+ Ultimate: startup failed; check /data/pkgi_ultimate/pkgi_ultimate.log");
        sceKernelUsleep(500000);
#endif
        return 1;
    }

#if defined(__PS4__)
    pkgi::send_ps4_notification("PKGi+ Ultimate ready");
#endif

#if !defined(__PS4__)
    if (headless_demo && !screenshot_dir.empty()) {
        pkgi::fs::mkdir_p(screenshot_dir);
        if (sync_on_demo) {
            app.catalog().sync_all_blocking();
            app.refresh_catalog_view();
        }

        // 1. Homebrew Grid View (focused on first card)
        app.dispatch_action(pkgi::NavAction::Right);
        // Kick off lazy cover downloads and pump uploads for ~2.5s so live artwork displays
        for (int f = 0; f < 50; ++f) {
            app.update(0.05f);
            app.render_frame();
            SDL_Delay(50);
        }
        app.renderer().save_screenshot_bmp(pkgi::fs::join_path(screenshot_dir, "01_catalog_grid.bmp"));

        // 2. Content Details Modal
        app.dispatch_action(pkgi::NavAction::Confirm);
        app.update(0.2f);
        app.render_frame();
        app.renderer().save_screenshot_bmp(pkgi::fs::join_path(screenshot_dir, "02_content_details.bmp"));
        app.dispatch_action(pkgi::NavAction::Back);

        // 3. List View
        app.dispatch_action(pkgi::NavAction::R2);
        app.update(0.2f);
        app.render_frame();
        app.renderer().save_screenshot_bmp(pkgi::fs::join_path(screenshot_dir, "03_catalog_list.bmp"));

        // 4. Catalog Synchronization Screen
        app.dispatch_action(pkgi::NavAction::Back);
        while (app.current_screen() != pkgi::PrimaryScreen::CatalogSync) {
            app.dispatch_action(pkgi::NavAction::Down);
        }
        app.dispatch_action(pkgi::NavAction::Right);
        app.update(4.0f);
        app.render_frame();
        app.renderer().save_screenshot_bmp(pkgi::fs::join_path(screenshot_dir, "04_catalog_sync.bmp"));

        // 5. Settings Screen
        app.dispatch_action(pkgi::NavAction::Back);
        app.dispatch_action(pkgi::NavAction::Down);
        app.dispatch_action(pkgi::NavAction::Right);
        app.update(4.0f);
        app.render_frame();
        app.renderer().save_screenshot_bmp(pkgi::fs::join_path(screenshot_dir, "05_settings.bmp"));

        // 5b. Settings -> Debug Logs Tab (Theme=0 -> R1 wraps to DebugLogs=7)
        app.dispatch_action(pkgi::NavAction::R1);
        app.update(0.2f);
        app.render_frame();
        app.renderer().save_screenshot_bmp(pkgi::fs::join_path(screenshot_dir, "07_debug_logs.bmp"));

        // 6. Virtual Keyboard (Search)
        app.dispatch_action(pkgi::NavAction::Back);
        app.dispatch_action(pkgi::NavAction::R1); // jump to catalog
        app.dispatch_action(pkgi::NavAction::Triangle);
        app.update(0.2f);
        app.render_frame();
        app.renderer().save_screenshot_bmp(pkgi::fs::join_path(screenshot_dir, "06_virtual_keyboard.bmp"));

        app.shutdown();
        return 0;
    }
#endif

    int rc = app.run();
    app.shutdown();
    return rc;
}
