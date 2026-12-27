#include "layout/paginator.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>

namespace tome::layout {
namespace {

uint64_t fnv1a(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

render::FontStyle style_from_inline(const doc::InlineStyle& s) {
    if (s.bold && s.italic) return render::FontStyle::BoldItalic;
    if (s.bold) return render::FontStyle::Bold;
    if (s.italic) return render::FontStyle::Italic;
    return render::FontStyle::Regular;
}

render::FontFamily family_from_inline(const doc::InlineStyle& s, render::FontFamily body) {
    return s.mono ? render::FontFamily::Mono : body;
}

void write_u32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

std::string LayoutConfig::hash_string() const {
    std::ostringstream oss;
    oss << viewport_w << 'x' << viewport_h << ':' << margin_x << ':' << margin_top << ':'
        << margin_bottom << ':' << static_cast<int>(body_font) << ':' << font_name << ':'
        << std::lround(font_size_pt * 10.0f) << ':' << dpi << ':'
        << std::lround(line_height * 100.0f) << ':'
        << std::lround(para_spacing_em * 100.0f) << ':'
        << (justify ? 1 : 0) << ':' << (hyphenate ? 1 : 0);
    std::ostringstream hex;
    hex << std::hex << fnv1a(oss.str());
    return hex.str();
}

std::vector<uint8_t> ChapterLayout::serialize_index() const {
    std::vector<uint8_t> out;
    out.reserve(8 + page_line_starts.size() * 4);
    write_u32(out, 0x544F4D45u);  // magic "TOME"
    write_u32(out, static_cast<uint32_t>(total_lines));
    write_u32(out, static_cast<uint32_t>(page_line_starts.size()));
    for (uint32_t s : page_line_starts) {
        write_u32(out, s);
    }
    return out;
}

bool ChapterLayout::deserialize_index(const std::vector<uint8_t>& blob,
                                      std::vector<uint32_t>& out_starts,
                                      std::size_t& out_total_lines) {
    if (blob.size() < 12) return false;
    if (read_u32(blob.data()) != 0x544F4D45u) return false;
    out_total_lines = read_u32(blob.data() + 4);
    uint32_t n = read_u32(blob.data() + 8);
    if (blob.size() != 12u + static_cast<std::size_t>(n) * 4u) return false;
    out_starts.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        out_starts[i] = read_u32(blob.data() + 12 + i * 4);
    }
    return true;
}

Paginator::Paginator(render::FontManager& fonts) : fonts_(fonts) {}

std::vector<RenderedLine> Paginator::layout_code_block(const doc::Block& blk,
                                                       const LayoutConfig& /*cfg*/,
                                                       float left_x,
                                                       float max_width,
                                                       int code_px,
                                                       float line_h) const {
    std::string combined;
    for (const auto& sp : blk.spans) combined += sp.text;

    std::vector<RenderedLine> lines;
    std::size_t pos = 0;
    while (pos <= combined.size()) {
        std::size_t nl = combined.find('\n', pos);
        std::string raw_line = (nl == std::string::npos) ? combined.substr(pos)
                                                         : combined.substr(pos, nl - pos);

        // Wrap long code lines greedily at character/column boundary.
        std::size_t offset = 0;
        if (raw_line.empty()) {
            RenderedLine rl;
            rl.line_height = line_h;
            rl.is_code_bg = true;
            rl.block_left_x = left_x;
            rl.block_right_x = left_x + max_width;
            lines.push_back(std::move(rl));
        } else {
            while (offset < raw_line.size()) {
                std::size_t len = raw_line.size() - offset;
                while (len > 1 &&
                       fonts_.measure_text(raw_line.substr(offset, len), render::FontFamily::Mono,
                                           render::FontStyle::Regular, code_px) > max_width - 24.0f) {
                    --len;
                }
                std::string chunk = raw_line.substr(offset, len);
                float w = fonts_.measure_text(chunk, render::FontFamily::Mono,
                                              render::FontStyle::Regular, code_px);
                RenderedLine rl;
                rl.line_height = line_h;
                rl.is_code_bg = true;
                rl.block_left_x = left_x;
                rl.block_right_x = left_x + max_width;
                rl.spans.push_back({std::move(chunk), render::FontFamily::Mono, "",
                                    render::FontStyle::Regular, code_px, left_x + 12.0f, w, false});
                lines.push_back(std::move(rl));
                offset += len;
            }
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return lines;
}

std::vector<RenderedLine> Paginator::layout_paragraph_knuth_plass(const doc::Block& blk,
                                                                  const LayoutConfig& cfg,
                                                                  float left_x,
                                                                  float max_width,
                                                                  int base_px,
                                                                  float line_h,
                                                                  bool justify) const {
    std::vector<LayoutItem> items;
    const float space_w = std::max(
        4.0f, fonts_.measure_text(" ", cfg.body_font, render::FontStyle::Regular, base_px,
                                  cfg.font_name));
    const float hyphen_w = std::max(
        4.0f, fonts_.measure_text("-", cfg.body_font, render::FontStyle::Regular, base_px,
                                  cfg.font_name));

    auto push_word = [&](const std::string& word, render::FontFamily fam,
                         const std::string& fam_name, render::FontStyle st, int px) {
        if (word.empty()) return;
        bool do_hyph = cfg.hyphenate && fam != render::FontFamily::Mono;
        std::vector<std::size_t> brks = do_hyph ? hyphenator_.break_points(word) : std::vector<std::size_t>{};
        if (brks.empty()) {
            float w = fonts_.measure_text(word, fam, st, px, fam_name);
            items.push_back({word, fam, fam_name, st, px, w, false, false, 0.0f, false});
            return;
        }
        std::size_t prev = 0;
        for (std::size_t b : brks) {
            std::string seg = word.substr(prev, b - prev);
            float w = fonts_.measure_text(seg, fam, st, px, fam_name);
            items.push_back({std::move(seg), fam, fam_name, st, px, w, false, false, 0.0f, false});
            // Optional hyphenation penalty node.
            items.push_back({"-", fam, fam_name, st, px, hyphen_w, false, true, 50.0f, true});
            prev = b;
        }
        std::string tail = word.substr(prev);
        float w = fonts_.measure_text(tail, fam, st, px, fam_name);
        items.push_back({std::move(tail), fam, fam_name, st, px, w, false, false, 0.0f, false});
    };

    for (const auto& sp : blk.spans) {
        render::FontFamily fam = family_from_inline(sp.style, cfg.body_font);
        std::string fam_name = sp.style.mono ? std::string{} : cfg.font_name;
        render::FontStyle st = style_from_inline(sp.style);
        int px = sp.style.mono ? std::max(10, static_cast<int>(base_px * 0.88f)) : base_px;

        std::string word;
        for (char c : sp.text) {
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                if (!word.empty()) {
                    push_word(word, fam, fam_name, st, px);
                    word.clear();
                }
                if (items.empty() || !items.back().is_space) {
                    float sw = (fam == render::FontFamily::Mono)
                                   ? fonts_.measure_text(" ", fam, st, px, fam_name)
                                   : space_w;
                    items.push_back({" ", fam, fam_name, st, px, sw, true, false, 0.0f, false});
                }
            } else {
                word.push_back(c);
            }
        }
        if (!word.empty()) {
            push_word(word, fam, fam_name, st, px);
        }
    }

    // Trim trailing spaces.
    while (!items.empty() && (items.back().is_space || items.back().is_hyphen_break)) {
        items.pop_back();
    }
    if (items.empty()) return {};

    // Collect valid breakpoint indices (0 = start of paragraph, items.size() = end).
    std::vector<std::size_t> breaks;
    breaks.push_back(0);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].is_space || items[i].is_hyphen_break) {
            breaks.push_back(i);
        }
    }
    breaks.push_back(items.size());

