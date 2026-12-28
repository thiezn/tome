#include "ui/online_books_view.hpp"

#include <algorithm>
#include <sstream>

namespace tome::ui {
namespace {

std::vector<std::string> split_words(const std::string& s) {
    std::vector<std::string> words;
    std::istringstream iss(s);
    std::string w;
    while (iss >> w) words.push_back(std::move(w));
    return words;
}

std::string format_book_meta(const net::ApiBook& b) {
    std::string out = b.author.empty() ? "Unknown Author" : b.author;
    if (!b.year.empty() && b.year != "0" && b.year != "N/A") {
        out += "  ·  " + b.year;
    }
    if (!b.language.empty() && b.language != "N/A") {
        out += "  ·  " + b.language;
    }
    if (!b.filesize_str.empty() && b.filesize_str != "N/A") {
        out += "  ·  " + b.filesize_str;
    }
    return out;
}

std::string format_book_badge(const net::ApiBook& b) {
    if (b.content_type == "article") {
        return b.extension.empty() ? "ARTICLE" : ("ART · " + b.extension);
    }
    return b.extension.empty() ? "BOOK" : b.extension;
}

}  // namespace

OnlineBooksView::OnlineBooksView(net::BooksApiClient& api, render::FontManager& fonts)
    : api_(api), fonts_(fonts) {}

void OnlineBooksView::busy_begin(const std::string& msg) {
    if (cbs_.on_busy_begin) cbs_.on_busy_begin(msg);
}

void OnlineBooksView::busy_end() {
    if (cbs_.on_busy_end) cbs_.on_busy_end();
}

void OnlineBooksView::toast(const std::string& msg) {
    if (cbs_.on_toast) cbs_.on_toast(msg);
}

void OnlineBooksView::open(OnlineTab tab, bool auto_fetch) {
    tab_ = tab;
    sub_view_ = OnlineSubView::List;
    page_ = 0;
    api_page_ = 1;
    keyboard_.close();
    if (auto_fetch) {
        refresh_current();
    }
}

void OnlineBooksView::switch_tab(OnlineTab tab, bool auto_fetch) {
    tab_ = tab;
    sub_view_ = OnlineSubView::List;
    page_ = 0;
    api_page_ = 1;
    error_text_.clear();
    status_banner_title_.clear();
    if (auto_fetch) {
        refresh_current();
    }
}

void OnlineBooksView::run_search(const std::string& query, int page) {
    search_query_ = query;
    tab_ = OnlineTab::Search;
    sub_view_ = OnlineSubView::List;
    page_ = 0;
    api_page_ = std::max(1, page);
    error_text_.clear();
    status_banner_title_.clear();

    if (api_.base_url().empty()) {
        books_.clear();
        error_text_ = "No API domain configured. Tap API Setup to add one.";
        has_loaded_ = true;
        return;
    }

    busy_begin("Searching Online Library...");
    net::SearchParams sp;
    sp.query = search_query_;
    sp.page = api_page_;
    sp.limit = net::kDefaultSearchLimit;
    sp.content_type = content_type_;
    sp.order = sort_order_;
    if (!format_filter_.empty() && content_type_ != "article") {
        sp.extensions.push_back(format_filter_);
    }
    auto res = api_.search(sp);
    busy_end();

    has_loaded_ = true;
    if (!res.ok) {
        books_.clear();
        api_has_more_ = false;
        error_text_ = res.error;
        return;
    }
    books_ = std::move(res.books);
    api_has_more_ = res.has_more;
    if (res.total_count >= 0) {
        status_banner_title_ = std::to_string(res.total_count) + " results for \"" + query + "\"";
    } else {
        status_banner_title_ = std::to_string(books_.size()) + " results for \"" + query + "\"";
    }
}

void OnlineBooksView::refresh_current() {
    error_text_.clear();
    status_banner_title_.clear();

    if (api_.base_url().empty()) {
        books_.clear();
        booklists_.clear();
        error_text_ = "No API domain configured. Tap API Setup to configure.";
        has_loaded_ = true;
        return;
    }

    if (sub_view_ == OnlineSubView::BooklistDetail && active_booklist_.id > 0) {
        open_booklist(active_booklist_);
        return;
    }

    if (tab_ == OnlineTab::Search) {
        run_search(search_query_, api_page_);
        return;
    }

    busy_begin("Loading Online Library...");
    has_loaded_ = true;

    if (tab_ == OnlineTab::Popular) {
        std::vector<std::string> exts;
        if (!format_filter_.empty()) exts.push_back(format_filter_);
        auto res = api_.get_most_popular({}, exts, api_page_);
        busy_end();
        if (!res.ok) {
            books_.clear();
            api_has_more_ = false;
            error_text_ = res.error;
            return;
        }
        books_ = std::move(res.books);
        api_has_more_ = res.has_more;
        if (res.filters_ignored) {
            status_banner_title_ = "Showing unfiltered popular list (search unavailable)";
        }
    } else if (tab_ == OnlineTab::Recommended) {
        auto res = api_.get_recommended();
        busy_end();
        if (!res.ok) {
            books_.clear();
            error_text_ = res.error;
            return;
        }
        books_ = std::move(res.books);
        api_has_more_ = false;
    } else if (tab_ == OnlineTab::Favorites) {
        auto res = api_.get_favorite_books(api_page_);
        busy_end();
        if (!res.ok) {
            books_.clear();
            api_has_more_ = false;
            error_text_ = res.error;
            return;
        }
        books_ = std::move(res.books);
        api_has_more_ = res.has_more;
    } else if (tab_ == OnlineTab::Booklists) {
        auto res = api_.get_booklists();
        busy_end();
        if (!res.ok) {
            booklists_.clear();
            error_text_ = res.error;
            return;
        }
        booklists_ = std::move(res.booklists);
    } else if (tab_ == OnlineTab::History) {
        auto res = api_.get_downloaded_books(api_page_);
        busy_end();
        if (!res.ok) {
            books_.clear();
            api_has_more_ = false;
            error_text_ = res.error;
            return;
        }
        books_ = std::move(res.books);
        api_has_more_ = res.has_more;
    }
}

void OnlineBooksView::open_booklist(const net::ApiBooklist& list) {
    active_booklist_ = list;
    sub_view_ = OnlineSubView::BooklistDetail;
    page_ = 0;
    api_page_ = 1;
    error_text_.clear();

    busy_begin("Loading booklist...");
    auto res = api_.get_booklist_books(list.id, api_page_);
    busy_end();

    if (!res.ok) {
        books_.clear();
        api_has_more_ = false;
        error_text_ = res.error;
        return;
    }
    books_ = std::move(res.books);
    api_has_more_ = res.has_more;
}

void OnlineBooksView::open_book_detail(const net::ApiBook& stub, bool fetch_details) {
    prev_sub_view_ = sub_view_;
    selected_book_ = stub;
    selected_is_favorited_ = (tab_ == OnlineTab::Favorites);
    sub_view_ = OnlineSubView::BookDetail;
    error_text_.clear();

    if (fetch_details && !stub.id.empty() && !stub.hash.empty() &&
        (stub.description.empty() || stub.needs_detail_fetch)) {
        busy_begin("Loading book details...");
        auto res = api_.get_book_details(stub.id, stub.hash);
        busy_end();
        if (res.ok) {
            selected_book_ = std::move(res.book);
        }
    }
}

void OnlineBooksView::download_selected_book(bool open_after) {
    if (selected_book_.id.empty() || selected_book_.hash.empty()) {
        toast("Missing book identifiers");
        return;
    }
    std::string dest_dir = cbs_.get_download_dir ? cbs_.get_download_dir() : "./Downloads";
    busy_begin("Downloading book...");
    auto res = api_.download_book(selected_book_, dest_dir);
    busy_end();

    if (!res.ok) {
        error_text_ = res.error;
        toast(res.limit_reached ? "Download limit reached" : "Download failed");
        return;
    }
    toast("Downloaded to Library");
    if (cbs_.on_book_downloaded) {
        cbs_.on_book_downloaded(res.saved_path, open_after);
    }
}

void OnlineBooksView::toggle_favorite_selected() {
    if (selected_book_.id.empty()) return;
    busy_begin(selected_is_favorited_ ? "Removing favorite..." : "Saving favorite...");
    auto res = selected_is_favorited_
                   ? api_.unfavorite_book(selected_book_.id)
                   : api_.favorite_book(selected_book_.id);
    busy_end();
    if (!res.ok) {
        toast(res.error.empty() ? "Favorite update failed" : res.error);
        return;
    }
    selected_is_favorited_ = !selected_is_favorited_;
    toast(selected_is_favorited_ ? "Added to Favorites" : "Removed from Favorites");
}

void OnlineBooksView::load_similar_for_selected() {
    if (selected_book_.id.empty() || selected_book_.hash.empty()) return;
    busy_begin("Finding similar books...");
    auto res = api_.get_similar_books(selected_book_.id, selected_book_.hash);
    busy_end();
    if (!res.ok) {
        toast(res.error.empty() ? "Failed to load similar books" : res.error);
        return;
    }
    books_ = std::move(res.books);
    tab_ = OnlineTab::Search;
    sub_view_ = OnlineSubView::List;
    page_ = 0;
    api_has_more_ = false;
    status_banner_title_ = "Similar to \"" + selected_book_.title + "\"";
    error_text_.clear();
}

std::vector<std::string> OnlineBooksView::wrap_text(const std::string& text, float max_w,
                                                    float font_px, std::size_t max_lines) const {
    std::vector<std::string> lines;
    auto words = split_words(text);
    if (words.empty()) return lines;
    std::string cur;
    for (const auto& w : words) {
        std::string cand = cur.empty() ? w : (cur + " " + w);
        if (fonts_.measure_text(cand, render::FontFamily::Sans, render::FontStyle::Regular, font_px) <= max_w) {
            cur = std::move(cand);
        } else {
            if (!cur.empty()) {
                lines.push_back(std::move(cur));
                if (lines.size() >= max_lines) {
                    if (lines.back().size() > 3) {
                        lines.back().resize(lines.back().size() - 3);
                        lines.back() += "...";
                    }
                    return lines;
                }
            }
            cur = w;
        }
    }
    if (!cur.empty() && lines.size() < max_lines) {
        lines.push_back(std::move(cur));
    }
    return lines;
}

void OnlineBooksView::render(render::Canvas& c, int screen_w, int screen_h) {
    hits_.clear();
    const float s = ui_scale(screen_w, screen_h);
    c.fill(pal_.paper);

    int top_h = scaled_px(s, 108);
    render_top_bar(c, {0, 0, screen_w, top_h}, s);

    hal::Rect body{0, top_h, screen_w, screen_h - top_h};
    switch (sub_view_) {
        case OnlineSubView::List:           render_list_view(c, body, s); break;
        case OnlineSubView::BooklistDetail: render_booklist_detail(c, body, s); break;
        case OnlineSubView::BookDetail:     render_book_detail(c, body, s); break;
    }

    if (keyboard_.open) {
        draw_keyboard_modal(c, fonts_, pal_, hits_, {0, 0, screen_w, screen_h}, keyboard_, s);
    }
}

void OnlineBooksView::render_top_bar(render::Canvas& c, const hal::Rect& bar, float scale) {
    c.fill_rect(bar, pal_.paper);
    c.draw_hline(bar.x, bar.y + bar.h - 2, bar.w, pal_.border, 2);

    int pad_x = scaled_px(scale, 28);
    int btn_h = scaled_px(scale, 64);
    int btn_y = bar.y + (bar.h - btn_h) / 2;
    int gap = scaled_px(scale, 12);

    int back_w = scaled_px(scale, 120);
    int setup_w = scaled_px(scale, 150);
    int search_w = scaled_px(scale, 130);

    int rx = bar.x + bar.w - pad_x;
    hal::Rect back_r{rx - back_w, btn_y, back_w, btn_h};
    draw_button(c, fonts_, pal_, hits_, back_r, "Back", ButtonStyle::Outline,
                scaled_px(scale, 22), [this]() {
                    if (sub_view_ == OnlineSubView::BookDetail) {
                        sub_view_ = prev_sub_view_;
                    } else if (sub_view_ == OnlineSubView::BooklistDetail) {
                        sub_view_ = OnlineSubView::List;
                        page_ = 0;
                    } else if (cbs_.on_back) {
                        cbs_.on_back();
                    }
                }, "online_back");
    rx = back_r.x - gap;

    hal::Rect setup_r{rx - setup_w, btn_y, setup_w, btn_h};
    draw_button(c, fonts_, pal_, hits_, setup_r, "API Setup", ButtonStyle::Outline,
                scaled_px(scale, 22), [this]() {
                    if (cbs_.on_open_api_settings) cbs_.on_open_api_settings();
                }, "online_setup");
    rx = setup_r.x - gap;

    hal::Rect search_r{rx - search_w, btn_y, search_w, btn_h};
    draw_button(c, fonts_, pal_, hits_, search_r, "Search", ButtonStyle::Accent,
                scaled_px(scale, 22), [this]() {
                    keyboard_.show("Search Books or Articles", search_query_, false,
                                   [this](const std::string& q) {
                                       run_search(q, 1);
                                   });
                }, "online_search");

    std::string heading = "Online Library";
    if (sub_view_ == OnlineSubView::BookDetail) heading = "Book Details";
    else if (sub_view_ == OnlineSubView::BooklistDetail) heading = active_booklist_.name;

    int title_px = scaled_px(scale, 36);
    float max_tw = static_cast<float>(std::max(80, search_r.x - pad_x - gap));
    while (heading.size() > 4 &&
           fonts_.measure_text(heading, render::FontFamily::Serif, render::FontStyle::Bold,
                               static_cast<float>(title_px)) > max_tw) {
        heading.resize(heading.size() - 4);
        heading += "...";
    }
    c.draw_text(static_cast<float>(bar.x + pad_x),
                static_cast<float>(bar.y + (bar.h + title_px * 3 / 4) / 2),
                heading, fonts_, render::FontFamily::Serif, render::FontStyle::Bold,
                static_cast<float>(title_px), pal_.ink);
}

void OnlineBooksView::render_list_view(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pad_x = scaled_px(scale, 28);
    const int inner_w = body.w - pad_x * 2;
    const int pag_h = scaled_px(scale, 90);
    const int gap = scaled_px(scale, 12);
    int y = body.y + scaled_px(scale, 16);

    // Tab segmented control
    int tab_h = scaled_px(scale, 62);
    std::vector<std::string> tabs = {"Popular", "Recs", "Saved", "Lists", "History"};
    int sel_tab = (tab_ == OnlineTab::Search) ? -1 : static_cast<int>(tab_);
    draw_segmented_control(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, tab_h},
                           tabs, sel_tab, scaled_px(scale, 21),
                           [this](int idx) {
                               switch_tab(static_cast<OnlineTab>(idx), true);
                           }, "online_tab", pal_.ink);
    y += tab_h + gap;

