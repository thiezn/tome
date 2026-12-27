#include "ui/app.hpp"

#include "render/canvas.hpp"

#include <algorithm>
#include <chrono>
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
    books_ = db_.list_books();
    opds_catalogs_ = db_.list_opds_catalogs();

    if (!config_.initial_book.empty()) {
        if (open_book(config_.initial_book)) {
            view_ = AppView::Reader;
        }
    }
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
        show_toast("Open failed");
        return false;
    }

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
    hal::UiAction act = gestures_.process(ev);
    if (act.suppressed_by_lock) return;

    switch (act.type) {
        case hal::UiActionType::Quit:
            running_ = false;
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
            render();
            return;
        case hal::UiActionType::NextPage:
            if (view_ == AppView::Reader) {
                next_page();
                render();
            }
            return;
        case hal::UiActionType::PrevPage:
            if (view_ == AppView::Reader) {
                prev_page();
                render();
            }
            return;
        case hal::UiActionType::TapPoint:
            if (view_ == AppView::Library && !books_.empty()) {
                int row = (act.y - 180) / 110;
                if (row >= 0 && static_cast<std::size_t>(row) < books_.size()) {
                    open_book(books_[static_cast<std::size_t>(row)].path);
                    render();
                }
            }
            return;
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
    display_.flush_full(hal::RefreshMode::StandardText);
    prerender_neighbors();
}

void App::render_library() {
    render::Canvas c(display_.framebuffer(), display_.width(), display_.height());
    c.fill(0x00FFFFFFu);
    c.draw_text(80, 110, "Tome Library", fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, 56, 0x00141414u);
    c.draw_hline(80, 140, display_.width() - 160, 0x00333333u, 3);

    int y = 210;
    if (books_.empty()) {
        c.draw_text(80, static_cast<float>(y), "No books found. Add EPUB/PDF/MD/TXT via USB or OPDS.",
                    fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 32, 0x00555555u);
    } else {
        for (std::size_t i = 0; i < books_.size() && i < 12; ++i) {
            const auto& b = books_[i];
            std::string label = b.title + " [" + b.format + "]";
            c.draw_text(80, static_cast<float>(y), label, fonts_, render::FontFamily::Serif,
                        render::FontStyle::Regular, 36, 0x00141414u);
            c.draw_hline(80, y + 32, display_.width() - 160, 0x00CCCCCCu, 1);
            y += 110;
        }
    }
    draw_toast(c);
    display_.flush_full(hal::RefreshMode::StandardText);
}

void App::render_settings() {
    render::Canvas c(display_.framebuffer(), display_.width(), display_.height());
    c.fill(0x00FFFFFFu);
    c.draw_text(80, 110, "Tome Settings", fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, 54, 0x00141414u);
    c.draw_hline(80, 140, display_.width() - 160, 0x00333333u, 3);

    const std::vector<std::string> lines = {
        "Theme: " + std::string(display_.dark_mode() ? "Dark" : "Light"),
        "Touch Lock: " + std::string(gestures_.touch_locked() ? "ON" : "OFF"),
        "Frontlight Brightness: " + std::to_string(frontlight_.brightness()) + "%",
        "Frontlight Warmth: " + std::to_string(frontlight_.warmth()) + "%",
        "Font: " + std::string(render::FontManager::family_name(layout_cfg_.body_font)) +
            " " + std::to_string(static_cast<int>(layout_cfg_.font_size_pt)) + "pt",
        "Wi-Fi: " + std::string(power_wifi_.wifi_state() == hal::WifiState::Off ? "OFF (Power Save)" : "ON"),
        "Bluetooth: " + std::string(bluetooth_.is_powered() ? "ON" : "OFF"),
        "Battery: " + std::to_string(power_wifi_.battery_percent()) + "%" +
            (power_wifi_.is_charging() ? " (Charging)" : ""),
        "OPDS Catalogs: " + std::to_string(opds_catalogs_.size()),
        "USB Mode: " + power_wifi_.usb_mode_label(),
        "Corners: TL=Dark  TR=Lock  BL=Light-  BR=Light+",
        "Power: Exit to Nickel (0) | Reboot to Nickel (42)",
    };

    int y = 230;
    for (const auto& line : lines) {
        c.draw_text(80, static_cast<float>(y), line, fonts_, render::FontFamily::Sans,
                    render::FontStyle::Regular, 34, 0x00141414u);
        y += 88;
    }

    draw_toast(c);
    display_.flush_full(hal::RefreshMode::FastMono);
}

void App::render_opds() {
    render::Canvas c(display_.framebuffer(), display_.width(), display_.height());
    c.fill(0x00FFFFFFu);
    c.draw_text(80, 110, "OPDS Catalogs", fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, 54, 0x00141414u);
    int y = 220;
    for (const auto& cat : opds_catalogs_) {
        c.draw_text(80, static_cast<float>(y), cat.name + " — " + cat.url, fonts_,
                    render::FontFamily::Sans, render::FontStyle::Regular, 28, 0x00222222u);
        y += 80;
    }
    display_.flush_full(hal::RefreshMode::StandardText);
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
    power_wifi_.tick(now_ms);
}

int App::run() {
    render();
    hal::InputEvent ev;
    while (running_ && !power_wifi_.should_exit_to_nickel() && !power_wifi_.should_reboot()) {
        if (input_.poll_event(ev, 250)) {
            handle_event(ev);
        }
        tick(monotonic_ms());
    }
    save_current_book_state();
    save_settings();
    power_wifi_.force_wifi_off();
    return power_wifi_.should_reboot() ? 42 : 0;
}

}  // namespace tome::ui
