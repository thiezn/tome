#include "ui/app.hpp"

#include "render/canvas.hpp"
#include "render/kaleido_color.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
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

struct BusyScope {
    App& app;
    BusyScope(App& a, const std::string& msg, int pct = -1) : app(a) {
        app.show_busy_indicator(msg, pct);
    }
    ~BusyScope() { app.clear_busy_indicator(); }
};

}  // namespace

App::App(hal::DisplayHAL& display, hal::InputHAL& input, hal::FrontlightHAL& frontlight,
         hal::PowerWifiHAL& power_wifi, hal::BluetoothHAL& bluetooth, AppConfig config,
         hal::SshServiceHAL* ssh_service)
    : display_(display),
      input_(input),
      frontlight_(frontlight),
      power_wifi_(power_wifi),
      bluetooth_(bluetooth),
      config_(std::move(config)),
      books_api_(&power_wifi_),
      opds_(power_wifi_) {
    if (ssh_service) {
        ssh_service_ = ssh_service;
    } else {
        owned_ssh_ = std::make_unique<hal::mock::MockSshService>();
        ssh_service_ = owned_ssh_.get();
    }

    layout_cfg_.viewport_w = display_.width();
    layout_cfg_.viewport_h = display_.height();
    layout_cfg_.dpi = display_.dpi();

    hal::GestureConfig gc;
    gc.width = display_.width();
    gc.height = display_.height();
    gestures_ = hal::GestureRecognizer(gc);

    settings_view_ = std::make_unique<SettingsView>(
        display_, frontlight_, power_wifi_, bluetooth_, *ssh_service_, gestures_, db_, fonts_);
    online_books_view_ = std::make_unique<OnlineBooksView>(books_api_, fonts_);
    wire_settings_callbacks();
}

void App::wire_settings_callbacks() {
    SettingsCallbacks cbs;
    cbs.on_exit_to_library = [this]() {
        set_view(AppView::Library);
    };
    cbs.on_dismiss = [this]() {
        if (doc_) set_view(AppView::Reader);
        else set_view(AppView::Library);
    };
    cbs.on_open_opds = [this]() {
        set_view(AppView::Opds);
    };
    cbs.on_open_online_books = [this]() {
        sync_books_api_from_settings();
        online_books_view_->open(OnlineTab::Popular, false);
        set_view(AppView::OnlineBooks);
    };
    cbs.on_books_api_login = [this]() {
        sync_books_api_from_settings();
        auto& st = settings_view_->state();
        if (st.books_api_email.empty() || st.books_api_password.empty()) {
            show_toast("Enter email & password first");
            return;
        }
        BusyScope busy(*this, "Signing in...");
        auto res = books_api_.login(st.books_api_email, st.books_api_password);
        if (res.ok) {
            st.books_api_user_id = res.user_id;
            st.books_api_user_key = res.user_key;
            st.books_api_base_url = books_api_.base_url();
            st.books_api_status_text = "Signed in via " + res.endpoint_used;
            auto q = books_api_.get_download_quota();
            if (q.ok) {
                st.books_api_quota_text = "Quota: " + std::to_string(q.quota.downloads_today) +
                                          "/" + std::to_string(q.quota.downloads_limit);
            }
            save_settings();
            show_toast("Signed in");
        } else {
            st.books_api_status_text = res.error;
            show_toast("Sign-in failed");
        }
    };
    cbs.on_books_api_logout = [this]() {
        auto& st = settings_view_->state();
        st.books_api_user_id.clear();
        st.books_api_user_key.clear();
        st.books_api_quota_text.clear();
        st.books_api_status_text = "Signed out";
        books_api_.clear_auth();
        save_settings();
        show_toast("Signed out");
    };
    cbs.on_books_api_test_connection = [this]() {
        sync_books_api_from_settings();
        auto& st = settings_view_->state();
        BusyScope busy(*this, "Checking API domain...");
        auto hc = books_api_.health_check(st.books_api_base_url);
        if (hc.ok) {
            if (!hc.redirected_base_url.empty()) {
                st.books_api_base_url = hc.redirected_base_url;
                books_api_.set_base_url(hc.redirected_base_url);
                save_settings();
            }
            st.books_api_status_text = "Connected (OK)";
            show_toast("API reachable");
        } else {
            st.books_api_status_text = hc.error;
            show_toast("API unreachable");
        }
    };
    cbs.on_books_api_discover_domain = [this]() {
        sync_books_api_from_settings();
        auto& st = settings_view_->state();
        auto recs = db_.list_api_domains();
        std::vector<net::ApiDomain> doms;
        doms.reserve(recs.size());
        for (const auto& r : recs) {
            doms.push_back({r.domain, r.content_available, r.is_redirector, r.is_custom, r.blocked_until});
        }
        BusyScope busy(*this, "Discovering working domain...");
        auto dr = books_api_.discover_domain(doms);
        int64_t blocked_until = static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()) +
            net::kBlockedMirrorTtlSec;
        for (const auto& bad : dr.newly_blocked_domains) {
            db_.set_api_domain_blocked_until(bad, blocked_until);
        }
        if (dr.ok) {
            st.books_api_base_url = dr.working_base_url;
            books_api_.set_base_url(dr.working_base_url);
            st.books_api_status_text = "Discovered: " + dr.working_base_url;
            save_settings();
            show_toast("Found working domain");
        } else {
            st.books_api_status_text = dr.error;
            show_toast("No reachable domain");
        }
    };
    cbs.on_step_brightness = [this](int delta) { step_brightness(delta); };
    cbs.on_step_warmth = [this](int delta) { step_warmth(delta); };
    cbs.on_set_font_size = [this](float pt) { set_font_size(pt); };
    cbs.on_set_font_family = [this](render::FontFamily fam) { set_font_family(fam); };
    cbs.on_set_font_name = [this](const std::string& name) { set_font_name(name); };
    cbs.on_set_dark_mode = [this](bool dark) {
        display_.set_dark_mode(dark);
        save_current_book_state();
        show_toast(dark ? "Dark Mode" : "Light Mode");
    };
    cbs.on_set_orientation_lock = [this](hal::OrientationLock lock) { set_orientation_lock(lock); };
    cbs.on_set_rotation = [this](int deg, bool auto_rot) { set_screen_rotation(deg, auto_rot); };
    cbs.on_toggle_wifi_quick = [this]() { toggle_wifi(); };
    cbs.on_toggle_bt_quick = [this]() { toggle_bluetooth(); };
    cbs.on_bt_device_connected = [this]() { input_.rescan_devices(); };
    cbs.on_full_refresh = [this]() {
        display_.flush_full(hal::RefreshMode::FullCleanup);
        show_toast("Refreshed");
    };
    cbs.on_toggle_usbms = [this]() {
        if (power_wifi_.is_usbms_active()) {
            power_wifi_.exit_usbms();
            set_view(AppView::Settings);
            show_toast("USBMS stopped");
        } else if (power_wifi_.enter_usbms("/dev/mmcblk0p3", "/mnt/onboard")) {
            set_view(AppView::Usbms);
        } else {
            show_toast("USBMS failed");
        }
    };
    cbs.on_exit_to_nickel = [this]() {
        power_wifi_.request_exit_to_nickel();
        running_ = false;
    };
    cbs.on_reboot_to_nickel = [this]() {
        power_wifi_.request_reboot();
        running_ = false;
    };
    cbs.on_power_off = [this]() { trigger_power_off(); };
    cbs.on_settings_changed = [this]() { save_settings(); };
    cbs.on_toast = [this](const std::string& msg) { show_toast(msg); };
    cbs.on_busy_begin = [this](const std::string& msg) { show_busy_indicator(msg); };
    cbs.on_busy_end = [this]() { clear_busy_indicator(); };
    cbs.get_font_size_pt = [this]() { return layout_cfg_.font_size_pt; };
    cbs.get_font_family = [this]() { return layout_cfg_.body_font; };
    cbs.get_font_name = [this]() {
        return layout_cfg_.font_name.empty()
                   ? std::string(render::FontManager::family_name(layout_cfg_.body_font))
                   : layout_cfg_.font_name;
    };
    cbs.get_orientation_lock = [this]() { return orientation_lock_; };
    cbs.get_rotation_deg = [this]() { return screen_rotation_; };
    cbs.get_auto_rotation = [this]() { return auto_rotation_; };
    settings_view_->set_callbacks(std::move(cbs));

    OnlineBooksCallbacks ocbs;
    ocbs.on_back = [this]() { set_view(AppView::Library); };
    ocbs.on_open_api_settings = [this]() {
        settings_view_->open(SettingsTab::Connectivity);
        settings_view_->push_route(SettingsRoute::BooksApi, "Books API");
        set_view(AppView::Settings);
    };
    ocbs.get_download_dir = [this]() -> std::string {
        const auto& d = settings_view_->state().books_api_download_dir;
        if (!d.empty()) return d;
        return (std::filesystem::path(config_.library_dir) / "Downloads").string();
    };
    ocbs.on_book_downloaded = [this](const std::string& local_path, bool open_now) {
        db_.scan_library_dir(config_.library_dir);
        refresh_library_lists();
        if (open_now) {
            open_book(local_path);
        }
    };
    ocbs.on_toast = [this](const std::string& msg) { show_toast(msg); };
    ocbs.on_busy_begin = [this](const std::string& msg) { show_busy_indicator(msg); };
    ocbs.on_busy_end = [this]() { clear_busy_indicator(); };
    online_books_view_->set_callbacks(std::move(ocbs));
}

