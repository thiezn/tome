#pragma once

#include "doc/document.hpp"
#include "hal/bluetooth.hpp"
#include "hal/display.hpp"
#include "hal/frontlight.hpp"
#include "hal/gesture.hpp"
#include "hal/input.hpp"
#include "hal/mock/mock_hal.hpp"
#include "hal/power_wifi.hpp"
#include "hal/ssh_service.hpp"
#include "layout/paginator.hpp"
#include "library/database.hpp"
#include "net/books_api_client.hpp"
#include "net/opds_client.hpp"
#include "render/font_manager.hpp"
#include "ui/components.hpp"
#include "ui/online_books_view.hpp"
#include "ui/settings_view.hpp"

#include <csignal>
#include <memory>
#include <string>
#include <vector>

namespace tome::ui {

enum class AppView {
    Reader,
    Library,
    Settings,
    OnlineBooks,
    Opds,
    Toc,
    Usbms
};

struct AppConfig {
    std::string library_dir = ".";
    std::string data_dir = "./tome_data";
    std::string fonts_dir;
    std::string initial_book;
    int full_refresh_interval = 8;
    int wifi_idle_timeout_sec = 60;
    int post_busy_cooldown_ms = 0;
};

class App {
public:
    App(hal::DisplayHAL& display,
        hal::InputHAL& input,
        hal::FrontlightHAL& frontlight,
        hal::PowerWifiHAL& power_wifi,
        hal::BluetoothHAL& bluetooth,
        AppConfig config = {},
        hal::SshServiceHAL* ssh_service = nullptr);

    bool init();
    bool open_book(const std::string& path);

    void handle_event(const hal::InputEvent& ev);
    void render();
    void tick(uint64_t now_ms);
    int compute_next_poll_timeout_ms(uint64_t now_ms) const;
    void set_external_stop_flag(const volatile std::sig_atomic_t* flag) { stop_flag_ = flag; }
    int run();

    // Inspection helpers for offline tests and screenshot generation
    AppView current_view() const { return view_; }
    void set_view(AppView v);
    std::size_t current_chapter() const { return chapter_idx_; }
    std::size_t current_page() const { return page_idx_; }
    std::size_t chapter_page_count() const;
    bool is_touch_locked() const { return gestures_.touch_locked(); }
    bool is_sleeping() const { return sleeping_; }
    bool is_busy() const { return busy_; }
    const std::string& busy_text() const { return busy_text_; }
    void show_busy_indicator(const std::string& message, int progress_pct = -1);
    void update_busy_indicator(const std::string& message, int progress_pct = -1);
    void clear_busy_indicator();
    bool is_status_bar_visible() const { return status_bar_visible_; }
    std::string reader_status_bar_text() const;
    const std::string& current_category() const { return current_category_; }
    const std::vector<library::CategorySummary>& categories() const { return categories_; }
    const layout::LayoutConfig& layout_config() const { return layout_cfg_; }
    const std::string& last_toast() const { return toast_text_; }
    hal::OrientationLock orientation_lock() const { return orientation_lock_; }
    int screen_rotation() const { return screen_rotation_; }
    bool auto_rotation() const { return auto_rotation_; }

    hal::GestureRecognizer& gestures() { return gestures_; }
    render::FontManager& fonts() { return fonts_; }
    library::Database& database() { return db_; }
    SettingsView& settings_view() { return *settings_view_; }
    OnlineBooksView& online_books_view() { return *online_books_view_; }
    net::BooksApiClient& books_api() { return books_api_; }
    const HitRegistry& toc_hits() const { return toc_hits_; }
    hal::SshServiceHAL& ssh_service() { return *ssh_service_; }