    // Prefix sums of widths and space counts to evaluate any candidate line in O(1).
    const std::size_t n = items.size();
    std::vector<float> pref_w(n + 1, 0.0f);
    std::vector<int> pref_spaces(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        float w = items[i].is_hyphen_break ? 0.0f : items[i].width;
        pref_w[i + 1] = pref_w[i] + w;
        pref_spaces[i + 1] = pref_spaces[i] + (items[i].is_space ? 1 : 0);
    }

    // Knuth-Plass DP over candidate break points.
    const std::size_t B = breaks.size();
    constexpr double kInf = 1e18;
    std::vector<double> dp(B, kInf);
    std::vector<std::size_t> prev_bp(B, 0);
    std::vector<bool> ended_flagged(B, false);
    dp[0] = 0.0;

    for (std::size_t j = 1; j < B; ++j) {
        std::size_t end_idx = breaks[j];
        bool is_last = (j == B - 1);
        bool ends_hyph = (!is_last && end_idx < n && items[end_idx].is_hyphen_break);

        for (std::size_t i = j; i-- > 0;) {
            if (dp[i] >= kInf * 0.5) continue;
            std::size_t start_idx = (i == 0) ? 0 : (breaks[i] + 1);
            if (start_idx >= end_idx) continue;

            float line_w = pref_w[end_idx] - pref_w[start_idx];
            if (ends_hyph) line_w += items[end_idx].width;
            int spaces = pref_spaces[end_idx] - pref_spaces[start_idx];

            float slack = max_width - line_w;
            if (slack < -0.5f && i + 1 < j) {
                // Overflowed line; earlier start_idx will only be wider.
                break;
            }

            double badness = 0.0;
            if (slack < 0.0f) {
                badness = 10000.0 + (-slack) * 500.0;
            } else if (!is_last) {
                if (justify) {
                    if (spaces == 0) {
                        // Strongly penalize single-word lines in justified text.
                        badness = 10000.0;
                    } else {
                        double max_stretch = static_cast<double>(spaces) * space_w * 1.5;
                        double stretch_ratio = slack / std::max(1.0, max_stretch);
                        badness = 100.0 * std::pow(stretch_ratio, 3.0);
                        if (badness > 10000.0) badness = 10000.0;
                    }
                } else {
                    double frac = slack / std::max(1.0f, max_width);
                    badness = 100.0 * std::pow(frac * 2.5, 3.0);
                }
            }

            double penalty = ends_hyph ? items[end_idx].penalty : 0.0;
            double demerits = std::pow(1.0 + badness, 2.0) + penalty * penalty;
            if (ends_hyph && ended_flagged[i]) {
                demerits += 3000.0;  // Avoid consecutive hyphenated lines.
            }

            double total = dp[i] + demerits;
            if (total < dp[j]) {
                dp[j] = total;
                prev_bp[j] = i;
                ended_flagged[j] = ends_hyph;
            }
        }
    }

