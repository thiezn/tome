#pragma once

#include "doc/document.hpp"
#include "hal/bluetooth.hpp"
#include "hal/display.hpp"
#include "hal/frontlight.hpp"
#include "hal/gesture.hpp"
#include "hal/input.hpp"
#include "hal/power_wifi.hpp"
#include "layout/paginator.hpp"
#include "library/database.hpp"
#include "net/opds_client.hpp"
#include "render/font_manager.hpp"

#include <memory>
#include <string>
#include <vector>

namespace tome::ui {

enum class AppView {
    Reader,
    Library,
    Settings,
    Opds,
    Usbms
};

struct AppConfig {
    std::string library_dir = ".";
    std::string data_dir = "./tome_data";
    std::string initial_book;
    int full_refresh_interval = 8;
    int wifi_idle_timeout_sec = 60;
};

class App {
public:
    App(hal::DisplayHAL& display,
        hal::InputHAL& input,
        hal::FrontlightHAL& frontlight,
        hal::PowerWifiHAL& power_wifi,
        hal::BluetoothHAL& bluetooth,
        AppConfig config = {});

    bool init();
    bool open_book(const std::string& path);

    void handle_event(const hal::InputEvent& ev);
    void render();
    void tick(uint64_t now_ms);
    int run();

    // Inspection helpers for offline tests and screenshot generation
    AppView current_view() const { return view_; }
    void set_view(AppView v) {
        view_ = v;
        gestures_.set_ui_mode(view_ != AppView::Reader);
    }
    std::size_t current_chapter() const { return chapter_idx_; }
    std::size_t current_page() const { return page_idx_; }
    std::size_t chapter_page_count() const;
    bool is_touch_locked() const { return gestures_.touch_locked(); }
    bool is_sleeping() const { return sleeping_; }
    const std::string& current_category() const { return current_category_; }
    const std::vector<library::CategorySummary>& categories() const { return categories_; }
    const layout::LayoutConfig& layout_config() const { return layout_cfg_; }
    const std::string& last_toast() const { return toast_text_; }

    hal::GestureRecognizer& gestures() { return gestures_; }
    library::Database& database() { return db_; }

    void set_font_size(float pt);
    void set_font_family(render::FontFamily fam);
    void next_page();
    void prev_page();
    void toggle_dark_mode();
    void toggle_touch_lock();
    void toggle_standby();
    void trigger_power_off();
    void step_brightness(int delta);
    void step_warmth(int delta);

private:
    void load_settings();
    void save_settings();
    void save_current_book_state();
    void refresh_library_lists();
    void repaginate_current_chapter();
    void render_sleep_screen(const std::string& headline, const std::string& subtitle);
    void render_reader();
    void render_library();
    void render_settings();
    void render_opds();
    void render_usbms();
    void draw_toast(render::Canvas& canvas);
    void show_toast(const std::string& text);
    void prerender_neighbors();
    void render_page_into_buffer(std::size_t ch_idx, std::size_t pg_idx,
                                 std::vector<uint32_t>& buf);

    hal::DisplayHAL& display_;
    hal::InputHAL& input_;
    hal::FrontlightHAL& frontlight_;
    hal::PowerWifiHAL& power_wifi_;
    hal::BluetoothHAL& bluetooth_;
    AppConfig config_;

    hal::GestureRecognizer gestures_;
    render::FontManager fonts_;
    std::unique_ptr<layout::Paginator> paginator_;
    layout::PageRenderCache page_cache_{3};
    library::Database db_;
    net::OpdsClient opds_;

    AppView view_ = AppView::Library;
    AppView last_rendered_view_ = AppView::Usbms;  // sentinel so first render forces FullCleanup
    std::string last_rendered_category_ = "__INIT__";
    std::size_t library_page_ = 0;
    std::string current_category_;  // empty = folder list, "__ALL__" = all books, else folder name
    std::vector<library::CategorySummary> categories_;
    std::vector<library::BookRecord> books_;
    std::vector<library::OpdsCatalogRecord> opds_catalogs_;
    std::unique_ptr<doc::Document> doc_;
    int64_t current_book_id_ = 0;
    std::size_t chapter_idx_ = 0;
    std::size_t page_idx_ = 0;
    layout::LayoutConfig layout_cfg_{};
    layout::ChapterLayout chapter_layout_{};

    std::string toast_text_;
    uint64_t toast_until_ms_ = 0;
    uint64_t last_now_ms_ = 0;
    uint64_t ignore_power_until_ms_ = 0;
    int saved_brightness_ = 40;
    bool sleeping_ = false;
    bool running_ = true;
};

}  // namespace tome::ui
