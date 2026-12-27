#ifdef TOME_HAS_SDL2

#include "hal/mock/sdl_display.hpp"

#include "hal/bluetooth.hpp"

#include <SDL.h>

namespace tome::hal::mock {

SdlSimulatorDisplay::SdlSimulatorDisplay(int panel_w, int panel_h, int window_w, int window_h,
                                         const std::string& title)
    : MockDisplay(panel_w, panel_h, kKoboLibraColourDpi),
      win_w_(window_w),
      win_h_(window_h),
      title_(title) {}

SdlSimulatorDisplay::~SdlSimulatorDisplay() {
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    if (initialized_) SDL_Quit();
}

bool SdlSimulatorDisplay::init() {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return false;
    initialized_ = true;

    window_ = SDL_CreateWindow(title_.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               win_w_, win_h_, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!window_) return false;

    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer_) return false;

    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                 width_, height_);
    if (!texture_) return false;

    present();
    return true;
}

void SdlSimulatorDisplay::flush(const Rect& region, RefreshMode mode) {
    MockDisplay::flush(region, mode);
    present();
}

void SdlSimulatorDisplay::present() {
    if (!texture_ || !renderer_) return;
    SDL_UpdateTexture(texture_, nullptr, presented_.data(), width_ * static_cast<int>(sizeof(uint32_t)));
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
    SDL_RenderPresent(renderer_);

    if (window_) {
        const char* mode_name = "GC16";
        switch (stats_.last_mode) {
            case RefreshMode::FastMono:     mode_name = "DU"; break;
            case RefreshMode::FastStylus:   mode_name = "A2"; break;
            case RefreshMode::StandardText: mode_name = "GL16"; break;
            case RefreshMode::Color:        mode_name = "GLD16"; break;
            case RefreshMode::FullCleanup:  mode_name = "GC16"; break;
        }
        std::string wt = title_ + " [" + mode_name + " " +
                         std::to_string(stats_.last_region.w) + "x" +
                         std::to_string(stats_.last_region.h) + " @" +
                         std::to_string(stats_.last_region.x) + "," +
                         std::to_string(stats_.last_region.y) + "]";
        SDL_SetWindowTitle(window_, wt.c_str());
    }
}

int SdlSimulatorDisplay::to_panel_x(int wx) const {
    int cw = win_w_;
    int ch = win_h_;
    if (window_) SDL_GetWindowSize(window_, &cw, &ch);
    if (cw <= 0) return 0;
    return (wx * width_) / cw;
}

int SdlSimulatorDisplay::to_panel_y(int wy) const {
    int cw = win_w_;
    int ch = win_h_;
    if (window_) SDL_GetWindowSize(window_, &cw, &ch);
    if (ch <= 0) return 0;
    return (wy * height_) / ch;
}

bool SdlSimulatorDisplay::poll_event(InputEvent& out, int timeout_ms) {
    SDL_Event ev;
    int got = 0;
    if (timeout_ms < 0) {
        got = SDL_WaitEvent(&ev);
    } else if (timeout_ms > 0) {
        got = SDL_WaitEventTimeout(&ev, timeout_ms);
    } else {
        got = SDL_PollEvent(&ev);
    }
    if (!got) return false;

    out = {};
    out.timestamp_ms = SDL_GetTicks();

    switch (ev.type) {
        case SDL_QUIT:
            out.type = InputEventType::Quit;
            return true;

        case SDL_MOUSEBUTTONDOWN:
            if (ev.button.button == SDL_BUTTON_LEFT) {
                out.type = InputEventType::TouchDown;
                out.x = to_panel_x(ev.button.x);
                out.y = to_panel_y(ev.button.y);
                return true;
            }
            if (ev.button.button == SDL_BUTTON_RIGHT) {
                out.type = InputEventType::StylusDown;
                out.x = to_panel_x(ev.button.x);
                out.y = to_panel_y(ev.button.y);
                out.pressure = 512;
                return true;
            }
            break;

        case SDL_MOUSEMOTION:
            if (ev.motion.state & SDL_BUTTON_LMASK) {
                out.type = InputEventType::TouchMove;
                out.x = to_panel_x(ev.motion.x);
                out.y = to_panel_y(ev.motion.y);
                return true;
            }
            if (ev.motion.state & SDL_BUTTON_RMASK) {
                out.type = InputEventType::StylusMove;
                out.x = to_panel_x(ev.motion.x);
                out.y = to_panel_y(ev.motion.y);
                out.pressure = 512;
                return true;
            }
            break;

        case SDL_MOUSEBUTTONUP:
            if (ev.button.button == SDL_BUTTON_LEFT) {
                out.type = InputEventType::TouchUp;
                out.x = to_panel_x(ev.button.x);
                out.y = to_panel_y(ev.button.y);
                return true;
            }
            if (ev.button.button == SDL_BUTTON_RIGHT) {
                out.type = InputEventType::StylusUp;
                out.x = to_panel_x(ev.button.x);
                out.y = to_panel_y(ev.button.y);
                return true;
            }
            break;

        case SDL_KEYDOWN:
            switch (ev.key.keysym.sym) {
                case SDLK_RIGHT:
                case SDLK_PAGEDOWN:
                    out.type = InputEventType::KeyPress;
                    out.key = KeyCode::PageNext;
                    return true;
                case SDLK_LEFT:
                case SDLK_PAGEUP:
                    out.type = InputEventType::KeyPress;
                    out.key = KeyCode::PagePrev;
                    return true;
                case SDLK_ESCAPE:
                case SDLK_m:
                    out.type = InputEventType::KeyPress;
                    out.key = KeyCode::Menu;
                    return true;
                case SDLK_b:
                    out.type = InputEventType::BluetoothHidKey;
                    out.key = BluetoothHAL::map_8bitdo_keycode(106);  // KEY_RIGHT
                    out.raw_code = 106;
                    return true;
                case SDLK_1:
                    // Simulate Top-Left corner tap (Dark Mode)
                    out.type = InputEventType::KeyPress;
                    out.key = KeyCode::BtDarkMode;
                    return true;
                case SDLK_2:
                    // Simulate Top-Right corner / Touch Lock toggle
                    out.type = InputEventType::KeyPress;
                    out.key = KeyCode::Power;
                    return true;
                case SDLK_3:
                    out.type = InputEventType::KeyPress;
                    out.key = KeyCode::VolumeDown;
                    return true;
                case SDLK_4:
                    out.type = InputEventType::KeyPress;
                    out.key = KeyCode::VolumeUp;
                    return true;
                default:
                    break;
            }
            break;

        default:
            break;
    }

    return false;
}

}  // namespace tome::hal::mock

#endif  // TOME_HAS_SDL2