    // Filter chips: [Books] [Articles] | [All] [EPUB] [PDF] [TXT]
    int chip_h = scaled_px(scale, 52);
    int type_w = inner_w * 34 / 100;
    int fmt_w = inner_w - type_w - gap;
    int ct_idx = (content_type_ == "article") ? 1 : 0;
    draw_chip_bar(c, fonts_, pal_, hits_, {body.x + pad_x, y, type_w, chip_h},
                  {"Books", "Articles"}, ct_idx, scaled_px(scale, 20),
                  [this](int idx) {
                      content_type_ = (idx == 1) ? "article" : "";
                      if (tab_ == OnlineTab::Search && !search_query_.empty()) {
                          run_search(search_query_, 1);
                      }
                  }, "online_ct");

    std::vector<std::string> fmts = {"All", "EPUB", "PDF", "TXT"};
    int fmt_idx = 0;
    for (std::size_t i = 0; i < fmts.size(); ++i) {
        if (i == 0 && format_filter_.empty()) fmt_idx = 0;
        else if (format_filter_ == fmts[i]) fmt_idx = static_cast<int>(i);
    }
    draw_chip_bar(c, fonts_, pal_, hits_, {body.x + pad_x + type_w + gap, y, fmt_w, chip_h},
                  fmts, fmt_idx, scaled_px(scale, 20),
                  [this, fmts](int idx) {
                      format_filter_ = (idx == 0) ? "" : fmts[static_cast<std::size_t>(idx)];
                      if (tab_ == OnlineTab::Search && !search_query_.empty()) {
                          run_search(search_query_, 1);
                      } else if (tab_ == OnlineTab::Popular) {
                          refresh_current();
                      }
                  }, "online_fmt");
    y += chip_h + gap;

