#pragma once

#include "doc/document.hpp"
#include "layout/hyphenator.hpp"
#include "render/canvas.hpp"
#include "render/font_manager.hpp"

#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace tome::layout {

struct LayoutConfig {
    int viewport_w = 1264;
    int viewport_h = 1680;
    int margin_x = 80;
    int margin_top = 96;
    int margin_bottom = 96;
    render::FontFamily body_font = render::FontFamily::Serif;
    std::string font_name;  // Custom family name (e.g. "KF Libron"); empty uses body_font enum
    float font_size_pt = 12.0f;
    int dpi = 300;
    float line_height = 1.42f;
    float para_spacing_em = 0.55f;
    bool justify = true;
    bool hyphenate = true;

    std::string hash_string() const;
    int content_width() const { return viewport_w - 2 * margin_x; }
    int content_height() const { return viewport_h - margin_top - margin_bottom; }
};

struct PlacedSpan {
    std::string text;
    render::FontFamily family = render::FontFamily::Serif;
    std::string family_name;
    render::FontStyle style = render::FontStyle::Regular;
    int size_px = 24;
    float x = 0.0f;
    float width = 0.0f;
    bool ends_with_hyphen = false;
};

struct RenderedLine {
    std::vector<PlacedSpan> spans;
    float baseline_y = 0.0f;
    float line_height = 0.0f;
    float extra_space_px = 0.0f;
    bool is_hr = false;
    bool is_code_bg = false;
    bool is_quote_bar = false;
    float block_left_x = 0.0f;
    float block_right_x = 0.0f;
};

struct PageLayout {
    std::vector<RenderedLine> lines;
};

struct ChapterLayout {
    std::vector<PageLayout> pages;
    // Serializable page-start indices (used by SQLite pagination cache).
    std::vector<uint32_t> page_line_starts;
    std::size_t total_lines = 0;

    std::vector<uint8_t> serialize_index() const;
    static bool deserialize_index(const std::vector<uint8_t>& blob,
                                  std::vector<uint32_t>& out_starts,
                                  std::size_t& out_total_lines);
};

class Paginator {
public:
    explicit Paginator(render::FontManager& fonts);

    ChapterLayout layout_chapter(const doc::Chapter& chapter, const LayoutConfig& cfg) const;

    static void render_page(const PageLayout& page, render::Canvas& canvas,
                            render::FontManager& fonts, const LayoutConfig& cfg,
                            const std::string& header_title,
                            std::size_t page_idx, std::size_t total_pages,
                            uint32_t bg_color = 0x00FFFFFFu,
                            uint32_t fg_color = 0x00141414u,
                            uint32_t muted_color = 0x00666666u,
                            bool draw_footer = true);

private:
    struct LayoutItem {
        std::string text;
        render::FontFamily family = render::FontFamily::Serif;
        std::string family_name;
        render::FontStyle style = render::FontStyle::Regular;
        int size_px = 24;
        float width = 0.0f;
        bool is_space = false;
        bool is_hyphen_break = false;
        float penalty = 0.0f;
        bool flagged = false;
    };

    std::vector<RenderedLine> layout_paragraph_knuth_plass(const doc::Block& blk,
                                                           const LayoutConfig& cfg,
                                                           float left_x,
                                                           float max_width,
                                                           int base_px,
                                                           float line_h,
                                                           bool justify) const;
    std::vector<RenderedLine> layout_code_block(const doc::Block& blk,
                                                const LayoutConfig& cfg,
                                                float left_x,
                                                float max_width,
                                                int code_px,
                                                float line_h) const;

    render::FontManager& fonts_;
    Hyphenator hyphenator_;
};

// Bounded LRU cache of pre-rendered 32-bit XRGB8888 page buffers (default 3 pages: prev/cur/next).
class PageRenderCache {
public:
    struct Key {
        std::size_t chapter_idx = 0;
        std::size_t page_idx = 0;
        std::string layout_hash;

        bool operator==(const Key& o) const {
            return chapter_idx == o.chapter_idx && page_idx == o.page_idx &&
                   layout_hash == o.layout_hash;
        }
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const {
            std::size_t h = std::hash<std::size_t>{}(k.chapter_idx);
            h ^= std::hash<std::size_t>{}(k.page_idx) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<std::string>{}(k.layout_hash) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };

    explicit PageRenderCache(std::size_t capacity = 3);

    const std::vector<uint32_t>* get(const Key& key);
    void put(const Key& key, std::vector<uint32_t> pixels);
    void clear();
    std::size_t size() const { return list_.size(); }

private:
    struct Node {
        Key key;
        std::vector<uint32_t> pixels;
    };
    std::size_t capacity_;
    std::list<Node> list_;
    std::unordered_map<Key, std::list<Node>::iterator, KeyHash> map_;
};

}  // namespace tome::layout