    void set_font_size(float pt);
    void set_font_family(render::FontFamily fam);
    void set_font_name(const std::string& name);
    void next_page();
    void prev_page();
    void toggle_dark_mode();
    void toggle_touch_lock();
    void toggle_status_bar();
    void toggle_frontlight();
    void toggle_bookmark();
    void open_toc();
    void toggle_wifi();
    void toggle_bluetooth();
    void set_orientation_lock(hal::OrientationLock lock);
    void set_screen_rotation(int deg, bool auto_rot);
    void toggle_standby();
    void trigger_power_off();
    void step_brightness(int delta);
    void step_warmth(int delta);
    void execute_corner_action(hal::CornerAction action);

private:
    void wire_settings_callbacks();
    void load_settings();
    void save_settings();
    void save_current_book_state();
    void refresh_library_lists();
    void repaginate_current_chapter();
    void rebuild_chapter_page_counts();
    void compute_page_progress(std::size_t& pages_till_next_chapter,
                               std::size_t& total_pages_read,
                               std::size_t& total_pages) const;
    void apply_rotation(int deg);
    void render_sleep_screen(const std::string& headline, const std::string& subtitle);
    void render_reader(bool flush_display = true);
    void draw_reader_status_bar(render::Canvas& canvas);
    void render_library();
    void render_settings();
    void render_online_books();
    void render_opds();
    void render_toc();
    void render_usbms();
    void sync_books_api_from_settings();
    void draw_toast(render::Canvas& canvas);
    void draw_busy_bar(render::Canvas& canvas);
    void show_toast(const std::string& text);
    void prerender_neighbors();
    void render_page_into_buffer(std::size_t ch_idx, std::size_t pg_idx,
                                 std::vector<uint32_t>& buf);

    hal::DisplayHAL& display_;
    hal::InputHAL& input_;
    hal::FrontlightHAL& frontlight_;
    hal::PowerWifiHAL& power_wifi_;
    hal::BluetoothHAL& bluetooth_;
    std::unique_ptr<hal::mock::MockSshService> owned_ssh_;
    hal::SshServiceHAL* ssh_service_ = nullptr;
    AppConfig config_;

    hal::GestureRecognizer gestures_;
    render::FontManager fonts_;
    std::unique_ptr<layout::Paginator> paginator_;
    layout::PageRenderCache page_cache_{3};
    library::Database db_;
    net::BooksApiClient books_api_;
    net::OpdsClient opds_;
    std::unique_ptr<SettingsView> settings_view_;
    std::unique_ptr<OnlineBooksView> online_books_view_;
    HitRegistry toc_hits_{};

    AppView view_ = AppView::Library;
    AppView return_view_ = AppView::Library;
    AppView last_rendered_view_ = AppView::Usbms;  // sentinel so first render forces FullCleanup
    std::string last_rendered_category_ = "__INIT__";
    SettingsRoute last_settings_route_ = SettingsRoute::Display;
    int last_settings_page_ = -1;
    bool last_settings_keyboard_open_ = false;
    bool last_settings_overlay_ = false;
    OnlineTab last_online_tab_ = OnlineTab::Popular;
    OnlineSubView last_online_sub_view_ = OnlineSubView::List;
    int last_online_page_ = -1;
    bool last_online_keyboard_open_ = false;
    int last_toc_page_ = -1;
    std::size_t last_library_page_ = 0;
    std::size_t library_page_ = 0;
    int toc_page_ = 0;
    std::string current_category_;  // empty = folder list, "__ALL__" = all books, else folder name
    std::vector<library::CategorySummary> categories_;
    std::vector<library::BookRecord> books_;
    std::vector<library::OpdsCatalogRecord> opds_catalogs_;
    std::unique_ptr<doc::Document> doc_;
    int64_t current_book_id_ = 0;
    std::size_t chapter_idx_ = 0;
    std::size_t page_idx_ = 0;
    bool current_book_finished_ = false;
    int current_book_koreader_synced_ = 0;
    layout::LayoutConfig layout_cfg_{};
    layout::ChapterLayout chapter_layout_{};
    std::vector<std::size_t> chapter_page_counts_;
    bool status_bar_visible_ = true;

    hal::OrientationLock orientation_lock_ = hal::OrientationLock::Unlocked;
    int screen_rotation_ = 0;
    bool auto_rotation_ = false;
    int saved_frontlight_brightness_ = 40;

    std::string toast_text_;
    uint64_t toast_until_ms_ = 0;
    bool busy_ = false;
    int busy_depth_ = 0;
    std::string busy_text_;
    int busy_progress_pct_ = -1;
    uint64_t ignore_touch_until_ms_ = 0;
    uint64_t last_now_ms_ = 0;
    uint64_t ignore_power_until_ms_ = 0;
    int saved_brightness_ = 40;
    bool sleeping_ = false;
    bool running_ = true;
    const volatile std::sig_atomic_t* stop_flag_ = nullptr;
    bool stylus_active_ = false;
    int stylus_last_x_ = 0;
    int stylus_last_y_ = 0;
};

}  // namespace tome::ui
