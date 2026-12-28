#include "hal/mock/mock_hal.hpp"
#include "ui/app.hpp"

#ifdef TOME_HAS_KOBO_HAL
#include "hal/kobo/kobo_hal.hpp"
#endif

#ifdef TOME_HAS_SDL2
#include "hal/mock/sdl_display.hpp"
#endif

#ifdef __linux__
#include <sys/prctl.h>
#endif

#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

volatile std::sig_atomic_t g_stop_requested = 0;

void handle_signal(int) { g_stop_requested = 1; }

void print_usage(const char* argv0) {
    std::cout << "Usage: " << argv0 << " [options]\n"
              << "  --library-dir <path>      Books directory (default: .)\n"
              << "  --data-dir <path>         Database & cache directory (default: ./tome_data)\n"
              << "  --fonts-dir <path>        Custom fonts directory (default: ./fonts if present)\n"
              << "  --open <file>             Open book immediately on startup\n"
              << "  --rotate <deg>            Touch rotation 0|90|180|270 (default: 0)\n"
              << "  --sim                     Run SDL2 desktop simulator\n"
              << "  --headless                Run single headless render pass and exit\n"
              << "  --dump-screenshots <dir>  Render UI screenshots (PPM) and exit\n"
              << "  --smoke-test <lib_dir>    Run automated UI & book-open smoke test and exit\n"
              << "  --version                 Print version and exit\n";
}