void App::sync_books_api_from_settings() {
    const auto& st = settings_view_->state();
    net::ApiSession s;
    s.base_url = st.books_api_base_url;
    s.email = st.books_api_email;
    s.password = st.books_api_password;
    s.user_id = st.books_api_user_id;
    s.user_key = st.books_api_user_key;
    books_api_.set_session(s);
}

void App::set_view(AppView v) {
    if (v == AppView::Settings && view_ != AppView::Settings) {
        return_view_ = (doc_ && view_ == AppView::Reader) ? AppView::Reader : AppView::Library;
        settings_view_->set_overlay_mode(view_ == AppView::Reader && doc_ != nullptr);
    }
    view_ = v;
    gestures_.set_ui_mode(view_ != AppView::Reader);
}

bool App::init() {
    if (!fonts_.init()) return false;

    std::error_code ec;
    std::string fdir = config_.fonts_dir;
    if (fdir.empty() && std::filesystem::is_directory("fonts", ec)) {
        fdir = "fonts";
    }
    if (!fdir.empty()) {
        int loaded_fonts = fonts_.load_fonts_dir(fdir);
        std::fprintf(stderr, "[Tome] loaded %d custom font face(s) from '%s'\n",
                     loaded_fonts, fdir.c_str());
    }

    paginator_ = std::make_unique<layout::Paginator>(fonts_);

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
    if (bright > 0) saved_frontlight_brightness_ = bright;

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

    gestures_.set_corner_hold_action(
        hal::CornerSlot::TopLeft,
        hal::corner_action_from_string(db_.get_setting("corner_tl_hold", "toggle_frontlight")));
    gestures_.set_corner_hold_action(
        hal::CornerSlot::TopRight,
        hal::corner_action_from_string(db_.get_setting("corner_tr_hold", "toggle_touch_lock")));
    gestures_.set_corner_hold_action(
        hal::CornerSlot::BottomLeft,
        hal::corner_action_from_string(db_.get_setting("corner_bl_hold", "bookmark_page")));
    gestures_.set_corner_hold_action(
        hal::CornerSlot::BottomRight,
        hal::corner_action_from_string(db_.get_setting("corner_br_hold", "full_refresh")));

    orientation_lock_ = static_cast<hal::OrientationLock>(
        std::clamp(std::stoi(db_.get_setting("orientation_lock", "0")), 0, 2));
    screen_rotation_ = std::stoi(db_.get_setting("screen_rotation", "0"));
    auto_rotation_ = (db_.get_setting("auto_rotation", "1") == "1");
    // One-time migration for existing DBs where auto_rotation defaulted to 0 before accel support existed.
    if (db_.get_setting("auto_rotation_v2", "").empty()) {
        if (screen_rotation_ == 0 && orientation_lock_ == hal::OrientationLock::Unlocked) {
            auto_rotation_ = true;
            db_.set_setting("auto_rotation", "1");
        }
        db_.set_setting("auto_rotation_v2", "1");
    }
    apply_rotation(screen_rotation_);

    status_bar_visible_ = (db_.get_setting("reader_status_bar", "1") != "0");

    std::string def_font = db_.get_setting("default_font_name", fonts_.default_body_font());
    if (fonts_.has_family(def_font)) {
        layout_cfg_.font_name = def_font;
    } else {
        layout_cfg_.font_name = fonts_.default_body_font();
    }

    auto& st = settings_view_->state();
    st.wifi_idle_timeout_sec =
        std::stoi(db_.get_setting("wifi_idle_timeout_sec", std::to_string(config_.wifi_idle_timeout_sec)));
    power_wifi_.set_idle_timeout_sec(
        st.wifi_idle_timeout_sec > 0 ? st.wifi_idle_timeout_sec : 86400);

    auto doms = db_.list_api_domains();
    std::string default_api_url = doms.empty()
                                      ? "https://thieznbooksapi.sk"
                                      : net::BooksApiClient::normalize_base_url(doms.front().domain);
    st.books_api_base_url = db_.get_setting("books_api_base_url", default_api_url);
    st.books_api_email = db_.get_setting("books_api_email", "");
    st.books_api_password = db_.get_setting("books_api_password", "");
    st.books_api_user_id = db_.get_setting("books_api_user_id", "");
    st.books_api_user_key = db_.get_setting("books_api_user_key", "");
    st.books_api_download_dir = db_.get_setting(
        "books_api_download_dir",
        (std::filesystem::path(config_.library_dir) / "Downloads").string());
    sync_books_api_from_settings();

    ssh_service_->set_port(std::stoi(db_.get_setting("ssh_port", "2222")));
    std::string ssh_auth = db_.get_setting("ssh_auth_mode", "key");
    if (ssh_auth == "password_only") {
        ssh_service_->set_auth_mode(hal::SshAuthMode::PasswordOnly);
    } else if (ssh_auth == "password") {
        ssh_service_->set_auth_mode(hal::SshAuthMode::PasswordAndKey);
    } else {
        ssh_service_->set_auth_mode(hal::SshAuthMode::KeyOnly);
    }
    ssh_service_->set_password(db_.get_setting("ssh_password", ""));

    st.net_hostname = db_.get_setting("net_hostname", st.net_hostname);
    st.net_static_ip_enabled = (db_.get_setting("net_static_ip_enabled", "0") == "1");
    st.net_static_ip = db_.get_setting("net_static_ip", st.net_static_ip);
    st.net_gateway = db_.get_setting("net_gateway", st.net_gateway);
    st.net_dns = db_.get_setting("net_dns", st.net_dns);
    st.net_proxy_enabled = (db_.get_setting("net_proxy_enabled", "0") == "1");
    st.net_proxy_url = db_.get_setting("net_proxy_url", st.net_proxy_url);

    const std::size_t bt_count = static_cast<std::size_t>(hal::Bt8BitDoButton::Count);
    for (std::size_t i = 0; i < bt_count; ++i) {
        auto btn = static_cast<hal::Bt8BitDoButton>(i);
        std::string key = std::string("bt8bitdo_") + hal::bt8bitdo_button_id(btn);
        std::string def = hal::corner_action_name(hal::bt8bitdo_default_action(btn));
        st.bt8bitdo_map[i] = hal::corner_action_from_string(db_.get_setting(key, def));
    }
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

    db_.set_setting("corner_tl_hold",
                    hal::corner_action_name(gestures_.corner_hold_action(hal::CornerSlot::TopLeft)));
    db_.set_setting("corner_tr_hold",
                    hal::corner_action_name(gestures_.corner_hold_action(hal::CornerSlot::TopRight)));
    db_.set_setting("corner_bl_hold",
                    hal::corner_action_name(gestures_.corner_hold_action(hal::CornerSlot::BottomLeft)));
    db_.set_setting("corner_br_hold",
                    hal::corner_action_name(gestures_.corner_hold_action(hal::CornerSlot::BottomRight)));

    db_.set_setting("orientation_lock", std::to_string(static_cast<int>(orientation_lock_)));
    db_.set_setting("screen_rotation", std::to_string(screen_rotation_));
    db_.set_setting("auto_rotation", auto_rotation_ ? "1" : "0");
    db_.set_setting("auto_rotation_v2", "1");
    db_.set_setting("reader_status_bar", status_bar_visible_ ? "1" : "0");
    if (!layout_cfg_.font_name.empty()) {
        db_.set_setting("default_font_name", layout_cfg_.font_name);
    }

    const auto& st = settings_view_->state();
    db_.set_setting("wifi_idle_timeout_sec", std::to_string(st.wifi_idle_timeout_sec));
    db_.set_setting("books_api_base_url", st.books_api_base_url);
    db_.set_setting("books_api_email", st.books_api_email);
    db_.set_setting("books_api_password", st.books_api_password);
    db_.set_setting("books_api_user_id", st.books_api_user_id);
    db_.set_setting("books_api_user_key", st.books_api_user_key);
    db_.set_setting("books_api_download_dir", st.books_api_download_dir);
    sync_books_api_from_settings();
    db_.set_setting("ssh_port", std::to_string(ssh_service_->port()));
    std::string ssh_auth_str = "key";
    if (ssh_service_->auth_mode() == hal::SshAuthMode::PasswordAndKey) {
        ssh_auth_str = "password";
    } else if (ssh_service_->auth_mode() == hal::SshAuthMode::PasswordOnly) {
        ssh_auth_str = "password_only";
    }
    db_.set_setting("ssh_auth_mode", ssh_auth_str);
    db_.set_setting("ssh_password", ssh_service_->password());

    db_.set_setting("net_hostname", st.net_hostname);
    db_.set_setting("net_static_ip_enabled", st.net_static_ip_enabled ? "1" : "0");
    db_.set_setting("net_static_ip", st.net_static_ip);
    db_.set_setting("net_gateway", st.net_gateway);
    db_.set_setting("net_dns", st.net_dns);
    db_.set_setting("net_proxy_enabled", st.net_proxy_enabled ? "1" : "0");
    db_.set_setting("net_proxy_url", st.net_proxy_url);

    const std::size_t bt_count = static_cast<std::size_t>(hal::Bt8BitDoButton::Count);
    for (std::size_t i = 0; i < bt_count; ++i) {
        auto btn = static_cast<hal::Bt8BitDoButton>(i);
        std::string key = std::string("bt8bitdo_") + hal::bt8bitdo_button_id(btn);
        db_.set_setting(key, hal::corner_action_name(st.bt8bitdo_map[i]));
    }
}

