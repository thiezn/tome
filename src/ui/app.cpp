#include "ui/app.hpp"

#include "render/canvas.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <sstream>

namespace tome::ui {
namespace {

uint64_t monotonic_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

}  // namespace

App::App(hal::DisplayHAL& display, hal::InputHAL& input, hal::FrontlightHAL& frontlight,
         hal::PowerWifiHAL& power_wifi, hal::BluetoothHAL& bluetooth, AppConfig config)
    : display_(display),
      input_(input),
      frontlight_(frontlight),
      power_wifi_(power_wifi),
      bluetooth_(bluetooth),
      config_(std::move(config)),
      opds_(power_wifi_) {
    layout_cfg_.viewport_w = display_.width();
    layout_cfg_.viewport_h = display_.height();
    layout_cfg_.dpi = display_.dpi();

    hal::GestureConfig gc;
    gc.width = display_.width();
    gc.height = display_.height();
    gestures_ = hal::GestureRecognizer(gc);
}

bool App::init() {
    if (!fonts_.init()) return false;
    paginator_ = std::make_unique<layout::Paginator>(fonts_);

    std::error_code ec;
    std::filesystem::create_directories(config_.data_dir, ec);
    std::string db_path = (std::filesystem::path(config_.data_dir) / "tome.db").string();
    if (!db_.open(db_path)) return false;

    display_.set_full_refresh_interval(config_.full_refresh_interval);
    power_wifi_.set_idle_timeout_sec(config_.wifi_idle_timeout_sec);
    power_wifi_.force_wifi_off();  // Wi-Fi strictly off by default.

    load_settings();
    db_.scan_library_dir(config_.library_dir);
    refresh_library_lists();
    opds_catalogs_ = db_.list_opds_catalogs();

    if (!config_.initial_book.empty()) {
        if (open_book(config_.initial_book)) {
            view_ = AppView::Reader;
        }
    }
    gestures_.set_ui_mode(view_ != AppView::Reader);
    return true;
}

void App::load_settings() {
    int bright = std::stoi(db_.get_setting("frontlight_brightness", "40"));
    int warmth = std::stoi(db_.get_setting("frontlight_warmth", "30"));
    frontlight_.set_brightness(bright);
    frontlight_.set_warmth(warmth);

    gestures_.set_corner_action(
        hal::CornerSlot::TopLeft,
        hal::corner_action_from_string(db_.get_setting("corner_tl", "toggle_dark_mode")));
    gestures_.set_corner_action(
        hal::CornerSlot::TopRight,
        hal::corner_action_from_string(db_.get_setting("corner_tr", "toggle_touch_lock")));
    gestures_.set_corner_action(
        hal::CornerSlot::BottomLeft,
        hal::corner_action_from_string(db_.get_setting("corner_bl", "brightness_down")));
    gestures_.set_corner_action(
        hal::CornerSlot::BottomRight,
        hal::corner_action_from_string(db_.get_setting("corner_br", "brightness_up")));
}

void App::save_settings() {
    db_.set_setting("frontlight_brightness", std::to_string(frontlight_.brightness()));
    db_.set_setting("frontlight_warmth", std::to_string(frontlight_.warmth()));
    db_.set_setting("corner_tl",
                    hal::corner_action_name(gestures_.corner_action(hal::CornerSlot::TopLeft)));
    db_.set_setting("corner_tr",
                    hal::corner_action_name(gestures_.corner_action(hal::CornerSlot::TopRight)));
    db_.set_setting("corner_bl",
                    hal::corner_action_name(gestures_.corner_action(hal::CornerSlot::BottomLeft)));
    db_.set_setting("corner_br",
                    hal::corner_action_name(gestures_.corner_action(hal::CornerSlot::BottomRight)));
}

bool App::open_book(const std::string& path) {
    std::string err;
    auto loaded = doc::open_document(path, &err);
    if (!loaded) {
        std::fprintf(stderr, "[Tome] open_book FAILED path='%s' err='%s'\n",
                     path.c_str(), err.c_str());
        show_toast("Open failed");
        return false;
    }
    std::fprintf(stderr, "[Tome] open_book OK path='%s' chapters=%zu\n",
                 path.c_str(), loaded->chapter_count());

    doc_ = std::move(loaded);
    page_cache_.clear();

    std::error_code ec;
    int64_t fsize = std::filesystem::exists(path, ec)
                        ? static_cast<int64_t>(std::filesystem::file_size(path, ec))
                        : 0;

    library::BookRecord rec;
    rec.path = path;
    rec.content_hash = path + ":" + std::to_string(fsize);
    rec.title = doc_->metadata().title;
    rec.author = doc_->metadata().author;
    rec.format = doc_->metadata().format;
    rec.file_size = fsize;
    current_book_id_ = db_.upsert_book(rec);

    chapter_idx_ = 0;
    page_idx_ = 0;

    library::ReadingState st;
    if (db_.load_reading_state(current_book_id_, st)) {
        chapter_idx_ = std::min(st.chapter_idx,
                                doc_->chapter_count() > 0 ? doc_->chapter_count() - 1 : 0);
        page_idx_ = st.page_idx;
        layout_cfg_.body_font = static_cast<render::FontFamily>(std::clamp(st.font_family, 0, 2));
        layout_cfg_.font_size_pt = std::clamp(st.font_size_pt, 8.0f, 36.0f);
        layout_cfg_.line_height = std::clamp(st.line_height, 1.1f, 2.2f);
        layout_cfg_.margin_x = std::clamp(st.margin_x, 24, 240);
        layout_cfg_.justify = st.justify;
        display_.set_dark_mode(st.dark_mode);
    }

    repaginate_current_chapter();
    if (page_idx_ >= chapter_page_count()) {
        page_idx_ = chapter_page_count() > 0 ? chapter_page_count() - 1 : 0;
    }
    view_ = AppView::Reader;
    gestures_.set_ui_mode(false);
    return true;
}

void App::save_current_book_state() {
    if (current_book_id_ <= 0) return;
    library::ReadingState st;
    st.book_id = current_book_id_;
    st.chapter_idx = chapter_idx_;
    st.page_idx = page_idx_;
    st.font_family = static_cast<int>(layout_cfg_.body_font);
    st.font_size_pt = layout_cfg_.font_size_pt;
    st.line_height = layout_cfg_.line_height;
    st.margin_x = layout_cfg_.margin_x;
    st.justify = layout_cfg_.justify;
    st.dark_mode = display_.dark_mode();
    db_.save_reading_state(st);
}

void App::refresh_library_lists() {
    categories_ = db_.list_categories();
    if (current_category_.empty() || current_category_ == "__ALL__") {
        books_ = db_.list_books();
    } else {
        books_ = db_.list_books_in_category(current_category_);
    }
}

std::size_t App::chapter_page_count() const {
    if (!doc_) return 0;
    if (doc_->is_fixed_layout()) return doc_->fixed_page_count();
    return chapter_layout_.pages.size();
}

void App::repaginate_current_chapter() {
    if (!doc_ || !paginator_) return;
    page_cache_.clear();
    if (doc_->is_fixed_layout()) return;
    if (chapter_idx_ >= doc_->chapter_count()) return;

    chapter_layout_ = paginator_->layout_chapter(doc_->chapter(chapter_idx_), layout_cfg_);
    if (current_book_id_ > 0) {
        auto blob = chapter_layout_.serialize_index();
        db_.save_pagination_cache(current_book_id_, chapter_idx_, layout_cfg_.hash_string(),
                                  chapter_layout_.pages.size(), blob);
    }
}

void App::set_font_size(float pt) {
    float clamped = std::clamp(pt, 8.0f, 36.0f);
    if (std::abs(layout_cfg_.font_size_pt - clamped) < 0.01f) return;
    layout_cfg_.font_size_pt = clamped;
    repaginate_current_chapter();
    page_idx_ = std::min(page_idx_, chapter_page_count() > 0 ? chapter_page_count() - 1 : 0);
    save_current_book_state();
    show_toast("Font " + std::to_string(static_cast<int>(clamped)) + "pt");
}

void App::set_font_family(render::FontFamily fam) {
    layout_cfg_.body_font = fam;
    repaginate_current_chapter();
    page_idx_ = std::min(page_idx_, chapter_page_count() > 0 ? chapter_page_count() - 1 : 0);
    save_current_book_state();
    show_toast(std::string("Font: ") + render::FontManager::family_name(fam));
}

void App::next_page() {
    if (!doc_) return;
    std::size_t total = chapter_page_count();
    if (page_idx_ + 1 < total) {
        ++page_idx_;
    } else if (!doc_->is_fixed_layout() && chapter_idx_ + 1 < doc_->chapter_count()) {
        ++chapter_idx_;
        page_idx_ = 0;
        repaginate_current_chapter();
    }
    save_current_book_state();
}

void App::prev_page() {
    if (!doc_) return;
    if (page_idx_ > 0) {
        --page_idx_;
    } else if (!doc_->is_fixed_layout() && chapter_idx_ > 0) {
        --chapter_idx_;
        repaginate_current_chapter();
        page_idx_ = chapter_page_count() > 0 ? chapter_page_count() - 1 : 0;
    }
    save_current_book_state();
}

void App::toggle_dark_mode() {
    display_.set_dark_mode(!display_.dark_mode());
    save_current_book_state();
    show_toast(display_.dark_mode() ? "Dark Mode" : "Light Mode");
}

void App::toggle_touch_lock() {
    gestures_.set_touch_locked(!gestures_.touch_locked());
    show_toast(gestures_.touch_locked() ? "Touch Locked" : "Touch Unlocked");
}

void App::render_sleep_screen(const std::string& headline, const std::string& subtitle) {
    const int w = display_.width();
    const int h = display_.height();
    render::Canvas c(display_.framebuffer(), w, h);
    c.fill(0x00FFFFFFu);

    float hw = fonts_.measure_text(headline, render::FontFamily::Serif,
                                   render::FontStyle::Bold, 64);
    c.draw_text(static_cast<float>(w) * 0.5f - hw * 0.5f, static_cast<float>(h) * 0.45f,
                headline, fonts_, render::FontFamily::Serif, render::FontStyle::Bold, 64,
                0x00141414u);

    float sw = fonts_.measure_text(subtitle, render::FontFamily::Sans,
                                   render::FontStyle::Regular, 34);
    c.draw_text(static_cast<float>(w) * 0.5f - sw * 0.5f, static_cast<float>(h) * 0.52f,
                subtitle, fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                0x00555555u);

    if (doc_ && !doc_->metadata().title.empty()) {
        std::string t = doc_->metadata().title;
        if (t.size() > 48) t = t.substr(0, 45) + "...";
        float tw = fonts_.measure_text(t, render::FontFamily::Serif,
                                       render::FontStyle::Italic, 32);
        c.draw_text(static_cast<float>(w) * 0.5f - tw * 0.5f, static_cast<float>(h) * 0.60f,
                    t, fonts_, render::FontFamily::Serif, render::FontStyle::Italic, 32,
                    0x00444444u);
    }

    display_.flush_full(hal::RefreshMode::FullCleanup);
}

void App::toggle_standby() {
    if (!sleeping_) {
        std::fprintf(stderr, "[Tome] entering standby\n");
        save_current_book_state();
        save_settings();
        power_wifi_.force_wifi_off();
        saved_brightness_ = frontlight_.brightness();
        frontlight_.set_brightness(0);
        sleeping_ = true;
        render_sleep_screen("Sleeping", "Press power button to wake");

        // Attempt hardware suspend-to-RAM when on battery (MT8113 skips while charging).
        if (power_wifi_.suspend_to_ram()) {
            // Resumed from hardware suspend: wake immediately.
            sleeping_ = false;
            frontlight_.set_brightness(saved_brightness_);
            ignore_power_until_ms_ = last_now_ms_ + 600;
            render();
        }
    } else {
        sleeping_ = false;
        frontlight_.set_brightness(saved_brightness_);
        render();
    }
}

void App::trigger_power_off() {
    std::fprintf(stderr, "[Tome] triggering power off (exit 43)\n");
    save_current_book_state();
    save_settings();
    power_wifi_.force_wifi_off();
    frontlight_.set_brightness(0);
    render_sleep_screen("Powered Off", "Hold power button to turn on");
    power_wifi_.request_power_off();
    running_ = false;
}

void App::step_brightness(int delta) {
    int val = frontlight_.step_brightness(delta);
    db_.set_setting("frontlight_brightness", std::to_string(val));
    show_toast("Light " + std::to_string(val) + "%");
}

void App::step_warmth(int delta) {
    int val = frontlight_.step_warmth(delta);
    db_.set_setting("frontlight_warmth", std::to_string(val));
    show_toast("Warmth " + std::to_string(val) + "%");
}

void App::show_toast(const std::string& text) {
    toast_text_ = text;
    toast_until_ms_ = last_now_ms_ + 2000;
}

void App::handle_event(const hal::InputEvent& ev) {
    last_now_ms_ = ev.timestamp_ms > 0 ? ev.timestamp_ms : last_now_ms_;

    // Debounce immediate power-button echo right after waking from hardware suspend.
    if (ev.key == hal::KeyCode::Power && ev.timestamp_ms > 0 &&
        ev.timestamp_ms < ignore_power_until_ms_) {
        return;
    }

    hal::UiAction act = gestures_.process(ev);
    if (act.suppressed_by_lock) return;

    if (sleeping_ && act.type != hal::UiActionType::ToggleStandby &&
        act.type != hal::UiActionType::PowerOff && act.type != hal::UiActionType::Quit) {
        return;
    }

    switch (act.type) {
        case hal::UiActionType::Quit:
            running_ = false;
            return;
        case hal::UiActionType::ToggleStandby:
            toggle_standby();
            return;
        case hal::UiActionType::PowerOff:
            trigger_power_off();
            return;
        case hal::UiActionType::ToggleDarkMode:
            toggle_dark_mode();
            render();
            return;
        case hal::UiActionType::ToggleTouchLock:
            toggle_touch_lock();
            render();
            return;
        case hal::UiActionType::BrightnessUp:
            step_brightness(+10);
            render();
            return;
        case hal::UiActionType::BrightnessDown:
            step_brightness(-10);
            render();
            return;
        case hal::UiActionType::FullRefresh:
            display_.flush_full(hal::RefreshMode::FullCleanup);
            return;
        case hal::UiActionType::OpenMenu:
            if (view_ == AppView::Reader) view_ = AppView::Settings;
            else if (doc_) view_ = AppView::Reader;
            else view_ = AppView::Library;
            gestures_.set_ui_mode(view_ != AppView::Reader);
            render();
            return;
        case hal::UiActionType::NextPage:
            if (view_ == AppView::Reader) {
                next_page();
                render();
            } else if (view_ == AppView::Library) {
                constexpr std::size_t kPerPage = 10;
                std::size_t count = current_category_.empty() ? (categories_.size() + 1) : books_.size();
                std::size_t total_pages = count == 0 ? 1 : (count + kPerPage - 1) / kPerPage;
                if (library_page_ + 1 < total_pages) {
                    ++library_page_;
                    render();
                }
            }
            return;
        case hal::UiActionType::PrevPage:
            if (view_ == AppView::Reader) {
                prev_page();
                render();
            } else if (view_ == AppView::Library && library_page_ > 0) {
                --library_page_;
                render();
            }
            return;
        case hal::UiActionType::TapPoint: {
            const int w = display_.width();
            const int h = display_.height();
            if (view_ == AppView::Library) {
                // Top-right [Settings] button
                if (act.y < 145 && act.x >= w - 290) {
                    std::fprintf(stderr, "[Tome] Library tap -> Settings (%d,%d)\n", act.x, act.y);
                    set_view(AppView::Settings);
                    render();
                    return;
                }
                // Top-right [Folders] button when inside a category
                if (!current_category_.empty() && act.y < 145 &&
                    act.x >= w - 500 && act.x < w - 290) {
                    std::fprintf(stderr, "[Tome] Library tap -> Folders (%d,%d)\n", act.x, act.y);
                    current_category_.clear();
                    library_page_ = 0;
                    refresh_library_lists();
                    render();
                    return;
                }
                constexpr std::size_t kPerPage = 10;
                if (current_category_.empty()) {
                    // Folder category list + trailing "All Books" row
                    std::size_t total_rows = categories_.size() + 1;
                    std::size_t total_pages =
                        total_rows == 0 ? 1 : (total_rows + kPerPage - 1) / kPerPage;
                    if (act.y >= h - 140) {
                        if (act.x < w / 2 && library_page_ > 0) {
                            --library_page_;
                            render();
                        } else if (act.x >= w / 2 && library_page_ + 1 < total_pages) {
                            ++library_page_;
                            render();
                        }
                        return;
                    }
                    if (act.y >= 170) {
                        int row = (act.y - 170) / 128;
                        std::size_t idx = library_page_ * kPerPage +
                                          static_cast<std::size_t>(std::max(0, row));
                        if (row >= 0 && row < static_cast<int>(kPerPage) && idx < total_rows) {
                            if (idx < categories_.size()) {
                                current_category_ = categories_[idx].name;
                            } else {
                                current_category_ = "__ALL__";
                            }
                            std::fprintf(stderr, "[Tome] Library open folder '%s' (%d,%d)\n",
                                         current_category_.c_str(), act.x, act.y);
                            library_page_ = 0;
                            refresh_library_lists();
                            render();
                        }
                    }
                    return;
                }
                // Bottom [Prev] / [Next] pagination buttons inside a category
                if (act.y >= h - 140) {
                    std::size_t total_pages =
                        books_.empty() ? 1 : (books_.size() + kPerPage - 1) / kPerPage;
                    if (act.x < w / 2 && library_page_ > 0) {
                        --library_page_;
                        render();
                    } else if (act.x >= w / 2 && library_page_ + 1 < total_pages) {
                        ++library_page_;
                        render();
                    }
                    return;
                }
                // Book rows (10 per page)
                if (!books_.empty() && act.y >= 170) {
                    int row = (act.y - 170) / 128;
                    std::size_t idx = library_page_ * kPerPage +
                                      static_cast<std::size_t>(std::max(0, row));
                    if (row >= 0 && row < static_cast<int>(kPerPage) && idx < books_.size()) {
                        open_book(books_[idx].path);
                        render();
                    }
                }
                return;
            }
            if (view_ == AppView::Settings) {
                // Top-right [Back] button
                if (act.y < 145 && act.x >= w - 280) {
                    set_view(doc_ ? AppView::Reader : AppView::Library);
                    render();
                    return;
                }
                if (act.y >= 175) {
                    int row = (act.y - 175) / 110;
                    std::fprintf(stderr, "[Tome] Settings tap row=%d (%d,%d)\n", row, act.x, act.y);
                    switch (row) {
                        case 0:
                            set_view(AppView::Library);
                            break;
                        case 1:
                            set_view(AppView::Opds);
                            break;
                        case 2:
                            toggle_dark_mode();
                            break;
                        case 3:
                            toggle_touch_lock();
                            break;
                        case 4:
                            step_brightness(act.x < w / 2 ? -10 : +10);
                            break;
                        case 5:
                            step_warmth(act.x < w / 2 ? -10 : +10);
                            break;
                        case 6:
                            set_font_size(layout_cfg_.font_size_pt + (act.x < w / 2 ? -2.0f : +2.0f));
                            break;
                        case 7: {
                            int next_fam = (static_cast<int>(layout_cfg_.body_font) + 1) % 3;
                            set_font_family(static_cast<render::FontFamily>(next_fam));
                            break;
                        }
                        case 8:
                            display_.flush_full(hal::RefreshMode::FullCleanup);
                            show_toast("Refreshed");
                            break;
                        case 9:
                            power_wifi_.request_exit_to_nickel();
                            running_ = false;
                            return;
                        case 10:
                            power_wifi_.request_reboot();
                            running_ = false;
                            return;
                        default:
                            break;
                    }
                    render();
                }
                return;
            }
            if (view_ == AppView::Opds) {
                if (act.y < 145 && act.x >= w - 280) {
                    set_view(AppView::Settings);
                    render();
                }
                return;
            }
            return;
        }
        case hal::UiActionType::None:
            break;
    }
}

void App::render_page_into_buffer(std::size_t ch_idx, std::size_t pg_idx,
                                  std::vector<uint32_t>& buf) {
    const int w = display_.width();
    const int h = display_.height();
    buf.assign(static_cast<std::size_t>(w) * h, 0x00FFFFFFu);
    render::Canvas c(buf.data(), w, h);

    if (!doc_) return;
    if (doc_->is_fixed_layout()) {
        std::vector<uint8_t> rgba;
        if (doc_->render_fixed_page(pg_idx, w, h, false, rgba)) {
            c.blit_rgba({0, 0, w, h}, rgba.data(), w, h);
        }
        return;
    }
    if (ch_idx != chapter_idx_ || pg_idx >= chapter_layout_.pages.size()) return;
    paginator_->render_page(chapter_layout_.pages[pg_idx], c, fonts_, layout_cfg_,
                            doc_->metadata().title, pg_idx, chapter_layout_.pages.size());
}

void App::prerender_neighbors() {
    if (!doc_ || doc_->is_fixed_layout()) return;
    const std::string lhash = layout_cfg_.hash_string();
    const std::size_t total = chapter_layout_.pages.size();

    if (page_idx_ + 1 < total) {
        layout::PageRenderCache::Key next_key{chapter_idx_, page_idx_ + 1, lhash};
        if (!page_cache_.get(next_key)) {
            std::vector<uint32_t> buf;
            render_page_into_buffer(chapter_idx_, page_idx_ + 1, buf);
            page_cache_.put(next_key, std::move(buf));
        }
    }
    if (page_idx_ > 0) {
        layout::PageRenderCache::Key prev_key{chapter_idx_, page_idx_ - 1, lhash};
        if (!page_cache_.get(prev_key)) {
            std::vector<uint32_t> buf;
            render_page_into_buffer(chapter_idx_, page_idx_ - 1, buf);
            page_cache_.put(prev_key, std::move(buf));
        }
    }
}

void App::draw_toast(render::Canvas& canvas) {
    if (toast_text_.empty() || (toast_until_ms_ > 0 && last_now_ms_ > toast_until_ms_)) {
        toast_text_.clear();
        return;
    }
    const int px = 34;
    float tw = fonts_.measure_text(toast_text_, render::FontFamily::Sans,
                                   render::FontStyle::Regular, px);
    int bw = static_cast<int>(tw) + 48;
    int bh = 68;
    int bx = (display_.width() - bw) / 2;
    int by = display_.height() - bh - 120;
    canvas.fill_rect({bx, by, bw, bh}, 0x00181818u);
    canvas.draw_rect({bx, by, bw, bh}, 0x00FFFFFFu, 2);
    canvas.draw_text(static_cast<float>(bx + 24), static_cast<float>(by + 45), toast_text_,
                     fonts_, render::FontFamily::Sans, render::FontStyle::Regular, px, 0x00FFFFFFu);
}

void App::render_reader() {
    const std::string lhash = layout_cfg_.hash_string();
    layout::PageRenderCache::Key key{chapter_idx_, page_idx_, lhash};
    const auto* cached = page_cache_.get(key);
    uint32_t* fb = display_.framebuffer();
    const std::size_t n = static_cast<std::size_t>(display_.width()) * display_.height();

    if (cached && cached->size() == n) {
        std::copy(cached->begin(), cached->end(), fb);
    } else {
        std::vector<uint32_t> buf;
        render_page_into_buffer(chapter_idx_, page_idx_, buf);
        std::copy(buf.begin(), buf.end(), fb);
        page_cache_.put(key, std::move(buf));
    }

    render::Canvas c(fb, display_.width(), display_.height());
    draw_toast(c);
    hal::RefreshMode mode = (last_rendered_view_ != AppView::Reader)
                                ? hal::RefreshMode::FullCleanup
                                : hal::RefreshMode::StandardText;
    display_.flush_full(mode);
    last_rendered_view_ = AppView::Reader;
    prerender_neighbors();
}

void App::render_library() {
    const int w = display_.width();
    const int h = display_.height();
    render::Canvas c(display_.framebuffer(), w, h);
    c.fill(0x00FFFFFFu);

    std::string heading = "Tome Library";
    if (!current_category_.empty()) {
        heading = (current_category_ == "__ALL__") ? "All Books" : current_category_;
        if (heading.size() > 22) heading = heading.substr(0, 19) + "...";
    }
    c.draw_text(80, 108, heading, fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, 54, 0x00141414u);

    // Top-right [Settings] button
    hal::Rect settings_btn{w - 270, 48, 190, 74};
    c.draw_rect(settings_btn, 0x00222222u, 2);
    c.draw_text(static_cast<float>(settings_btn.x + 28), static_cast<float>(settings_btn.y + 49),
                "Settings", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                0x00141414u);

    // Optional [Folders] button when viewing inside a category
    if (!current_category_.empty()) {
        hal::Rect folders_btn{w - 480, 48, 190, 74};
        c.draw_rect(folders_btn, 0x00222222u, 2);
        c.draw_text(static_cast<float>(folders_btn.x + 34), static_cast<float>(folders_btn.y + 49),
                    "Folders", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                    0x00141414u);
    }

    c.draw_hline(80, 145, w - 160, 0x00333333u, 3);

    constexpr std::size_t kPerPage = 10;
    std::size_t total_items = current_category_.empty() ? (categories_.size() + 1) : books_.size();
    std::size_t total_pages = total_items == 0 ? 1 : (total_items + kPerPage - 1) / kPerPage;
    if (library_page_ >= total_pages) library_page_ = total_pages - 1;

    std::size_t start = library_page_ * kPerPage;
    std::size_t end = std::min(total_items, start + kPerPage);
    int y = 175;

    if (current_category_.empty()) {
        // Folder category list + "All Books" row
        for (std::size_t i = start; i < end; ++i) {
            bool is_all = (i == categories_.size());
            std::string label = is_all ? "All Books" : categories_[i].name;
            std::size_t count = is_all ? books_.size() : categories_[i].book_count;
            if (label.size() > 36) label = label.substr(0, 33) + "...";

            c.draw_text(80, static_cast<float>(y + 52), label, fonts_, render::FontFamily::Serif,
                        is_all ? render::FontStyle::Italic : render::FontStyle::Bold, 38,
                        0x00141414u);
            std::string badge = "[" + std::to_string(count) +
                                (count == 1 ? " book]" : " books]");
            float bw = fonts_.measure_text(badge, render::FontFamily::Mono,
                                           render::FontStyle::Regular, 26);
            c.draw_text(static_cast<float>(w - 80) - bw, static_cast<float>(y + 50), badge,
                        fonts_, render::FontFamily::Mono, render::FontStyle::Regular, 26,
                        0x00666666u);
            c.draw_hline(80, y + 112, w - 160, 0x00CCCCCCu, 1);
            y += 128;
        }
    } else if (books_.empty()) {
        c.draw_text(80, 240, "No books in this folder.",
                    fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 32, 0x00555555u);
    } else {
        for (std::size_t i = start; i < end; ++i) {
            const auto& b = books_[i];
            std::string title = b.title;
            if (title.size() > 42) title = title.substr(0, 39) + "...";
            c.draw_text(80, static_cast<float>(y + 52), title, fonts_, render::FontFamily::Serif,
                        render::FontStyle::Regular, 35, 0x00141414u);
            std::string badge = "[" + b.format + "]";
            float bw = fonts_.measure_text(badge, render::FontFamily::Mono,
                                           render::FontStyle::Regular, 26);
            c.draw_text(static_cast<float>(w - 80) - bw, static_cast<float>(y + 50), badge,
                        fonts_, render::FontFamily::Mono, render::FontStyle::Regular, 26,
                        0x00666666u);
            c.draw_hline(80, y + 112, w - 160, 0x00CCCCCCu, 1);
            y += 128;
        }
    }

    // Bottom pagination bar
    c.draw_hline(80, h - 135, w - 160, 0x00333333u, 2);
    hal::Rect prev_btn{80, h - 110, 200, 74};
    hal::Rect next_btn{w - 280, h - 110, 200, 74};
    c.draw_rect(prev_btn, library_page_ > 0 ? 0x00222222u : 0x00BBBBBBu, 2);
    c.draw_text(static_cast<float>(prev_btn.x + 62), static_cast<float>(prev_btn.y + 49),
                "Prev", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 32,
                library_page_ > 0 ? 0x00141414u : 0x00999999u);
    c.draw_rect(next_btn, (library_page_ + 1 < total_pages) ? 0x00222222u : 0x00BBBBBBu, 2);
    c.draw_text(static_cast<float>(next_btn.x + 62), static_cast<float>(next_btn.y + 49),
                "Next", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 32,
                (library_page_ + 1 < total_pages) ? 0x00141414u : 0x00999999u);

    std::string page_lbl = std::to_string(library_page_ + 1) + " / " +
                           std::to_string(total_pages) + "  (" +
                           std::to_string(current_category_.empty() ? categories_.size() : books_.size()) +
                           (current_category_.empty() ? " folders)" : " books)");
    float pw = fonts_.measure_text(page_lbl, render::FontFamily::Sans,
                                   render::FontStyle::Regular, 28);
    c.draw_text(static_cast<float>(w) * 0.5f - pw * 0.5f, static_cast<float>(h - 62),
                page_lbl, fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 28,
                0x00555555u);

    draw_toast(c);
    bool full = (last_rendered_view_ != AppView::Library ||
                 last_rendered_category_ != current_category_);
    display_.flush_full(full ? hal::RefreshMode::FullCleanup : hal::RefreshMode::StandardText);
    last_rendered_view_ = AppView::Library;
    last_rendered_category_ = current_category_;
}

void App::render_settings() {
    const int w = display_.width();
    const int h = display_.height();
    render::Canvas c(display_.framebuffer(), w, h);
    c.fill(0x00FFFFFFu);
    c.draw_text(80, 108, "Tome Settings", fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, 54, 0x00141414u);

    hal::Rect back_btn{w - 260, 48, 180, 74};
    c.draw_rect(back_btn, 0x00222222u, 2);
    c.draw_text(static_cast<float>(back_btn.x + 50), static_cast<float>(back_btn.y + 49),
                "Back", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                0x00141414u);
    c.draw_hline(80, 145, w - 160, 0x00333333u, 3);

    const std::vector<std::string> rows = {
        "Open Library (" + std::to_string(books_.size()) + " books)",
        "OPDS Catalogs (" + std::to_string(opds_catalogs_.size()) + " feeds)",
        "Theme: " + std::string(display_.dark_mode() ? "Dark" : "Light") + "  [Tap to Toggle]",
        "Touch Lock: " + std::string(gestures_.touch_locked() ? "ON" : "OFF") + "  [Tap to Toggle]",
        "Brightness:   [ - ]   " + std::to_string(frontlight_.brightness()) + "%   [ + ]",
        "Warmth:   [ - ]   " + std::to_string(frontlight_.warmth()) + "%   [ + ]",
        "Font Size:   [ - ]   " + std::to_string(static_cast<int>(layout_cfg_.font_size_pt)) + "pt   [ + ]",
        "Font Family: " + std::string(render::FontManager::family_name(layout_cfg_.body_font)) + "  [Tap to Cycle]",
        "Full E Ink Refresh",
        "Exit to Nickel",
        "Reboot to Nickel",
    };

    int y = 175;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        hal::Rect box{80, y + 8, w - 160, 92};
        uint32_t border = (i >= 9) ? 0x00141414u : 0x00AAAAAAu;
        c.draw_rect(box, border, (i >= 9) ? 3 : 2);
        c.draw_text(112, static_cast<float>(y + 66), rows[i], fonts_, render::FontFamily::Sans,
                    render::FontStyle::Regular, 34, 0x00141414u);
        y += 110;
    }