    // Optional error or info banner
    if (!error_text_.empty()) {
        int bh = scaled_px(scale, 96);
        draw_status_banner(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, bh},
                           pal_.danger, "Connection Error", error_text_, scale,
                           "Retry", [this]() { refresh_current(); }, "online_retry");
        y += bh + gap;
    } else if (!status_banner_title_.empty()) {
        int bh = scaled_px(scale, 64);
        draw_status_banner(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, bh},
                           pal_.accent, status_banner_title_, "", scale);
        y += bh + gap;
    }

    int card_h = scaled_px(scale, 108);
    int avail_h = (body.y + body.h - pag_h - scaled_px(scale, 10)) - y;
    int per_page = std::max(1, avail_h / (card_h + gap));

    if (tab_ == OnlineTab::Booklists) {
        int total = static_cast<int>(booklists_.size());
        if (total == 0 && error_text_.empty()) {
            int bh = scaled_px(scale, 96);
            std::string sub = has_loaded_ ? "No booklists found on this account."
                                          : "Tap Refresh to load your booklists.";
            draw_status_banner(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, bh},
                               pal_.muted, "Booklists", sub, scale,
                               "Refresh", [this]() { refresh_current(); }, "online_refresh");
        }
        int total_pages = std::max(1, (total + per_page - 1) / per_page);
        page_ = std::clamp(page_, 0, total_pages - 1);
        int start = page_ * per_page;
        int end = std::min(total, start + per_page);
        for (int i = start; i < end; ++i) {
            const auto& bl = booklists_[static_cast<std::size_t>(i)];
            std::string badge = std::to_string(bl.count) + (bl.count == 1 ? " book" : " books");
            draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                           {bl.name, "Personal booklist", badge, pal_.accent, true, false, false,
                            IconKind::Book, true, "online_bl_" + std::to_string(i)}, scale,
                           [this, bl]() { open_booklist(bl); });
            y += card_h + gap;
        }
        draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                            page_, total_pages, scaled_px(scale, 24),
                            [this]() { if (page_ > 0) --page_; },
                            [this, total_pages]() { if (page_ + 1 < total_pages) ++page_; },
                            "online_page");
        return;
    }

    int total = static_cast<int>(books_.size());
    if (total == 0 && error_text_.empty()) {
        int bh = scaled_px(scale, 96);
        std::string title = has_loaded_ ? "No Results" : "Ready to Browse";
        std::string sub = has_loaded_
                              ? "Try a different search query or filter."
                              : "Tap Refresh to fetch from " +
                                    (api_.base_url().empty() ? "API" : net::BooksApiClient::extract_host(api_.base_url()));
        draw_status_banner(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, bh},
                           pal_.accent, title, sub, scale,
                           "Refresh", [this]() { refresh_current(); }, "online_refresh");
    }

    int total_pages = std::max(1, (total + per_page - 1) / per_page);
    page_ = std::clamp(page_, 0, total_pages - 1);
    int start = page_ * per_page;
    int end = std::min(total, start + per_page);
    for (int i = start; i < end; ++i) {
        const auto& b = books_[static_cast<std::size_t>(i)];
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {b.title, format_book_meta(b), format_book_badge(b),
                        (b.content_type == "article") ? pal_.info : pal_.accent,
                        true, false, false, IconKind::Book, true, "online_book_" + std::to_string(i)},
                       scale, [this, b]() { open_book_detail(b, true); });
        y += card_h + gap;
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page_, total_pages, scaled_px(scale, 24),
                        [this]() { if (page_ > 0) --page_; },
                        [this, total_pages]() {
                            if (page_ + 1 < total_pages) {
                                ++page_;
                            } else if (api_has_more_) {
                                ++api_page_;
                                page_ = 0;
                                refresh_current();
                            }
                        },
                        "online_page");
}