    // Reconstruct optimal line breaks.
    std::vector<std::size_t> path;
    std::size_t cur = B - 1;
    while (cur > 0) {
        path.push_back(cur);
        cur = prev_bp[cur];
    }
    path.push_back(0);
    std::reverse(path.begin(), path.end());

    std::vector<RenderedLine> result;
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        std::size_t i = path[k];
        std::size_t j = path[k + 1];
        std::size_t start_idx = (i == 0) ? 0 : (breaks[i] + 1);
        std::size_t end_idx = breaks[j];
        bool is_last = (k + 2 == path.size());
        bool ends_hyph = (!is_last && end_idx < n && items[end_idx].is_hyphen_break);

        // Trim leading/trailing spaces on the line.
        while (start_idx < end_idx && items[start_idx].is_space) ++start_idx;
        while (end_idx > start_idx && items[end_idx - 1].is_space) --end_idx;

        float raw_w = 0.0f;
        int space_count = 0;
        for (std::size_t idx = start_idx; idx < end_idx; ++idx) {
            if (items[idx].is_hyphen_break) continue;
            raw_w += items[idx].width;
            if (items[idx].is_space) ++space_count;
        }
        if (ends_hyph) raw_w += items[end_idx].width;

        float extra_per_space = 0.0f;
        if (justify && !is_last && space_count > 0 && raw_w < max_width) {
            float gap = max_width - raw_w;
            // Cap stretching to avoid ugly "rivers" in E Ink paragraphs.
            extra_per_space = std::min(gap / static_cast<float>(space_count), space_w * 1.8f);
        }

        RenderedLine rl;
        rl.line_height = line_h;
        rl.extra_space_px = extra_per_space;
        rl.block_left_x = left_x;
        rl.block_right_x = left_x + max_width;
        rl.is_quote_bar = (blk.type == doc::BlockType::BlockQuote);

        float cx = left_x;
        for (std::size_t idx = start_idx; idx < end_idx; ++idx) {
            const auto& it = items[idx];
            if (it.is_hyphen_break) continue;
            if (it.is_space) {
                cx += it.width + extra_per_space;
                continue;
            }
            if (!rl.spans.empty()) {
                auto& prev = rl.spans.back();
                if (prev.family == it.family && prev.family_name == it.family_name &&
                    prev.style == it.style &&
                    prev.size_px == it.size_px &&
                    std::fabs((prev.x + prev.width) - cx) < 0.01f) {
                    prev.text += it.text;
                    prev.width += it.width;
                    cx += it.width;
                    continue;
                }
            }
            rl.spans.push_back({it.text, it.family, it.family_name, it.style, it.size_px, cx,
                                it.width, false});
            cx += it.width;
        }
        if (ends_hyph) {
            rl.spans.push_back({"-", items[end_idx].family, items[end_idx].family_name,
                                items[end_idx].style, items[end_idx].size_px, cx,
                                items[end_idx].width, true});
        }
        result.push_back(std::move(rl));
    }

    return result;
}