int run_smoke_test(const std::string& lib_dir) {
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;

    std::error_code ec;
    fs::path tmp_data = fs::temp_directory_path() / "tome_smoketest_data";
    fs::remove_all(tmp_data, ec);
    fs::create_directories(tmp_data, ec);

    tome::hal::mock::MockDisplay display;
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;

    tome::ui::AppConfig cfg;
    cfg.library_dir = lib_dir;
    cfg.data_dir = tmp_data.string();

    tome::ui::App app(display, input, light, wifi, bt, cfg);
    auto t0 = Clock::now();
    if (!app.init()) {
        std::cerr << "[SMOKE FAIL] app.init() failed\n";
        fs::remove_all(tmp_data, ec);
        return 1;
    }
    auto init_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    std::cout << "[SMOKE] init OK in " << init_ms << " ms, categories="
              << app.categories().size() << "\n";

    auto tap = [&](int x, int y, uint64_t ts = 100) {
        app.handle_event({tome::hal::InputEventType::TouchDown, x, y, 0,
                          tome::hal::KeyCode::Unknown, 0, ts});
        app.handle_event({tome::hal::InputEventType::TouchUp, x, y, 0,
                          tome::hal::KeyCode::Unknown, 0, ts + 40});
    };

    // Verify top-level folder list.
    app.render();
    if (app.categories().empty()) {
        std::cerr << "[SMOKE FAIL] no folders discovered in " << lib_dir << "\n";
        fs::remove_all(tmp_data, ec);
        return 2;
    }

    // Tap first folder row -> enter category.
    tap(300, 220, 100);
    if (app.current_category().empty()) {
        std::cerr << "[SMOKE FAIL] tapping folder row did not enter category\n";
        fs::remove_all(tmp_data, ec);
        return 3;
    }
    std::cout << "[SMOKE] entered folder '" << app.current_category() << "'\n";

    // Tap first book row -> open Reader view.
    t0 = Clock::now();
    tap(300, 220, 300);
    auto open_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    if (app.current_view() != tome::ui::AppView::Reader) {
        std::cerr << "[SMOKE FAIL] tapping book row did not open Reader\n";
        fs::remove_all(tmp_data, ec);
        return 4;
    }
    std::cout << "[SMOKE] opened first book in " << open_ms << " ms, pages="
              << app.chapter_page_count() << "\n";

    // Turn page forward & back, then open Settings (top 15% activation zone).
    app.next_page();
    app.prev_page();
    tap(632, 100, 600);
    if (app.current_view() != tome::ui::AppView::Settings) {
        std::cerr << "[SMOKE FAIL] top 15% tap did not open Settings\n";
        fs::remove_all(tmp_data, ec);
        return 5;
    }
    app.render();
    // Switch to Connectivity -> Books API (Page 2 -> OPDS Catalogs)
    auto tap_tag = [&](const std::string& tag, uint64_t ts) {
        app.render();
        const auto* r = app.settings_view().find_hit_tag(tag);
        if (!r) return false;
        tap(r->x + r->w / 2, r->y + r->h / 2, ts);
        return true;
    };
    if (!tap_tag("tab_connectivity", 800) || !tap_tag("conn_books_api", 900) ||
        !tap_tag("bapi_page_next", 950) || !tap_tag("bapi_opds", 1000)) {
        std::cerr << "[SMOKE FAIL] Settings -> Books API -> OPDS failed\n";
        fs::remove_all(tmp_data, ec);
        return 6;
    }
    if (app.current_view() != tome::ui::AppView::Opds) {
        std::cerr << "[SMOKE FAIL] OPDS view not opened\n";
        fs::remove_all(tmp_data, ec);
        return 6;
    }
    tap(1120, 80, 1200);  // [Back] -> Settings
    if (!tap_tag("topbar_library", 1400)) {
        std::cerr << "[SMOKE FAIL] topbar Library button failed\n";
        fs::remove_all(tmp_data, ec);
        return 7;
    }
    tap(900, 80, 1600);   // [Folders]
    if (app.current_view() != tome::ui::AppView::Library || !app.current_category().empty()) {
        std::cerr << "[SMOKE FAIL] return to Folders failed\n";
        fs::remove_all(tmp_data, ec);
        return 7;
    }

    // Power button standby enter & wake.
    app.handle_event({tome::hal::InputEventType::KeyPress, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 2000});
    app.handle_event({tome::hal::InputEventType::KeyRelease, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 2120});
    if (!app.is_sleeping()) {
        std::cerr << "[SMOKE FAIL] power short-press did not enter standby\n";
        fs::remove_all(tmp_data, ec);
        return 8;
    }
    app.handle_event({tome::hal::InputEventType::KeyPress, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 2500});
    app.handle_event({tome::hal::InputEventType::KeyRelease, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 2600});
    if (app.is_sleeping()) {
        std::cerr << "[SMOKE FAIL] second power press did not wake\n";
        fs::remove_all(tmp_data, ec);
        return 9;
    }

    // Time opening up to 5 real books across folders.
    auto all_books = app.database().list_books();
    std::size_t tested = 0;
    for (const auto& b : all_books) {
        if (tested >= 5) break;
        t0 = Clock::now();
        bool ok = app.open_book(b.path);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
        std::cout << "[SMOKE] book[" << tested << "] (" << b.format << ") "
                  << (ok ? "OK" : "FAIL") << " in " << ms << " ms: " << b.title << "\n";
        if (!ok) {
            fs::remove_all(tmp_data, ec);
            return 10;
        }
        app.render();
        ++tested;
    }

    fs::remove_all(tmp_data, ec);
    std::cout << "[SMOKE PASS] UI journey + " << tested << " books passed cleanly!\n";
    return 0;
}

