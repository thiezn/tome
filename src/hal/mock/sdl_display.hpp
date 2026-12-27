#pragma once

#ifdef TOME_HAS_SDL2

#include "hal/display.hpp"
#include "hal/input.hpp"
#include "hal/mock/mock_hal.hpp"

#include <string>

struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;

namespace tome::hal::mock {

class SdlSimulatorDisplay : public MockDisplay, public InputHAL {
public:
    SdlSimulatorDisplay(int panel_w = kKoboLibraColourWidth,
                        int panel_h = kKoboLibraColourHeight,
                        int window_w = 632,
                        int window_h = 840,
                        const std::string& title = "Tome — Kobo Libra Colour Simulator");
    ~SdlSimulatorDisplay() override;

    SdlSimulatorDisplay(const SdlSimulatorDisplay&) = delete;
    SdlSimulatorDisplay& operator=(const SdlSimulatorDisplay&) = delete;

    bool init();
    void flush(const Rect& region, RefreshMode mode) override;

    bool poll_event(InputEvent& out, int timeout_ms) override;
    void rescan_devices() override {}

private:
    void present();
    int to_panel_x(int wx) const;
    int to_panel_y(int wy) const;

    int win_w_;
    int win_h_;
    std::string title_;
    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    bool initialized_ = false;
};

}  // namespace tome::hal::mock

#endif  // TOME_HAS_SDL2