void OnlineBooksView::render_booklist_detail(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pad_x = scaled_px(scale, 28);
    const int inner_w = body.w - pad_x * 2;
    const int pag_h = scaled_px(scale, 90);
    const int gap = scaled_px(scale, 12);
    int y = body.y + scaled_px(scale, 18);

    if (!error_text_.empty()) {
        int bh = scaled_px(scale, 96);
        draw_status_banner(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, bh},
                           pal_.danger, "Error Loading Booklist", error_text_, scale,
                           "Retry", [this]() { open_booklist(active_booklist_); }, "online_bl_retry");
        y += bh + gap;
    }

    int card_h = scaled_px(scale, 108);
    int avail_h = (body.y + body.h - pag_h - scaled_px(scale, 10)) - y;
    int per_page = std::max(1, avail_h / (card_h + gap));
    int total = static_cast<int>(books_.size());
    int total_pages = std::max(1, (total + per_page - 1) / per_page);
    page_ = std::clamp(page_, 0, total_pages - 1);

    int start = page_ * per_page;
    int end = std::min(total, start + per_page);
    for (int i = start; i < end; ++i) {
        const auto& b = books_[static_cast<std::size_t>(i)];
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {b.title, format_book_meta(b), format_book_badge(b),
                        pal_.accent, true, false, false, IconKind::Book, true,
                        "online_blbook_" + std::to_string(i)}, scale,
                       [this, b]() { open_book_detail(b, true); });
        y += card_h + gap;
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page_, total_pages, scaled_px(scale, 24),
                        [this]() { if (page_ > 0) --page_; },
                        [this, total_pages]() { if (page_ + 1 < total_pages) ++page_; },
                        "online_bl_page");
}