    std::string status = "Wi-Fi: " +
                         std::string(power_wifi_.wifi_state() == hal::WifiState::Off ? "OFF" : "ON") +
                         "  |  BT: " + std::string(bluetooth_.is_powered() ? "ON" : "OFF") +
                         "  |  Bat: " + std::to_string(power_wifi_.battery_percent()) + "%" +
                         (power_wifi_.is_charging() ? "+" : "") +
                         "  |  Corners: TL=Dark TR=Lock BL=- BR=+";
    c.draw_text(80, static_cast<float>(h - 62), status, fonts_, render::FontFamily::Sans,
                render::FontStyle::Regular, 24, 0x00555555u);

    draw_toast(c);
    hal::RefreshMode mode = (last_rendered_view_ != AppView::Settings)
                                ? hal::RefreshMode::FullCleanup
                                : hal::RefreshMode::StandardText;
    display_.flush_full(mode);
    last_rendered_view_ = AppView::Settings;
}

void App::render_opds() {
    const int w = display_.width();
    render::Canvas c(display_.framebuffer(), w, display_.height());
    c.fill(0x00FFFFFFu);
    c.draw_text(80, 108, "OPDS Catalogs", fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, 54, 0x00141414u);
    hal::Rect back_btn{w - 260, 48, 180, 74};
    c.draw_rect(back_btn, 0x00222222u, 2);
    c.draw_text(static_cast<float>(back_btn.x + 50), static_cast<float>(back_btn.y + 49),
                "Back", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                0x00141414u);
    c.draw_hline(80, 145, w - 160, 0x00333333u, 3);
    int y = 220;
    for (const auto& cat : opds_catalogs_) {
        c.draw_text(80, static_cast<float>(y), cat.name + " — " + cat.url, fonts_,
                    render::FontFamily::Sans, render::FontStyle::Regular, 28, 0x00222222u);
        y += 80;
    }
    hal::RefreshMode mode = (last_rendered_view_ != AppView::Opds)
                                ? hal::RefreshMode::FullCleanup
                                : hal::RefreshMode::StandardText;
    display_.flush_full(mode);
    last_rendered_view_ = AppView::Opds;
}

