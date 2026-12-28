#pragma once

#include "net/books_api_client.hpp"
#include "render/canvas.hpp"
#include "render/font_manager.hpp"
#include "ui/components.hpp"

#include <functional>
#include <string>
#include <vector>

namespace tome::ui {

enum class OnlineTab {
    Popular = 0,
    Recommended = 1,
    Favorites = 2,
    Booklists = 3,
    History = 4,
    Search = 5
};

enum class OnlineSubView {
    List,
    BooklistDetail,
    BookDetail
};

struct OnlineBooksCallbacks {
    std::function<void()> on_back;
    std::function<void()> on_open_api_settings;
    std::function<void(const std::string& local_path, bool open_now)> on_book_downloaded;
    std::function<std::string()> get_download_dir;
    std::function<void(const std::string& msg)> on_toast;
    std::function<void(const std::string& msg)> on_busy_begin;
    std::function<void()> on_busy_end;
};

class OnlineBooksView {
public:
    OnlineBooksView(net::BooksApiClient& api, render::FontManager& fonts);

    void set_callbacks(OnlineBooksCallbacks cbs) { cbs_ = std::move(cbs); }

    void open(OnlineTab tab = OnlineTab::Popular, bool auto_fetch = false);
    void switch_tab(OnlineTab tab, bool auto_fetch = true);
    void run_search(const std::string& query, int page = 1);
    void refresh_current();

    void render(render::Canvas& c, int screen_w, int screen_h);
    bool handle_tap(int x, int y, int screen_w, int screen_h);

    // Inspection & state helpers (for tests & E-Ink refresh tracking)
    OnlineTab active_tab() const { return tab_; }
    OnlineSubView sub_view() const { return sub_view_; }
    int current_page() const { return page_; }
    bool keyboard_open() const { return keyboard_.open; }
    const std::string& last_error() const { return error_text_; }
    const std::string& search_query() const { return search_query_; }
    const std::string& content_type() const { return content_type_; }
    const std::string& format_filter() const { return format_filter_; }
    const std::string& sort_order() const { return sort_order_; }
    const std::vector<net::ApiBook>& books() const { return books_; }
    const net::ApiBook& selected_book() const { return selected_book_; }

    const hal::Rect* find_hit_tag(const std::string& tag) const { return hits_.find_tag(tag); }
    const HitRegistry& hit_registry() const { return hits_; }

    void set_content_type(const std::string& ct) { content_type_ = ct; }
    void set_format_filter(const std::string& fmt) { format_filter_ = fmt; }
    void set_sort_order(const std::string& order) { sort_order_ = order; }

private:
    void render_top_bar(render::Canvas& c, const hal::Rect& bar, float scale);
    void render_list_view(render::Canvas& c, const hal::Rect& body, float scale);
    void render_booklist_detail(render::Canvas& c, const hal::Rect& body, float scale);
    void render_book_detail(render::Canvas& c, const hal::Rect& body, float scale);

    void open_book_detail(const net::ApiBook& stub, bool fetch_details = true);
    void open_booklist(const net::ApiBooklist& list);
    void download_selected_book(bool open_after);
    void toggle_favorite_selected();
    void load_similar_for_selected();

    std::vector<std::string> wrap_text(const std::string& text, float max_w, float font_px,
                                       std::size_t max_lines) const;
    void busy_begin(const std::string& msg);
    void busy_end();
    void toast(const std::string& msg);

    net::BooksApiClient& api_;
    render::FontManager& fonts_;
    Palette pal_{};
    HitRegistry hits_{};
    OnlineBooksCallbacks cbs_{};
    KeyboardState keyboard_{};

    OnlineTab tab_ = OnlineTab::Popular;
    OnlineSubView sub_view_ = OnlineSubView::List;
    OnlineSubView prev_sub_view_ = OnlineSubView::List;

    int page_ = 0;  // 0-indexed UI page within loaded items
    int api_page_ = 1;
    bool api_has_more_ = false;
    bool has_loaded_ = false;

    std::string search_query_;
    std::string content_type_;   // "" = books, "article" = articles
    std::string format_filter_;  // "", "EPUB", "PDF", "TXT"
    std::string sort_order_ = "popular";

    std::string status_banner_title_;
    std::string error_text_;

    std::vector<net::ApiBook> books_;
    std::vector<net::ApiBooklist> booklists_;
    net::ApiBooklist active_booklist_{};
    net::ApiBook selected_book_{};
    bool selected_is_favorited_ = false;
};

}  // namespace tome::ui