void OnlineBooksView::render_book_detail(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int gap = scaled_px(scale, 16);
    const int btn_h = scaled_px(scale, 72);
    int y = body.y + scaled_px(scale, 28);

    // Title
    int title_px = scaled_px(scale, 36);
    auto title_lines = wrap_text(selected_book_.title.empty() ? "Untitled" : selected_book_.title,
                                 static_cast<float>(inner_w), static_cast<float>(title_px), 2);
    for (const auto& ln : title_lines) {
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + title_px),
                    ln, fonts_, render::FontFamily::Serif, render::FontStyle::Bold,
                    static_cast<float>(title_px), pal_.ink);
        y += title_px + scaled_px(scale, 10);
    }

    // Author
    int author_px = scaled_px(scale, 26);
    std::string author_line = selected_book_.author.empty() ? "Unknown Author" : selected_book_.author;
    c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + author_px),
                author_line, fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                static_cast<float>(author_px), pal_.muted);
    y += author_px + gap + scaled_px(scale, 6);

    // Metadata box
    int meta_h = scaled_px(scale, 128);
    hal::Rect meta_r{body.x + pad_x, y, inner_w, meta_h};
    c.fill_rect(meta_r, pal_.surface);
    c.draw_rect(meta_r, pal_.border_light, 2);

    int mpx = scaled_px(scale, 22);
    std::string row1 = "Format: " + (selected_book_.extension.empty() ? "N/A" : selected_book_.extension) +
                       "   |   Size: " + (selected_book_.filesize_str.empty() ? "N/A" : selected_book_.filesize_str) +
                       "   |   Year: " + (selected_book_.year.empty() ? "N/A" : selected_book_.year);
    std::string row2 = "Language: " + (selected_book_.language.empty() ? "N/A" : selected_book_.language);
    if (!selected_book_.pages.empty()) row2 += "   |   Pages: " + selected_book_.pages;
    if (!selected_book_.publisher.empty()) row2 += "   |   " + selected_book_.publisher;

    c.draw_text(static_cast<float>(meta_r.x + scaled_px(scale, 18)),
                static_cast<float>(meta_r.y + meta_h * 38 / 100 + mpx / 4),
                row1, fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                static_cast<float>(mpx), pal_.ink);
    c.draw_text(static_cast<float>(meta_r.x + scaled_px(scale, 18)),
                static_cast<float>(meta_r.y + meta_h * 74 / 100 + mpx / 4),
                row2, fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                static_cast<float>(mpx), pal_.muted);
    y += meta_h + gap;

    // Action buttons pinned cleanly from bottom
    int btns_total_h = btn_h * 2 + gap + scaled_px(scale, 28);
    int btns_y = body.y + body.h - btns_total_h;
    int half_w = (inner_w - gap) / 2;

    // Description area between meta box and buttons
    int desc_avail_h = btns_y - y - gap;
    int desc_px = scaled_px(scale, 22);
    int line_step = desc_px + scaled_px(scale, 10);
    std::size_t max_desc_lines = static_cast<std::size_t>(std::max(1, desc_avail_h / line_step));
    std::string desc = selected_book_.description.empty()
                           ? "No description available for this title."
                           : selected_book_.description;
    auto desc_lines = wrap_text(desc, static_cast<float>(inner_w), static_cast<float>(desc_px),
                                max_desc_lines);
    for (const auto& ln : desc_lines) {
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + desc_px),
                    ln, fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    static_cast<float>(desc_px), pal_.ink);
        y += line_step;
    }

    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x, btns_y, half_w, btn_h},
                "Download & Open", ButtonStyle::Accent, scaled_px(scale, 23),
                [this]() { download_selected_book(true); }, "detail_dl_open");
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, btns_y, inner_w - half_w - gap, btn_h},
                "Download", ButtonStyle::Solid, scaled_px(scale, 23),
                [this]() { download_selected_book(false); }, "detail_dl");

    int row2_y = btns_y + btn_h + gap;
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x, row2_y, half_w, btn_h},
                selected_is_favorited_ ? "Unfavorite" : "Favorite",
                ButtonStyle::Outline, scaled_px(scale, 23),
                [this]() { toggle_favorite_selected(); }, "detail_fav");
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, row2_y, inner_w - half_w - gap, btn_h},
                "Similar Books", ButtonStyle::Outline, scaled_px(scale, 23),
                [this]() { load_similar_for_selected(); }, "detail_similar");
}

bool OnlineBooksView::handle_tap(int x, int y, int screen_w, int screen_h) {
    (void)screen_w;
    (void)screen_h;
    return hits_.dispatch(x, y);
}

}  // namespace tome::ui