bool App::open_book(const std::string& path) {
    BusyScope busy(*this, "Opening book...", 20);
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
    db_.import_koreader_if_unopened(current_book_id_, path);

    chapter_idx_ = 0;
    page_idx_ = 0;
    current_book_finished_ = false;
    current_book_koreader_synced_ = 0;

    layout_cfg_.font_name = db_.get_setting("default_font_name", fonts_.default_body_font());
    if (!fonts_.has_family(layout_cfg_.font_name)) {
        layout_cfg_.font_name = fonts_.default_body_font();
    }
    library::ReadingState st;
    const bool has_state = db_.load_reading_state(current_book_id_, st);
    if (has_state) {
        chapter_idx_ = std::min(st.chapter_idx,
                                doc_->chapter_count() > 0 ? doc_->chapter_count() - 1 : 0);
        page_idx_ = st.page_idx;
        current_book_finished_ = st.finished;
        current_book_koreader_synced_ = st.koreader_synced;
        layout_cfg_.body_font = static_cast<render::FontFamily>(std::clamp(st.font_family, 0, 2));
        if (!st.font_name.empty() && fonts_.has_family(st.font_name)) {
            layout_cfg_.font_name = st.font_name;
        }
        layout_cfg_.font_size_pt = std::clamp(st.font_size_pt, 8.0f, 36.0f);
        layout_cfg_.line_height = std::clamp(st.line_height, 1.1f, 2.2f);
        layout_cfg_.margin_x = std::clamp(st.margin_x, 24, 240);
        layout_cfg_.justify = st.justify;
        display_.set_dark_mode(st.dark_mode);
    }

    update_busy_indicator("Paginating...", 70);
    repaginate_current_chapter();
    rebuild_chapter_page_counts();

    if (has_state && st.koreader_synced == 1) {
        const float pct = std::clamp(st.percent_finished, 0.0f, 1.0f);
        if (doc_->is_fixed_layout()) {
            std::size_t total = chapter_page_count();
            if (st.page_idx > 0 && total > 0) {
                page_idx_ = std::min(st.page_idx, total - 1);
            } else if (pct > 0.0f && total > 1) {
                page_idx_ = std::min(
                    static_cast<std::size_t>(std::lround(pct * static_cast<float>(total - 1))),
                    total - 1);
            }
        } else if (pct > 0.0f && !chapter_page_counts_.empty()) {
            std::size_t total_pages = 0;
            for (std::size_t cnt : chapter_page_counts_) {
                total_pages += std::max<std::size_t>(1, cnt);
            }
            if (total_pages > 1) {
                std::size_t target = static_cast<std::size_t>(
                    std::lround(pct * static_cast<float>(total_pages - 1)));
                std::size_t accum = 0;
                std::size_t target_ch = 0;
                std::size_t local_pg = 0;
                std::size_t ch_est = 1;
                for (std::size_t c = 0; c < chapter_page_counts_.size(); ++c) {
                    std::size_t cnt = std::max<std::size_t>(1, chapter_page_counts_[c]);
                    if (target < accum + cnt || c + 1 == chapter_page_counts_.size()) {
                        target_ch = c;
                        local_pg = (target >= accum) ? std::min(target - accum, cnt - 1) : 0;
                        ch_est = cnt;
                        break;
                    }
                    accum += cnt;
                }
                chapter_idx_ = target_ch;
                repaginate_current_chapter();
                std::size_t actual_cnt = chapter_page_count();
                if (actual_cnt > 1 && ch_est > 1) {
                    float frac = static_cast<float>(local_pg) / static_cast<float>(ch_est - 1);
                    page_idx_ = std::min(
                        static_cast<std::size_t>(std::lround(frac * static_cast<float>(actual_cnt - 1))),
                        actual_cnt - 1);
                } else {
                    page_idx_ = 0;
                }
            }
        }
        current_book_koreader_synced_ = 2;
        save_current_book_state();
    }

    if (page_idx_ >= chapter_page_count()) {
        page_idx_ = chapter_page_count() > 0 ? chapter_page_count() - 1 : 0;
    }
    view_ = AppView::Reader;
    gestures_.set_ui_mode(false);
    return true;
}

void App::save_current_book_state() {
    if (current_book_id_ <= 0) return;
    std::size_t left = 0, read = 0, total = 0;
    compute_page_progress(left, read, total);
    float pct = (total > 0) ? std::clamp(static_cast<float>(read) / static_cast<float>(total),
                                         0.0f, 1.0f)
                            : 0.0f;
    current_book_finished_ = (total > 0 && read >= total) ||
                             (current_book_finished_ && pct >= 0.99f);

    library::ReadingState st;
    st.book_id = current_book_id_;
    st.chapter_idx = chapter_idx_;
    st.page_idx = page_idx_;
    st.font_family = static_cast<int>(layout_cfg_.body_font);
    st.font_name = layout_cfg_.font_name;
    st.font_size_pt = layout_cfg_.font_size_pt;
    st.line_height = layout_cfg_.line_height;
    st.margin_x = layout_cfg_.margin_x;
    st.justify = layout_cfg_.justify;
    st.dark_mode = display_.dark_mode();
    st.percent_finished = current_book_finished_ ? 1.0f : pct;
    st.finished = current_book_finished_;
    st.koreader_synced = current_book_koreader_synced_;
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
    if (chapter_idx_ < chapter_page_counts_.size()) {
        chapter_page_counts_[chapter_idx_] = std::max<std::size_t>(1, chapter_layout_.pages.size());
    }
    if (current_book_id_ > 0) {
        auto blob = chapter_layout_.serialize_index();
        db_.save_pagination_cache(current_book_id_, chapter_idx_, layout_cfg_.hash_string(),
                                  chapter_layout_.pages.size(), blob);
    }
}