void App::render_usbms() {
    render::Canvas c(display_.framebuffer(), display_.width(), display_.height());
    c.fill(0x00FFFFFFu);
    c.draw_text(80, 420, "USB Mass Storage Active", fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, 56, 0x00141414u);
    c.draw_text(80, 520, "Connect to your computer to add EPUB/PDF/MD/TXT books.", fonts_,
                render::FontFamily::Sans, render::FontStyle::Regular, 32, 0x00444444u);
    display_.flush_full(hal::RefreshMode::FullCleanup);
}

void App::render() {
    switch (view_) {
        case AppView::Reader:   render_reader(); break;
        case AppView::Library:  render_library(); break;
        case AppView::Settings: render_settings(); break;
        case AppView::Opds:     render_opds(); break;
        case AppView::Usbms:    render_usbms(); break;
    }
}

void App::tick(uint64_t now_ms) {
    last_now_ms_ = now_ms;
    hal::UiAction t = gestures_.check_timers(now_ms);
    if (t.type == hal::UiActionType::PowerOff) {
        trigger_power_off();
        return;
    }
    power_wifi_.tick(now_ms);
}

int App::run() {
    render();
    hal::InputEvent ev;
    while (running_ && !power_wifi_.should_exit_to_nickel() &&
           !power_wifi_.should_reboot() && !power_wifi_.should_power_off()) {
        if (input_.poll_event(ev, 200)) {
            handle_event(ev);
        }
        tick(monotonic_ms());
    }
    save_current_book_state();
    save_settings();
    power_wifi_.force_wifi_off();
    if (power_wifi_.should_power_off()) return 43;
    if (power_wifi_.should_reboot()) return 42;
    return 0;
}

}  // namespace tome::ui