int dump_screenshots(const std::string& out_dir_str) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path out_dir(out_dir_str);
    fs::create_directories(out_dir, ec);

    fs::path tmp_lib = fs::temp_directory_path() / "tome_screenshot_lib";
    fs::remove_all(tmp_lib, ec);
    fs::create_directories(tmp_lib, ec);

    fs::create_directories(tmp_lib / "Typography", ec);
    fs::create_directories(tmp_lib / "Engineering", ec);
    fs::create_directories(tmp_lib / "Field_Guides", ec);

    fs::path sample_md = tmp_lib / "Typography" / "Typography_on_EPaper.md";
    {
        std::ofstream f(sample_md);
        f << "# Typography on Electronic Paper\n\n"
          << "Reading long-form prose on a **300 DPI Kaleido 3** display rewards calm spacing, "
          << "clean serif forms, and balanced *Knuth-Plass* line breaking with compact "
          << "Liang-style hyphenation.\n\n"
          << "> Good typography disappears completely, leaving only the rhythm of the author's "
          << "thoughts across the quiet paper surface.\n\n"
          << "## Hardware Abstraction\n\n"
          << "Tome isolates Kobo Libra Colour drivers behind narrow C++17 interfaces so "
          << "layout, caching, and gesture logic can be verified offline without touching the "
          << "device framebuffer.\n\n"
          << "```cpp\n"
          << "display.flush(region, RefreshMode::StandardText);\n"
          << "if (corner == CornerSlot::TopRight) {\n"
          << "    gestures.set_touch_locked(!gestures.touch_locked());\n"
          << "}\n"
          << "```\n\n"
          << "---\n\n"
          << "With four configurable corner hotspots, physical page-turn buttons, and optional "
          << "8BitDo Micro Bluetooth control, navigation remains effortless in bright daylight "
          << "or warm low-light reading sessions.\n";
    }
    {
        std::ofstream f(tmp_lib / "Engineering" / "Design_Notes.txt");
        f << "Design Notes\n\nLightweight offline reader architecture for MediaTek MT8113.\n";
    }
    {
        std::ofstream f(tmp_lib / "Field_Guides" / "Field_Guide.html");
        f << "<html><head><title>Field Guide to E Ink</title></head><body>"
          << "<h1>Field Guide to E Ink</h1><p>Waveform selection and ghosting cleanup.</p>"
          << "</body></html>\n";
    }

    tome::hal::mock::MockDisplay display;
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;

    tome::ui::AppConfig cfg;
    cfg.library_dir = tmp_lib.string();
    cfg.data_dir = (tmp_lib / ".tome_data").string();
    tome::ui::App app(display, input, light, wifi, bt, cfg);
    if (!app.init()) {
        std::cerr << "Failed to initialize Tome for screenshot dump\n";
        fs::remove_all(tmp_lib, ec);
        return 1;
    }

    // Helper to tap a tagged SettingsView control cleanly.
    auto tap_xy = [&](int x, int y, uint64_t ts) {
        app.handle_event({tome::hal::InputEventType::TouchDown, x, y, 0,
                          tome::hal::KeyCode::Unknown, 0, ts});
        app.handle_event({tome::hal::InputEventType::TouchUp, x, y, 0,
                          tome::hal::KeyCode::Unknown, 0, ts + 40});
    };
    auto tap_tag = [&](const std::string& tag, uint64_t ts) {
        app.render();
        const auto* r = app.settings_view().find_hit_tag(tag);
        if (r) tap_xy(r->x + r->w / 2, r->y + r->h / 2, ts);
    };

    // 1. Library Folders View
    app.set_view(tome::ui::AppView::Library);
    app.render();
    display.save_ppm((out_dir / "01_library_folders.ppm").string());

    // 2. Library Books View (enter first folder)
    tap_xy(300, 220, 100);
    app.render();
    display.save_ppm((out_dir / "02_library_books.ppm").string());

    // 3. Reader View (Light Mode)
    app.open_book(sample_md.string());
    app.set_font_size(10.0f);
    app.tick(5000);  // Let the font-size toast expire for a clean reader capture.
    app.render();
    display.save_ppm((out_dir / "03_reader_light.ppm").string());

    // 4. Reader View (Dark Mode + toast HUD)
    app.toggle_dark_mode();
    app.render();
    display.save_ppm((out_dir / "04_reader_dark.ppm").string());

    // 5. Table of Contents View
    app.toggle_dark_mode();
    app.tick(10000);
    app.set_view(tome::ui::AppView::Toc);
    app.render();
    display.save_ppm((out_dir / "05_toc.ppm").string());

    // 6. Settings - Display Tab Page 1
    app.set_view(tome::ui::AppView::Settings);
    app.settings_view().set_overlay_mode(false);
    app.settings_view().open(tome::ui::SettingsTab::Display);
    app.render();
    display.save_ppm((out_dir / "06_settings_display_p1.ppm").string());

    // 7. Settings - Display Tab Page 2
    app.settings_view().set_current_page(1);
    app.render();
    display.save_ppm((out_dir / "07_settings_display_p2.ppm").string());

    // 8. Settings - Connectivity Tab
    app.settings_view().open(tome::ui::SettingsTab::Connectivity);
    app.render();
    display.save_ppm((out_dir / "08_settings_connectivity.ppm").string());

    // 9. Settings - Wi-Fi Submenu (powered on & scanned)
    app.settings_view().push_route(tome::ui::SettingsRoute::Wifi, "Wi-Fi");
    tap_tag("wifi_power", 200);
    app.tick(12000);
    app.render();
    display.save_ppm((out_dir / "09_settings_wifi.ppm").string());

    // 10. Settings - Wi-Fi Keyboard Modal (tap first secured network)
    tap_tag("wifi_net_0", 300);
    app.tick(15000);
    app.render();
    display.save_ppm((out_dir / "10_settings_wifi_keyboard.ppm").string());
    tap_tag("kb_cancel", 400);

    // 11. Settings - Bluetooth Submenu
    app.settings_view().open(tome::ui::SettingsTab::Connectivity);
    app.settings_view().push_route(tome::ui::SettingsRoute::Bluetooth, "Bluetooth");
    app.render();
    display.save_ppm((out_dir / "11_settings_bluetooth.ppm").string());

    // 12. Settings - 8BitDo Micro Configurator
    app.settings_view().push_route(tome::ui::SettingsRoute::BluetoothController, "8BitDo Micro");
    app.render();
    display.save_ppm((out_dir / "12_settings_8bitdo.ppm").string());

    // 13. Settings - Books API Submenu
    app.settings_view().open(tome::ui::SettingsTab::Connectivity);
    app.settings_view().push_route(tome::ui::SettingsRoute::BooksApi, "Books API");
    app.render();
    display.save_ppm((out_dir / "13_settings_books_api.ppm").string());

    // 13b. Settings - Books API Domains Manager
    app.settings_view().push_route(tome::ui::SettingsRoute::BooksApiDomains, "API Domains");
    app.render();
    display.save_ppm((out_dir / "13b_settings_books_api_domains.ppm").string());

    // 14. Settings - SSH Daemon Submenu
    app.settings_view().open(tome::ui::SettingsTab::Connectivity);
    app.settings_view().push_route(tome::ui::SettingsRoute::SshDaemon, "SSH Daemon");
    app.render();
    display.save_ppm((out_dir / "14_settings_ssh.ppm").string());

    // 15. Settings - Network Advanced Submenu
    app.settings_view().open(tome::ui::SettingsTab::Connectivity);
    app.settings_view().push_route(tome::ui::SettingsRoute::NetworkAdvanced, "Network Advanced");
    app.render();
    display.save_ppm((out_dir / "15_settings_network_adv.ppm").string());

    // 16. Settings - Interface Tab Page 1 (Corner Hotspots)
    app.settings_view().open(tome::ui::SettingsTab::Interface);
    app.render();
    display.save_ppm((out_dir / "16_settings_interface_p1.ppm").string());

    // 17. Settings - Interface Tab Page 2 (Device & System)
    app.settings_view().set_current_page(1);
    app.render();
    display.save_ppm((out_dir / "17_settings_interface_p2.ppm").string());

    // 18. Settings - Corner Config
    app.settings_view().open(tome::ui::SettingsTab::Interface);
    app.settings_view().push_route(tome::ui::SettingsRoute::CornerConfig, "Top Left", 0, 0);
    app.render();
    display.save_ppm((out_dir / "18_settings_corner_config.ppm").string());

    // 19. Settings - Corner Action Picker
    app.settings_view().push_route(tome::ui::SettingsRoute::CornerActionPicker, "Single Tap", 0, 0);
    app.render();
    display.save_ppm((out_dir / "19_settings_corner_picker.ppm").string());

    // 20. OPDS Catalogs View
    app.set_view(tome::ui::AppView::Opds);
    app.render();
    display.save_ppm((out_dir / "20_opds.ppm").string());

    // 20b. Online Books View
    app.online_books_view().open(tome::ui::OnlineTab::Popular, false);
    app.set_view(tome::ui::AppView::OnlineBooks);
    app.render();
    display.save_ppm((out_dir / "20b_online_books.ppm").string());

    // 21. USB Mass Storage View
    app.set_view(tome::ui::AppView::Usbms);
    app.render();
    display.save_ppm((out_dir / "21_usbms.ppm").string());

    // 22. Busy / Progress Indicator over Library Books View
    app.set_view(tome::ui::AppView::Library);
    app.render();
    app.show_busy_indicator("Opening book...", 45);
    display.save_ppm((out_dir / "22_busy_indicator.ppm").string());
    app.clear_busy_indicator();

    fs::remove_all(tmp_lib, ec);
    std::cout << "Saved 22 screenshots to " << out_dir << "\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef __linux__
    prctl(PR_SET_NAME, "tome", 0, 0, 0);