void App::rebuild_chapter_page_counts() {
    chapter_page_counts_.clear();
    if (!doc_) return;
    if (doc_->is_fixed_layout()) {
        chapter_page_counts_.push_back(std::max<std::size_t>(1, doc_->fixed_page_count()));
        return;
    }
    const std::size_t ch_count = doc_->chapter_count();
    if (ch_count == 0) return;
    chapter_page_counts_.assign(ch_count, 1);

    const std::string lhash = layout_cfg_.hash_string();
    const bool paginate_all = (ch_count <= 20);
    std::size_t cur_pages = std::max<std::size_t>(1, chapter_layout_.pages.size());
    if (chapter_idx_ < ch_count) {
        chapter_page_counts_[chapter_idx_] = cur_pages;
    }

    // Measure chars-per-page from current chapter to estimate uncached chapters cheaply on large EPUBs.
    std::size_t cur_chars = 0;
    if (chapter_idx_ < ch_count) {
        for (const auto& blk : doc_->chapter(chapter_idx_).blocks) {
            for (const auto& sp : blk.spans) cur_chars += sp.text.size();
        }
    }
    const std::size_t chars_per_page = std::max<std::size_t>(400, cur_chars / cur_pages);

    for (std::size_t c = 0; c < ch_count; ++c) {
        if (c == chapter_idx_) continue;
        std::size_t cached_pages = 0;
        std::vector<uint8_t> dummy;
        if (current_book_id_ > 0 &&
            db_.load_pagination_cache(current_book_id_, c, lhash, cached_pages, dummy) &&
            cached_pages > 0) {
            chapter_page_counts_[c] = cached_pages;
            continue;
        }
        if (paginate_all && paginator_) {
            auto layout = paginator_->layout_chapter(doc_->chapter(c), layout_cfg_);
            std::size_t cnt = std::max<std::size_t>(1, layout.pages.size());
            chapter_page_counts_[c] = cnt;
            if (current_book_id_ > 0) {
                db_.save_pagination_cache(current_book_id_, c, lhash, cnt, layout.serialize_index());
            }
        } else {
            std::size_t ch_chars = 0;
            for (const auto& blk : doc_->chapter(c).blocks) {
                for (const auto& sp : blk.spans) ch_chars += sp.text.size();
            }
            chapter_page_counts_[c] =
                std::max<std::size_t>(1, (ch_chars + chars_per_page - 1) / chars_per_page);
        }
    }
}

void App::compute_page_progress(std::size_t& pages_till_next_chapter,
                                std::size_t& total_pages_read,
                                std::size_t& total_pages) const {
    pages_till_next_chapter = 0;
    total_pages_read = 0;
    total_pages = 0;
    if (!doc_) return;

    if (doc_->is_fixed_layout()) {
        total_pages = doc_->fixed_page_count();
        if (total_pages == 0) return;
        total_pages_read = std::min(page_idx_ + 1, total_pages);
        pages_till_next_chapter = (total_pages > total_pages_read) ? (total_pages - total_pages_read) : 0;
        return;
    }

    const std::size_t cur_ch_pages = std::max<std::size_t>(1, chapter_page_counts_.empty()
                                                                  ? chapter_layout_.pages.size()
                                                                  : chapter_page_counts_[std::min(chapter_idx_, chapter_page_counts_.size() - 1)]);
    const std::size_t cur_pg_1 = std::min(page_idx_ + 1, cur_ch_pages);
    pages_till_next_chapter = (cur_ch_pages > cur_pg_1) ? (cur_ch_pages - cur_pg_1) : 0;

    if (chapter_page_counts_.size() == doc_->chapter_count()) {
        std::size_t before = 0;
        for (std::size_t i = 0; i < chapter_page_counts_.size(); ++i) {
            std::size_t cnt = std::max<std::size_t>(1, chapter_page_counts_[i]);
            if (i < chapter_idx_) before += cnt;
            total_pages += cnt;
        }
        total_pages_read = std::min(before + cur_pg_1, total_pages);
    } else {
        total_pages = cur_ch_pages;
        total_pages_read = cur_pg_1;
    }
}

std::string App::reader_status_bar_text() const {
    if (!doc_) return "";
    std::string chapter_name;
    if (doc_->is_fixed_layout()) {
        chapter_name = doc_->metadata().title;
    } else if (chapter_idx_ < doc_->chapter_count()) {
        chapter_name = doc_->chapter(chapter_idx_).title;
        if (chapter_name.empty()) {
            chapter_name = "Chapter " + std::to_string(chapter_idx_ + 1);
        }
    }
    if (chapter_name.empty()) chapter_name = doc_->metadata().title;

    int batt = std::clamp(power_wifi_.battery_percent(), 0, 100);
    std::size_t left = 0, read = 0, total = 0;
    compute_page_progress(left, read, total);

    std::ostringstream oss;
    oss << chapter_name << " - " << batt << "%, "
        << left << " / " << read << " / " << total;
    return oss.str();
}

void App::set_font_size(float pt) {
    float clamped = std::clamp(pt, 8.0f, 36.0f);
    if (std::abs(layout_cfg_.font_size_pt - clamped) < 0.01f) return;
    BusyScope busy(*this, "Updating layout...", 50);
    layout_cfg_.font_size_pt = clamped;
    repaginate_current_chapter();
    rebuild_chapter_page_counts();
    page_idx_ = std::min(page_idx_, chapter_page_count() > 0 ? chapter_page_count() - 1 : 0);
    save_current_book_state();
    show_toast("Font " + std::to_string(static_cast<int>(clamped)) + "pt");
}

void App::set_font_family(render::FontFamily fam) {
    BusyScope busy(*this, "Updating layout...", 50);
    layout_cfg_.body_font = fam;
    layout_cfg_.font_name = render::FontManager::family_name(fam);
    repaginate_current_chapter();
    rebuild_chapter_page_counts();
    page_idx_ = std::min(page_idx_, chapter_page_count() > 0 ? chapter_page_count() - 1 : 0);
    save_current_book_state();
    db_.set_setting("default_font_name", layout_cfg_.font_name);
    show_toast(std::string("Font: ") + render::FontManager::family_name(fam));
}

void App::set_font_name(const std::string& name) {
    if (name.empty() || !fonts_.has_family(name)) return;
    BusyScope busy(*this, "Updating layout...", 50);
    layout_cfg_.font_name = name;
    if (name == "Serif") layout_cfg_.body_font = render::FontFamily::Serif;
    else if (name == "Sans") layout_cfg_.body_font = render::FontFamily::Sans;
    else if (name == "Mono") layout_cfg_.body_font = render::FontFamily::Mono;
    repaginate_current_chapter();
    rebuild_chapter_page_counts();
    page_idx_ = std::min(page_idx_, chapter_page_count() > 0 ? chapter_page_count() - 1 : 0);
    save_current_book_state();
    db_.set_setting("default_font_name", name);
    show_toast("Font: " + name);
}

