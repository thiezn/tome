#include "hal/mock/mock_hal.hpp"
#include "ui/app.hpp"

#ifdef TOME_HAS_KOBO_HAL
#include "hal/kobo/kobo_hal.hpp"
#endif

#ifdef TOME_HAS_SDL2
#include "hal/mock/sdl_display.hpp"
#endif

#include <csignal>
#include <iostream>
#include <string>

namespace {

volatile std::sig_atomic_t g_stop_requested = 0;

void handle_signal(int) { g_stop_requested = 1; }

void print_usage(const char* argv0) {
    std::cout << "Usage: " << argv0 << " [options]\n"
              << "  --library-dir <path>   Books directory (default: .)\n"
              << "  --data-dir <path>      Database & cache directory (default: ./tome_data)\n"
              << "  --open <file>          Open book immediately on startup\n"
              << "  --rotate <deg>         Touch rotation 0|90|180|270 (default: 0)\n"
              << "  --sim                  Run SDL2 desktop simulator\n"
              << "  --headless             Run single headless render pass and exit\n"
              << "  --version              Print version and exit\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    tome::ui::AppConfig cfg;
    bool use_sim = false;
    bool headless = false;
    int rotation = 0;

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
        } else if (arg == "--sim") {
            use_sim = true;
        } else if (arg == "--headless") {
            headless = true;
        }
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