#endif
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    tome::ui::AppConfig cfg;
    bool use_sim = false;
    bool headless = false;
    int rotation = 0;
    std::string screenshot_dir;
    std::string smoke_dir;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--version") {
            std::cout << "tome 0.1.0\n";
            return 0;
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--library-dir" && i + 1 < argc) {
            cfg.library_dir = argv[++i];
        } else if (arg == "--data-dir" && i + 1 < argc) {
            cfg.data_dir = argv[++i];
        } else if (arg == "--fonts-dir" && i + 1 < argc) {
            cfg.fonts_dir = argv[++i];
        } else if (arg == "--open" && i + 1 < argc) {
            cfg.initial_book = argv[++i];
        } else if (arg == "--rotate" && i + 1 < argc) {
            rotation = std::stoi(argv[++i]);
        } else if (arg == "--dump-screenshots" && i + 1 < argc) {
            screenshot_dir = argv[++i];
        } else if (arg == "--smoke-test" && i + 1 < argc) {
            smoke_dir = argv[++i];
        } else if (arg == "--sim") {
            use_sim = true;
        } else if (arg == "--headless") {
            headless = true;
        }
    }

    if (!smoke_dir.empty()) {
        return run_smoke_test(smoke_dir);
    }

    if (!screenshot_dir.empty()) {
        return dump_screenshots(screenshot_dir);
    }

    (void)rotation;

    if (headless) {
        tome::hal::mock::MockDisplay display;
        tome::hal::mock::MockInput input;
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;
        tome::ui::App app(display, input, light, wifi, bt, cfg);
        if (!app.init()) {
            std::cerr << "Failed to initialize Tome\n";
            return 1;
        }
        app.render();
        return 0;
    }

