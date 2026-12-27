#include "hal/mock/mock_hal.hpp"
#include "ui/app.hpp"

#ifdef TOME_HAS_KOBO_HAL
#include "hal/kobo/kobo_hal.hpp"
#endif

#ifdef TOME_HAS_SDL2
#include "hal/mock/sdl_display.hpp"
#endif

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
              << "  --open <file>             Open book immediately on startup\n"
              << "  --rotate <deg>            Touch rotation 0|90|180|270 (default: 0)\n"
              << "  --sim                     Run SDL2 desktop simulator\n"
              << "  --headless                Run single headless render pass and exit\n"
              << "  --dump-screenshots <dir>  Render UI screenshots (PPM) and exit\n"
              << "  --version                 Print version and exit\n";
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

    // 1. Library View
    app.set_view(tome::ui::AppView::Library);
    app.render();
    display.save_ppm((out_dir / "01_library.ppm").string());

    // 2. Reader View (Light Mode)
    app.open_book(sample_md.string());
    app.set_font_size(10.0f);
    app.tick(5000);  // Let the font-size toast expire for a clean reader capture.
    app.render();
    display.save_ppm((out_dir / "02_reader_light.ppm").string());

    // 3. Reader View (Dark Mode + toast HUD)
    app.toggle_dark_mode();
    app.render();
    display.save_ppm((out_dir / "03_reader_dark.ppm").string());

    // 4. Settings View (restore Light Mode for crisp readability)
    app.toggle_dark_mode();
    app.tick(10000);
    app.set_view(tome::ui::AppView::Settings);
    app.render();
    display.save_ppm((out_dir / "04_settings.ppm").string());

    // 5. OPDS Catalogs View
    app.set_view(tome::ui::AppView::Opds);
    app.render();
    display.save_ppm((out_dir / "05_opds.ppm").string());

    fs::remove_all(tmp_lib, ec);
    std::cout << "Saved 5 screenshots to " << out_dir << "\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    tome::ui::AppConfig cfg;
    bool use_sim = false;
    bool headless = false;
    int rotation = 0;
    std::string screenshot_dir;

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
        } else if (arg == "--open" && i + 1 < argc) {
            cfg.initial_book = argv[++i];
        } else if (arg == "--rotate" && i + 1 < argc) {
            rotation = std::stoi(argv[++i]);
        } else if (arg == "--dump-screenshots" && i + 1 < argc) {
            screenshot_dir = argv[++i];
        } else if (arg == "--sim") {
            use_sim = true;
        } else if (arg == "--headless") {
            headless = true;
        }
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
        tome::hal::mock::SdlSimulatorDisplay sim;
        if (!sim.init()) {
            std::cerr << "Failed to initialize SDL2 simulator\n";
            return 1;
        }
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;
        tome::ui::App app(sim, sim, light, wifi, bt, cfg);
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
    tome::hal::kobo::KoboDisplay display;
    if (!display.init()) {
        std::cerr << "Failed to open Kobo framebuffer /dev/fb0\n";
        return 1;
    }
    tome::hal::kobo::KoboInput input(display.width(), display.height(), rotation);
    input.init();
    tome::hal::kobo::KoboFrontlight light;
    tome::hal::kobo::KoboPowerWifi wifi(cfg.wifi_idle_timeout_sec);
    tome::hal::kobo::KoboBluetooth bt;
    tome::ui::App app(display, input, light, wifi, bt, cfg);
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