ChapterLayout Paginator::layout_chapter(const doc::Chapter& chapter, const LayoutConfig& cfg) const {
    const int base_px = render::FontManager::pt_to_px(cfg.font_size_pt, cfg.dpi);
    const float base_lh = static_cast<float>(base_px) * cfg.line_height;
    const float para_gap = static_cast<float>(base_px) * cfg.para_spacing_em;
    const float content_w = static_cast<float>(std::max(100, cfg.content_width()));
    const float content_h = static_cast<float>(std::max(100, cfg.content_height()));

    struct LineWithGap {
        RenderedLine line;
        float gap_after = 0.0f;
        bool is_block_start = false;
        bool is_block_end = false;
        bool is_heading = false;
    };

    std::vector<LineWithGap> all_lines;

    for (const auto& blk : chapter.blocks) {
        if (blk.type == doc::BlockType::HorizontalRule) {
            RenderedLine rl;
            rl.is_hr = true;
            rl.line_height = base_lh * 0.6f;
            rl.block_left_x = static_cast<float>(cfg.margin_x) + content_w * 0.15f;
            rl.block_right_x = static_cast<float>(cfg.margin_x) + content_w * 0.85f;
            all_lines.push_back({std::move(rl), para_gap, true, true, false});
            continue;
        }

        if (blk.type == doc::BlockType::CodeBlock) {
            int code_px = std::max(10, static_cast<int>(base_px * 0.84f));
            float code_lh = static_cast<float>(code_px) * 1.32f;
            auto lines = layout_code_block(blk, cfg, static_cast<float>(cfg.margin_x),
                                           content_w, code_px, code_lh);
            for (std::size_t i = 0; i < lines.size(); ++i) {
                all_lines.push_back({std::move(lines[i]),
                                     (i + 1 == lines.size()) ? para_gap : 0.0f,
                                     i == 0, i + 1 == lines.size(), false});
            }
            continue;
        }

        float scale = 1.0f;
        bool is_heading = false;
        bool justify = cfg.justify;
        float left_x = static_cast<float>(cfg.margin_x);
        float max_w = content_w;

        switch (blk.type) {
            case doc::BlockType::Heading1: scale = 1.55f; is_heading = true; justify = false; break;
            case doc::BlockType::Heading2: scale = 1.32f; is_heading = true; justify = false; break;
            case doc::BlockType::Heading3: scale = 1.15f; is_heading = true; justify = false; break;
            case doc::BlockType::BlockQuote:
                left_x += static_cast<float>(base_px) * 1.2f;
                max_w -= static_cast<float>(base_px) * 1.8f;
                break;
            case doc::BlockType::ListItem:
                left_x += static_cast<float>(base_px) * 0.7f;
                max_w -= static_cast<float>(base_px) * 0.7f;
                break;
            default:
                break;
        }

        int px = std::max(10, static_cast<int>(std::lround(base_px * scale)));
        float lh = static_cast<float>(px) * (is_heading ? 1.25f : cfg.line_height);
        auto lines = layout_paragraph_knuth_plass(blk, cfg, left_x, max_w, px, lh, justify);
        float extra_gap = is_heading ? (para_gap * 1.2f) : para_gap;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            all_lines.push_back({std::move(lines[i]),
                                 (i + 1 == lines.size()) ? extra_gap : 0.0f,
                                 i == 0, i + 1 == lines.size(), is_heading});
        }
    }

    ChapterLayout out;
    out.total_lines = all_lines.size();
    if (all_lines.empty()) {
        out.pages.push_back({});
        out.page_line_starts.push_back(0);
        return out;
    }

    // Pack lines into pages with basic heading/orphan avoidance.
    std::size_t idx = 0;
    while (idx < all_lines.size()) {
        PageLayout page;
        out.page_line_starts.push_back(static_cast<uint32_t>(idx));
        float y = static_cast<float>(cfg.margin_top);
        const float max_y = static_cast<float>(cfg.margin_top) + content_h;

        while (idx < all_lines.size()) {
            auto& entry = all_lines[idx];
            if (!page.lines.empty() && y + entry.line.line_height > max_y) {
                break;
            }
            // Avoid leaving a heading orphaned at the bottom of a page.
            if (entry.is_heading && !page.lines.empty() &&
                y + entry.line.line_height * 2.5f > max_y && idx + 1 < all_lines.size()) {
                break;
            }
            entry.line.baseline_y = y + entry.line.line_height * 0.78f;
            y += entry.line.line_height + entry.gap_after;
            page.lines.push_back(std::move(entry.line));
            ++idx;
        }

        out.pages.push_back(std::move(page));
    }

    return out;
}