#ifdef TOME_HAS_SDL2
    if (use_sim) {
        cfg.post_busy_cooldown_ms = 250;
        tome::hal::mock::SdlSimulatorDisplay sim;
        if (!sim.init()) {
            std::cerr << "Failed to initialize SDL2 simulator\n";
            return 1;
        }
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;
        tome::ui::App app(sim, sim, light, wifi, bt, cfg);
        app.set_external_stop_flag(&g_stop_requested);
        if (!app.init()) {
            std::cerr << "Failed to initialize Tome\n";
            return 1;
        }
        return app.run();
    }
#else
    (void)use_sim;
#endif

#ifdef TOME_HAS_KOBO_HAL
    cfg.post_busy_cooldown_ms = 250;
    tome::hal::kobo::KoboDisplay display;
    if (!display.init()) {
        std::cerr << "Failed to open Kobo framebuffer /dev/fb0\n";
        return 1;
    }
    tome::hal::kobo::KoboInput input(display.width(), display.height(), rotation);
    input.set_fb_rotate(display.fb_rotate());
    input.init();
    tome::hal::kobo::KoboFrontlight light;
    tome::hal::kobo::KoboPowerWifi wifi(cfg.wifi_idle_timeout_sec);
    tome::hal::kobo::KoboBluetooth bt;
    tome::hal::kobo::KoboSshService ssh;
    tome::ui::App app(display, input, light, wifi, bt, cfg, &ssh);
    app.set_external_stop_flag(&g_stop_requested);
    if (!app.init()) {
        std::cerr << "Failed to initialize Tome\n";
        return 1;
    }
    return app.run();
#else
    tome::hal::mock::MockDisplay display;
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::App app(display, input, light, wifi, bt, cfg);
    if (!app.init()) {
        std::cerr << "Failed to initialize Tome\n";
        return 1;
    }
    app.render();
    std::cout << "Tome built without Kobo HAL on this host. Use --sim or --headless.\n";
    return 0;
#endif
}