void App::next_page() {
    if (!doc_) return;
    std::size_t total = chapter_page_count();
    if (page_idx_ + 1 < total) {
        ++page_idx_;
    } else if (!doc_->is_fixed_layout() && chapter_idx_ + 1 < doc_->chapter_count()) {
        BusyScope busy(*this, "Loading chapter...");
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
        BusyScope busy(*this, "Loading chapter...");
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

void App::toggle_status_bar() {
    status_bar_visible_ = !status_bar_visible_;
    db_.set_setting("reader_status_bar", status_bar_visible_ ? "1" : "0");
}

void App::toggle_frontlight() {
    if (frontlight_.brightness() > 0) {
        saved_frontlight_brightness_ = frontlight_.brightness();
        frontlight_.set_brightness(0);
        show_toast("Frontlight OFF");
    } else {
        int restore = saved_frontlight_brightness_ > 0 ? saved_frontlight_brightness_ : 40;
        frontlight_.set_brightness(restore);
        show_toast("Light " + std::to_string(restore) + "%");
    }
    db_.set_setting("frontlight_brightness", std::to_string(frontlight_.brightness()));
}

void App::toggle_bookmark() {
    if (current_book_id_ <= 0) {
        show_toast("No book open");
        return;
    }
    if (db_.has_bookmark(current_book_id_, chapter_idx_, page_idx_)) {
        db_.remove_bookmark(current_book_id_, chapter_idx_, page_idx_);
        show_toast("Bookmark removed");
    } else {
        std::string lbl = "Ch " + std::to_string(chapter_idx_ + 1) + " p." +
                          std::to_string(page_idx_ + 1);
        db_.add_bookmark(current_book_id_, chapter_idx_, page_idx_, lbl);
        show_toast("Bookmarked");
    }
}

void App::open_toc() {
    if (!doc_) {
        show_toast("No book open");
        return;
    }
    toc_page_ = static_cast<int>(chapter_idx_) / 8;
    set_view(AppView::Toc);
}

void App::toggle_wifi() {
    if (power_wifi_.wifi_state() == hal::WifiState::Off) {
        power_wifi_.acquire_wifi();
        show_toast("Wi-Fi ON");
    } else {
        power_wifi_.force_wifi_off();
        show_toast("Wi-Fi OFF");
    }
}

void App::toggle_bluetooth() {
    bool next = !bluetooth_.is_powered();
    bool ok = bluetooth_.set_powered(next);
    if (next) {
        show_toast(ok ? "Bluetooth ON" : "Bluetooth failed");
    } else {
        show_toast("Bluetooth OFF");
    }
}

void App::set_orientation_lock(hal::OrientationLock lock) {
    orientation_lock_ = lock;
    save_settings();
    if (lock == hal::OrientationLock::Portrait) show_toast("Locked: Portrait");
    else if (lock == hal::OrientationLock::Landscape) show_toast("Locked: Landscape");
    else show_toast("Orientation Unlocked");
}

void App::apply_rotation(int deg) {
    int r = ((deg % 360) + 360) % 360;
    screen_rotation_ = (r == 90 || r == 180 || r == 270) ? r : 0;
    display_.set_rotation(screen_rotation_);
    input_.set_rotation(screen_rotation_);

    gestures_.config().width = display_.width();
    gestures_.config().height = display_.height();

    bool viewport_changed = (layout_cfg_.viewport_w != display_.width() ||
                             layout_cfg_.viewport_h != display_.height());
    layout_cfg_.viewport_w = display_.width();
    layout_cfg_.viewport_h = display_.height();

    if (viewport_changed) {
        page_cache_.clear();
        if (doc_) {
            BusyScope busy(*this, "Updating layout...", 50);
            repaginate_current_chapter();
            rebuild_chapter_page_counts();
            page_idx_ = std::min(page_idx_,
                                 chapter_page_count() > 0 ? chapter_page_count() - 1 : 0);
        }
    }
    last_rendered_view_ = AppView::Usbms;  // force FullCleanup on next render
}

void App::set_screen_rotation(int deg, bool auto_rot) {
    auto_rotation_ = auto_rot;
    apply_rotation(deg);
    save_settings();
    if (auto_rot) show_toast("Rotation: Auto");
    else show_toast("Rotation: " + std::to_string(screen_rotation_) + " deg");
}

void App::execute_corner_action(hal::CornerAction action) {
    switch (action) {
        case hal::CornerAction::None:             break;
        case hal::CornerAction::NextPage:         next_page(); break;
        case hal::CornerAction::PrevPage:         prev_page(); break;
        case hal::CornerAction::ToggleFrontlight: toggle_frontlight(); break;
        case hal::CornerAction::ToggleDarkMode:   toggle_dark_mode(); break;
        case hal::CornerAction::BookmarkPage:     toggle_bookmark(); break;
        case hal::CornerAction::OpenToc:          open_toc(); break;
        case hal::CornerAction::ToggleWifi:       toggle_wifi(); break;
        case hal::CornerAction::FullRefresh:
            display_.flush_full(hal::RefreshMode::FullCleanup);
            show_toast("Refreshed");
            break;
        case hal::CornerAction::ToggleTouchLock:  toggle_touch_lock(); break;
        case hal::CornerAction::BrightnessUp:     step_brightness(+10); break;
        case hal::CornerAction::BrightnessDown:   step_brightness(-10); break;
        case hal::CornerAction::OpenMenu:
            set_view(view_ == AppView::Reader ? AppView::Settings
                                              : (doc_ ? AppView::Reader : AppView::Library));
            break;
    }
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
            sleeping_ = false;
            hal::InputEvent junk;
            while (input_.poll_event(junk, 0)) {}
            gestures_.reset_state();
            ignore_power_until_ms_ = monotonic_ms() + 800;
            display_.on_resume();
            frontlight_.set_brightness(saved_brightness_);
            last_rendered_view_ = AppView::Usbms;  // force FullCleanup on wake
            render();
        }
    } else {
        sleeping_ = false;
        gestures_.reset_state();
        display_.on_resume();
        frontlight_.set_brightness(saved_brightness_);
        last_rendered_view_ = AppView::Usbms;  // force FullCleanup on wake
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
    if (val > 0) saved_frontlight_brightness_ = val;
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

void App::draw_busy_bar(render::Canvas& canvas) {
    if (!busy_) return;
    const int w = display_.width();
    const int h = display_.height();
    const int bar_h = 56;
    const int bar_y = h - bar_h;
    const uint32_t bg = 0x00141414u;
    const uint32_t fg = 0x00FFFFFFu;
    const uint32_t dim = 0x00555555u;

    canvas.fill_rect({0, bar_y, w, bar_h}, bg);
    canvas.draw_hline(0, bar_y, w, fg, 2);

    const int font_px = 26;
    const auto fm = fonts_.metrics(render::FontFamily::Sans, render::FontStyle::Regular, font_px);
    const float baseline_y =
        static_cast<float>(bar_y) + (static_cast<float>(bar_h) + fm.ascender * 0.72f) * 0.5f;
    canvas.draw_text(28.0f, baseline_y, busy_text_.empty() ? "Working..." : busy_text_,
                     fonts_, render::FontFamily::Sans, render::FontStyle::Regular, font_px, fg);

    // Compact 8-segment progress bar on the right side of the status bar.
    constexpr int kBlocks = 8;
    const int block_w = 22;
    const int block_h = 18;
    const int block_gap = 6;
    const int total_w = kBlocks * block_w + (kBlocks - 1) * block_gap;
    const int start_x = w - 28 - total_w;
    const int start_y = bar_y + (bar_h - block_h) / 2;

    if (busy_progress_pct_ >= 0) {
        int pct = std::clamp(busy_progress_pct_, 0, 100);
        int filled = (pct * kBlocks + 50) / 100;
        for (int i = 0; i < kBlocks; ++i) {
            hal::Rect br{start_x + i * (block_w + block_gap), start_y, block_w, block_h};
            canvas.fill_rect(br, i < filled ? fg : dim);
            canvas.draw_rect(br, fg, 1);
        }
    } else {
        for (int i = 0; i < kBlocks; ++i) {
            hal::Rect br{start_x + i * (block_w + block_gap), start_y, block_w, block_h};
            bool lit = (i % 2 == 0);
            canvas.fill_rect(br, lit ? fg : dim);
            canvas.draw_rect(br, fg, 1);
        }
    }
}

void App::show_busy_indicator(const std::string& message, int progress_pct) {
    ++busy_depth_;
    busy_ = true;
    busy_text_ = message;
    busy_progress_pct_ = progress_pct;

    const int w = display_.width();
    const int h = display_.height();
    const int bar_h = 56;
    render::Canvas c(display_.framebuffer(), w, h);
    draw_busy_bar(c);
    display_.flush({0, h - bar_h, w, bar_h}, hal::RefreshMode::StandardText);
}

void App::update_busy_indicator(const std::string& message, int progress_pct) {
    if (!busy_) {
        show_busy_indicator(message, progress_pct);
        return;
    }
    busy_text_ = message;
    busy_progress_pct_ = progress_pct;

    const int w = display_.width();
    const int h = display_.height();
    const int bar_h = 56;
    render::Canvas c(display_.framebuffer(), w, h);
    draw_busy_bar(c);
    display_.flush({0, h - bar_h, w, bar_h}, hal::RefreshMode::StandardText);
}

void App::clear_busy_indicator() {
    if (busy_depth_ > 0) --busy_depth_;
    if (busy_depth_ > 0) return;

    busy_ = false;
    busy_text_.clear();
    busy_progress_pct_ = -1;

    // Drop any touches or keys queued while the UI was blocked so nothing replays at once.
    input_.drain_events();
    gestures_.reset_state();
    if (config_.post_busy_cooldown_ms > 0) {
        ignore_touch_until_ms_ = monotonic_ms() + static_cast<uint64_t>(config_.post_busy_cooldown_ms);
    }
}

void App::handle_event(const hal::InputEvent& ev) {
    last_now_ms_ = ev.timestamp_ms > 0 ? ev.timestamp_ms : last_now_ms_;

    const bool is_touch_ev = (ev.type == hal::InputEventType::TouchDown ||
                              ev.type == hal::InputEventType::TouchMove ||
                              ev.type == hal::InputEventType::TouchUp);

    // Block touchscreen input while a blocking operation is running or cooling down.
    if (is_touch_ev && (busy_ || (ignore_touch_until_ms_ > 0 &&
                                  monotonic_ms() < ignore_touch_until_ms_))) {
        return;
    }

    // Stylus 2 low-latency direct-to-framebuffer fast-path in Reader view (uses WAVE_A2).
    const bool is_stylus_ev = (ev.type == hal::InputEventType::StylusDown ||
                               ev.type == hal::InputEventType::StylusMove ||
                               ev.type == hal::InputEventType::StylusUp);
    if (is_stylus_ev) {
        if (sleeping_ || busy_ || view_ != AppView::Reader) {
            stylus_active_ = false;
            return;
        }
        const int thickness =
            ev.is_eraser ? 14 : std::clamp(2 + (ev.pressure * 4) / 1024, 2, 6);
        const uint32_t color = ev.is_eraser ? 0x00FFFFFFu : 0x00141414u;
        if (ev.type == hal::InputEventType::StylusDown) {
            stylus_active_ = true;
            stylus_last_x_ = ev.x;
            stylus_last_y_ = ev.y;
            display_.draw_stylus_segment(ev.x, ev.y, ev.x, ev.y, thickness, color);
        } else if (ev.type == hal::InputEventType::StylusMove && stylus_active_) {
            display_.draw_stylus_segment(stylus_last_x_, stylus_last_y_, ev.x, ev.y,
                                         thickness, color);
            stylus_last_x_ = ev.x;
            stylus_last_y_ = ev.y;
        } else if (ev.type == hal::InputEventType::StylusUp) {
            if (stylus_active_) {
                display_.draw_stylus_segment(stylus_last_x_, stylus_last_y_, ev.x, ev.y,
                                             thickness, color);
            }
            stylus_active_ = false;
        }
        return;
    }

    if (ev.type == hal::InputEventType::OrientationChanged) {
        if (sleeping_ || busy_ || !auto_rotation_) return;
        const int target_deg = ev.orientation_deg;
        if (target_deg != 0 && target_deg != 90 && target_deg != 180 && target_deg != 270) {
            return;
        }
        if (orientation_lock_ == hal::OrientationLock::Portrait &&
            target_deg != 0 && target_deg != 180) {
            return;
        }
        if (orientation_lock_ == hal::OrientationLock::Landscape &&
            target_deg != 90 && target_deg != 270) {
            return;
        }
        int fb_deg = (((display_.fb_rotate() & 3) - 1 + 4) % 4) * 90;
        int desired_rot = (target_deg - fb_deg + 360) % 360;
        if (desired_rot != screen_rotation_) {
            apply_rotation(desired_rot);
            render();
        }
        return;
    }

    // Debounce immediate power-button echo right after waking from hardware suspend.
    if (ev.key == hal::KeyCode::Power && monotonic_ms() < ignore_power_until_ms_) {
        return;
    }

    // Intercept Bluetooth HID events in Settings Test Mode or custom 8BitDo Micro mappings.
    if (ev.type == hal::InputEventType::BluetoothHidKey && !sleeping_) {
        if (view_ == AppView::Settings &&
            settings_view_->handle_bt_hid_event(ev.raw_code, ev.key)) {
            render();
            return;
        }
        if (ev.raw_code != 0) {
            auto btn = hal::bt8bitdo_from_raw_code(ev.raw_code);
            if (btn != hal::Bt8BitDoButton::Count) {
                auto act = settings_view_->state().bt8bitdo_map[static_cast<std::size_t>(btn)];
                execute_corner_action(act);
                render();
                return;
            }
        }
    }

    hal::UiAction act = gestures_.process(ev);
    if (act.suppressed_by_lock) return;

    // Defense-in-depth: corner hotspot actions triggered by touch are only valid in Reader view.
    if (view_ != AppView::Reader && act.from_touch) {
        switch (act.type) {
            case hal::UiActionType::ToggleDarkMode:
            case hal::UiActionType::ToggleTouchLock:
            case hal::UiActionType::ToggleFrontlight:
            case hal::UiActionType::BookmarkPage:
            case hal::UiActionType::OpenToc:
            case hal::UiActionType::ToggleWifi:
            case hal::UiActionType::BrightnessUp:
            case hal::UiActionType::BrightnessDown:
            case hal::UiActionType::FullRefresh:
            case hal::UiActionType::ToggleStatusBar:
                return;
            default:
                break;
        }
    }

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
        case hal::UiActionType::ToggleStatusBar:
            if (view_ == AppView::Reader) {
                toggle_status_bar();
                render();
            }
            return;
        case hal::UiActionType::ToggleFrontlight:
            toggle_frontlight();
            render();
            return;
        case hal::UiActionType::BookmarkPage:
            toggle_bookmark();
            render();
            return;
        case hal::UiActionType::OpenToc:
            open_toc();
            render();
            return;
        case hal::UiActionType::ToggleWifi:
            toggle_wifi();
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
            if (view_ == AppView::Reader) set_view(AppView::Settings);
            else if (doc_) set_view(AppView::Reader);
            else set_view(AppView::Library);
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
                if (act.y < 145 && act.x >= w - 290) {
                    set_view(AppView::Settings);
                    render();
                    return;
                }
                if (!current_category_.empty() && act.y < 145 &&
                    act.x >= w - 500 && act.x < w - 290) {
                    current_category_.clear();
                    library_page_ = 0;
                    refresh_library_lists();
                    render();
                    return;
                }
                if (current_category_.empty() && act.y < 145 &&
                    act.x >= w - 500 && act.x < w - 290) {
                    sync_books_api_from_settings();
                    online_books_view_->open(OnlineTab::Popular, false);
                    set_view(AppView::OnlineBooks);
                    render();
                    return;
                }
                constexpr std::size_t kPerPage = 10;
                if (current_category_.empty()) {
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
                            library_page_ = 0;
                            refresh_library_lists();
                            render();
                        }
                    }
                    return;
                }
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
                bool handled = settings_view_->handle_tap(act.x, act.y, w, h);
                std::fprintf(stderr, "[Tome] Settings tap (%d,%d) handled=%d\n",
                             act.x, act.y, handled ? 1 : 0);
                if (handled) {
                    render();
                }
                return;
            }
            if (view_ == AppView::Toc) {
                if (toc_hits_.dispatch(act.x, act.y)) {
                    render();
                }
                return;
            }
            if (view_ == AppView::OnlineBooks) {
                if (online_books_view_->handle_tap(act.x, act.y, w, h)) {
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
            if (view_ == AppView::Usbms) {
                power_wifi_.exit_usbms();
                set_view(AppView::Settings);
                render();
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
                            doc_->metadata().title, pg_idx, chapter_layout_.pages.size(),
                            0x00FFFFFFu, 0x00141414u, 0x00666666u, false);
}

void App::prerender_neighbors() {
    if (!doc_) return;
    const std::string lhash = layout_cfg_.hash_string();
    const std::size_t total = chapter_page_count();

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

void App::draw_reader_status_bar(render::Canvas& canvas) {
    if (!status_bar_visible_ || !doc_) return;

    const int w = display_.width();
    const int h = display_.height();
    const int bar_h = std::max(44, std::min(72, layout_cfg_.margin_bottom - 20));
    const int bar_y = h - bar_h;
    const uint32_t bg = 0x00FFFFFFu;
    const uint32_t fg = 0x00222222u;
    const uint32_t border = 0x00AAAAAAu;

    canvas.fill_rect({0, bar_y, w, bar_h}, bg);
    canvas.draw_hline(0, bar_y, w, border, 1);

    std::string chapter_name;
    if (doc_->is_fixed_layout()) {
        chapter_name = doc_->metadata().title;
    } else if (chapter_idx_ < doc_->chapter_count()) {
        chapter_name = doc_->chapter(chapter_idx_).title;
        if (chapter_name.empty()) {
            chapter_name = "Chapter " + std::to_string(chapter_idx_ + 1);
        }
    }
    if (chapter_name.empty()) chapter_name = doc_->metadata().title;

    int batt = std::clamp(power_wifi_.battery_percent(), 0, 100);
    bool charging = power_wifi_.is_charging();
    std::size_t left = 0, read = 0, total = 0;
    compute_page_progress(left, read, total);

    const int font_px = std::max(16, render::FontManager::pt_to_px(7.0f, layout_cfg_.dpi));
    const std::string sep_batt = " - " + std::to_string(batt) + "%";
    const std::string suffix_pages =
        ", " + std::to_string(left) + " / " + std::to_string(read) + " / " + std::to_string(total);

    const int icon_body_w = std::max(26, font_px + 8);
    const int icon_body_h = std::max(14, (font_px * 68) / 100);
    const int icon_nub_w = std::max(3, icon_body_w / 10);
    const int icon_gap = 6;
    const int icon_total_w = icon_gap + icon_body_w + icon_nub_w;

    const float max_line_w = static_cast<float>(std::max(120, w - 2 * layout_cfg_.margin_x));
    const float fixed_w =
        fonts_.measure_text(sep_batt, render::FontFamily::Sans, render::FontStyle::Regular, font_px) +
        static_cast<float>(icon_total_w) +
        fonts_.measure_text(suffix_pages, render::FontFamily::Sans, render::FontStyle::Regular, font_px);
    const float max_chapter_w = std::max(40.0f, max_line_w - fixed_w);

    std::string shown_chapter = chapter_name;
    if (fonts_.measure_text(shown_chapter, render::FontFamily::Sans, render::FontStyle::Regular,
                            font_px) > max_chapter_w) {
        const std::string ell = "...";
        while (!shown_chapter.empty()) {
            while (!shown_chapter.empty() &&
                   (static_cast<unsigned char>(shown_chapter.back()) & 0xC0u) == 0x80u) {
                shown_chapter.pop_back();
            }
            if (!shown_chapter.empty()) shown_chapter.pop_back();
            std::string cand = shown_chapter + ell;
            if (fonts_.measure_text(cand, render::FontFamily::Sans, render::FontStyle::Regular,
                                    font_px) <= max_chapter_w) {
                shown_chapter = std::move(cand);
                break;
            }
        }
        if (shown_chapter.empty()) shown_chapter = ell;
    }

    const float total_draw_w =
        fonts_.measure_text(shown_chapter, render::FontFamily::Sans, render::FontStyle::Regular, font_px) +
        fixed_w;
    float cx = std::max(static_cast<float>(layout_cfg_.margin_x),
                        (static_cast<float>(w) - total_draw_w) * 0.5f);
    const auto fm = fonts_.metrics(render::FontFamily::Sans, render::FontStyle::Regular, font_px);
    const float baseline_y =
        static_cast<float>(bar_y) + (static_cast<float>(bar_h) + fm.ascender * 0.72f) * 0.5f;

    cx += canvas.draw_text(cx, baseline_y, shown_chapter + sep_batt, fonts_,
                           render::FontFamily::Sans, render::FontStyle::Regular, font_px, fg);

    // Inline crisp vector battery icon
    const int bx = static_cast<int>(cx) + icon_gap;
    const int by = bar_y + (bar_h - icon_body_h) / 2;
    canvas.draw_rect({bx, by, icon_body_w, icon_body_h}, fg, 2);
    const int nub_h = std::max(6, icon_body_h / 2);
    canvas.fill_rect({bx + icon_body_w, by + (icon_body_h - nub_h) / 2, icon_nub_w, nub_h}, fg);
    const int inner_pad = 3;
    const int max_fill_w = std::max(0, icon_body_w - inner_pad * 2);
    const int fill_w = (max_fill_w * batt + 50) / 100;
    if (fill_w > 0) {
        uint32_t fill_col = charging ? 0x001D6F42u : (batt <= 15 ? 0x00B91C1Cu : fg);
        canvas.fill_rect({bx + inner_pad, by + inner_pad, fill_w,
                          std::max(1, icon_body_h - inner_pad * 2)},
                         fill_col);
    }
    if (charging) {
        // Small lightning bolt diagonal accent inside icon when charging
        int mid_x = bx + icon_body_w / 2;
        int mid_y = by + icon_body_h / 2;
        canvas.draw_line(mid_x + 2, by + 2, mid_x - 3, mid_y, bg, 2);
        canvas.draw_line(mid_x - 3, mid_y, mid_x + 2, mid_y, bg, 2);
        canvas.draw_line(mid_x + 2, mid_y, mid_x - 2, by + icon_body_h - 3, bg, 2);
    }

    cx = static_cast<float>(bx + icon_body_w + icon_nub_w);
    canvas.draw_text(cx, baseline_y, suffix_pages, fonts_,
                     render::FontFamily::Sans, render::FontStyle::Regular, font_px, fg);
}

void App::render_reader(bool flush_display) {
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

    if (!flush_display) return;

    render::Canvas c(fb, display_.width(), display_.height());
    draw_reader_status_bar(c);
    draw_toast(c);
    hal::RefreshMode mode = hal::RefreshMode::StandardText;
    if (last_rendered_view_ != AppView::Reader) {
        mode = hal::RefreshMode::FullCleanup;
    } else if (doc_ && doc_->is_fixed_layout() && render::buffer_has_color(fb, n)) {
        mode = hal::RefreshMode::Color;
    }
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

    hal::Rect settings_btn{w - 270, 48, 190, 74};
    c.draw_rect(settings_btn, 0x00222222u, 2);
    c.draw_text(static_cast<float>(settings_btn.x + 28), static_cast<float>(settings_btn.y + 49),
                "Settings", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                0x00141414u);

    if (!current_category_.empty()) {
        hal::Rect folders_btn{w - 480, 48, 190, 74};
        c.draw_rect(folders_btn, 0x00222222u, 2);
        c.draw_text(static_cast<float>(folders_btn.x + 34), static_cast<float>(folders_btn.y + 49),
                    "Folders", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                    0x00141414u);
    } else {
        hal::Rect online_btn{w - 480, 48, 190, 74};
        c.draw_rect(online_btn, 0x001B4F9Cu, 2);
        c.draw_text(static_cast<float>(online_btn.x + 42), static_cast<float>(online_btn.y + 49),
                    "Online", fonts_, render::FontFamily::Sans, render::FontStyle::Regular, 34,
                    0x001B4F9Cu);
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
            std::string badge;
            uint32_t badge_col = 0x00666666u;
            if (b.finished) {
                badge = "Finished  [" + b.format + "]";
                badge_col = 0x001D6F42u;
            } else if (b.percent_finished >= 0.01f) {
                int pct = static_cast<int>(std::lround(b.percent_finished * 100.0f));
                badge = std::to_string(pct) + "%  [" + b.format + "]";
                badge_col = 0x001B4F9Cu;
            } else {
                badge = "[" + b.format + "]";
            }
            float bw = fonts_.measure_text(badge, render::FontFamily::Mono,
                                           render::FontStyle::Regular, 26);
            c.draw_text(static_cast<float>(w - 80) - bw, static_cast<float>(y + 50), badge,
                        fonts_, render::FontFamily::Mono, render::FontStyle::Regular, 26,
                        badge_col);
            c.draw_hline(80, y + 112, w - 160, 0x00CCCCCCu, 1);
            y += 128;
        }
    }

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
    last_library_page_ = library_page_;
}

void App::render_settings() {
    const int w = display_.width();
    const int h = display_.height();

    if (settings_view_->overlay_mode() && doc_) {
        render_reader(false);
    } else {
        render::Canvas bg(display_.framebuffer(), w, h);
        bg.fill(0x00FFFFFFu);
    }

    render::Canvas c(display_.framebuffer(), w, h);
    settings_view_->render(c, w, h);
    draw_toast(c);

    const SettingsRoute route = settings_view_->current_route();
    const int page = settings_view_->current_page();
    const bool kb_open = settings_view_->keyboard_open();
    const bool ov = settings_view_->overlay_mode();
    const bool full = (last_rendered_view_ != AppView::Settings ||
                       last_settings_route_ != route ||
                       last_settings_page_ != page ||
                       last_settings_keyboard_open_ != kb_open ||
                       last_settings_overlay_ != ov);
    const hal::RefreshMode mode = full ? hal::RefreshMode::FullCleanup
                                       : hal::RefreshMode::StandardText;
    display_.flush_full(mode);
    last_rendered_view_ = AppView::Settings;
    last_settings_route_ = route;
    last_settings_page_ = page;
    last_settings_keyboard_open_ = kb_open;
    last_settings_overlay_ = ov;
}

void App::render_toc() {
    toc_hits_.clear();
    Palette pal;
    const int w = display_.width();
    const int h = display_.height();
    const float s = ui_scale(w, h);
    render::Canvas c(display_.framebuffer(), w, h);
    c.fill(pal.paper);

    int hdr_h = scaled_px(s, 112);
    c.draw_text(static_cast<float>(scaled_px(s, 40)), static_cast<float>(scaled_px(s, 72)),
                "Table of Contents", fonts_, render::FontFamily::Serif,
                render::FontStyle::Bold, scaled_px(s, 44), pal.ink);
    int bw = scaled_px(s, 170);
    draw_button(c, fonts_, pal, toc_hits_, {w - scaled_px(s, 40) - bw, scaled_px(s, 22), bw, scaled_px(s, 68)},
                "Close", ButtonStyle::Outline, scaled_px(s, 26),
                [this]() { set_view(doc_ ? AppView::Reader : AppView::Library); }, "toc_close");
    c.draw_hline(0, hdr_h - 2, w, pal.ink, 2);

    std::size_t ch_count = doc_ ? doc_->chapter_count() : 0;
    int pag_h = scaled_px(s, 94);
    int pad_x = scaled_px(s, 36);
    int inner_w = w - pad_x * 2;
    int card_h = scaled_px(s, 108);
    int gap = scaled_px(s, 16);
    int avail_h = h - hdr_h - pag_h - scaled_px(s, 36);
    int per_page = std::max(1, avail_h / (card_h + gap));
    int total_pages = std::max(1, (static_cast<int>(ch_count) + per_page - 1) / per_page);
    toc_page_ = std::clamp(toc_page_, 0, total_pages - 1);

    int y = hdr_h + scaled_px(s, 20);
    int start = toc_page_ * per_page;
    int end = std::min(static_cast<int>(ch_count), start + per_page);
    for (int i = start; i < end; ++i) {
        std::string title = doc_->chapter(static_cast<std::size_t>(i)).title;
        if (title.empty()) title = "Chapter " + std::to_string(i + 1);
        bool active = (static_cast<std::size_t>(i) == chapter_idx_);
        draw_menu_card(c, fonts_, pal, toc_hits_, {pad_x, y, inner_w, card_h},
                       {title, "", active ? "Current" : "", pal.success, false, active, false,
                        IconKind::Bookmark, active, "toc_ch_" + std::to_string(i)},
                       s, [this, i]() {
                           chapter_idx_ = static_cast<std::size_t>(i);
                           page_idx_ = 0;
                           repaginate_current_chapter();
                           save_current_book_state();
                           set_view(AppView::Reader);
                       });
        y += card_h + gap;
    }

    draw_pagination_bar(c, fonts_, pal, toc_hits_, {0, h - pag_h, w, pag_h},
                        toc_page_, total_pages, scaled_px(s, 25),
                        [this]() { if (toc_page_ > 0) --toc_page_; },
                        [this, total_pages]() { if (toc_page_ + 1 < total_pages) ++toc_page_; },
                        "toc_page");

    draw_toast(c);
    const bool full = (last_rendered_view_ != AppView::Toc || last_toc_page_ != toc_page_);
    display_.flush_full(full ? hal::RefreshMode::FullCleanup : hal::RefreshMode::StandardText);
    last_rendered_view_ = AppView::Toc;
    last_toc_page_ = toc_page_;
}

void App::render_online_books() {
    const int w = display_.width();
    const int h = display_.height();
    render::Canvas c(display_.framebuffer(), w, h);
    online_books_view_->render(c, w, h);
    draw_toast(c);

    const OnlineTab tab = online_books_view_->active_tab();
    const OnlineSubView sv = online_books_view_->sub_view();
    const int pg = online_books_view_->current_page();
    const bool kb = online_books_view_->keyboard_open();
    const bool full = (last_rendered_view_ != AppView::OnlineBooks ||
                       last_online_tab_ != tab ||
                       last_online_sub_view_ != sv ||
                       last_online_page_ != pg ||
                       last_online_keyboard_open_ != kb);
    display_.flush_full(full ? hal::RefreshMode::FullCleanup : hal::RefreshMode::StandardText);
    last_rendered_view_ = AppView::OnlineBooks;
    last_online_tab_ = tab;
    last_online_sub_view_ = sv;
    last_online_page_ = pg;
    last_online_keyboard_open_ = kb;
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
    c.draw_text(80, 620, "Tap anywhere on screen to exit USB Mass Storage.", fonts_,
                render::FontFamily::Sans, render::FontStyle::Regular, 28, 0x001B4F9Cu);
    display_.flush_full(hal::RefreshMode::FullCleanup);
    last_rendered_view_ = AppView::Usbms;
}

void App::render() {
    switch (view_) {
        case AppView::Reader:   render_reader(); break;
        case AppView::Library:  render_library(); break;
        case AppView::Settings:    render_settings(); break;
        case AppView::OnlineBooks: render_online_books(); break;
        case AppView::Opds:        render_opds(); break;
        case AppView::Toc:      render_toc(); break;
        case AppView::Usbms:    render_usbms(); break;
    }
}

int App::compute_next_poll_timeout_ms(uint64_t now_ms) const {
    int timeout = -1;  // Infinite sleep by default so CPU can enter deep sleep.
    auto clamp_min = [&](int candidate) {
        if (candidate < 0) candidate = 0;
        if (timeout < 0 || candidate < timeout) timeout = candidate;
    };

    if (gestures_.has_active_timer()) {
        uint64_t deadline = gestures_.next_timer_deadline_ms();
        int rem = (deadline > now_ms) ? static_cast<int>(std::min<uint64_t>(deadline - now_ms, 60000ULL)) : 0;
        clamp_min(std::max(10, rem));
    }
    if (!toast_text_.empty() && toast_until_ms_ > 0) {
        int rem = (toast_until_ms_ > now_ms)
                      ? static_cast<int>(std::min<uint64_t>(toast_until_ms_ - now_ms, 60000ULL))
                      : 0;
        clamp_min(rem);
    }
    if (power_wifi_.wifi_state() != hal::WifiState::Off && power_wifi_.wifi_refcount() == 0) {
        // Wake periodically only while an unheld Wi-Fi idle countdown is active.
        clamp_min(std::max(100, std::min(power_wifi_.idle_timeout_sec() * 1000, 10000)));
    }
    return timeout;
}

void App::tick(uint64_t now_ms) {
    last_now_ms_ = now_ms;
    hal::UiAction t = gestures_.check_timers(now_ms);
    if (t.type == hal::UiActionType::PowerOff) {
        trigger_power_off();
        return;
    }
    if (!toast_text_.empty() && toast_until_ms_ > 0 && now_ms >= toast_until_ms_) {
        toast_text_.clear();
        if (!sleeping_ && view_ == AppView::Reader) {
            render_reader();
        }
    }
    power_wifi_.tick(now_ms);
}

int App::run() {
    render();
    hal::InputEvent ev;
    while (running_ && !(stop_flag_ && *stop_flag_) &&
           !power_wifi_.should_exit_to_nickel() &&
           !power_wifi_.should_reboot() && !power_wifi_.should_power_off()) {
        int timeout_ms = compute_next_poll_timeout_ms(monotonic_ms());
        if (input_.poll_event(ev, timeout_ms)) {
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