void Paginator::render_page(const PageLayout& page, render::Canvas& canvas,
                            render::FontManager& fonts, const LayoutConfig& cfg,
                            const std::string& header_title,
                            std::size_t page_idx, std::size_t total_pages,
                            uint32_t bg_color, uint32_t fg_color, uint32_t muted_color,
                            bool draw_footer) {
    canvas.fill(bg_color);

    const uint32_t code_bg = (bg_color > 0x00808080u) ? 0x00EFEFEFu : 0x00242424u;
    const uint32_t rule_color = muted_color;

    for (const auto& line : page.lines) {
        if (line.is_hr) {
            int ry = static_cast<int>(std::lround(line.baseline_y - line.line_height * 0.3f));
            canvas.draw_hline(static_cast<int>(line.block_left_x), ry,
                              static_cast<int>(line.block_right_x - line.block_left_x),
                              rule_color, 2);
            continue;
        }
        if (line.is_code_bg) {
            int top = static_cast<int>(std::lround(line.baseline_y - line.line_height * 0.78f));
            canvas.fill_rect({static_cast<int>(line.block_left_x), top,
                              static_cast<int>(line.block_right_x - line.block_left_x),
                              static_cast<int>(std::ceil(line.line_height))},
                             code_bg);
        }
        if (line.is_quote_bar) {
            int top = static_cast<int>(std::lround(line.baseline_y - line.line_height * 0.78f));
            canvas.fill_rect({static_cast<int>(line.block_left_x) - 18, top, 5,
                              static_cast<int>(std::ceil(line.line_height))},
                             muted_color);
        }
        for (const auto& sp : line.spans) {
            canvas.draw_text(sp.x, line.baseline_y, sp.text, fonts, sp.family, sp.style,
                             sp.size_px, fg_color, sp.family_name);
        }
    }

    // Subtle header & footer chrome.
    const int hud_px = std::max(18, render::FontManager::pt_to_px(7.0f, cfg.dpi));
    if (!header_title.empty()) {
        std::string title = header_title.size() > 64 ? (header_title.substr(0, 61) + "...") : header_title;
        canvas.draw_text(static_cast<float>(cfg.margin_x), static_cast<float>(cfg.margin_top * 0.58f),
                         title, fonts, render::FontFamily::Sans, render::FontStyle::Regular,
                         hud_px, muted_color);
    }

    if (draw_footer && total_pages > 0) {
        std::string footer = std::to_string(page_idx + 1) + " / " + std::to_string(total_pages);
        float fw = fonts.measure_text(footer, render::FontFamily::Sans,
                                      render::FontStyle::Regular, hud_px);
        float fx = static_cast<float>(cfg.viewport_w - cfg.margin_x) - fw;
        float fy = static_cast<float>(cfg.viewport_h) - static_cast<float>(cfg.margin_bottom) * 0.35f;
        canvas.draw_text(fx, fy, footer, fonts, render::FontFamily::Sans,
                         render::FontStyle::Regular, hud_px, muted_color);
    }
}

PageRenderCache::PageRenderCache(std::size_t capacity)
    : capacity_(std::max<std::size_t>(1, capacity)) {}

const std::vector<uint32_t>* PageRenderCache::get(const Key& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return nullptr;
    list_.splice(list_.begin(), list_, it->second);
    return &it->second->pixels;
}

void PageRenderCache::put(const Key& key, std::vector<uint32_t> pixels) {
    auto it = map_.find(key);
    if (it != map_.end()) {
        it->second->pixels = std::move(pixels);
        list_.splice(list_.begin(), list_, it->second);
        return;
    }
    if (list_.size() >= capacity_) {
        auto last = std::prev(list_.end());
        map_.erase(last->key);
        list_.pop_back();
    }
    list_.push_front({key, std::move(pixels)});
    map_[key] = list_.begin();
}

void PageRenderCache::clear() {
    map_.clear();
    list_.clear();
}

}  // namespace tome::layout
