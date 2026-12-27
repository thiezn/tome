#include "render/font_manager.hpp"

#include "embedded_fonts.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace tome::render {

struct FontManager::FaceEntry {
    std::string family;
    std::string style;
    FT_Face ft_face = nullptr;
    hb_font_t* hb_font = nullptr;
    int current_size_px = 0;
};

FontManager::FontManager(std::size_t glyph_cache_budget_bytes)
    : cache_budget_bytes_(glyph_cache_budget_bytes) {}

FontManager::~FontManager() {
    for (auto& f : faces_) {
        if (f.hb_font) hb_font_destroy(f.hb_font);
        if (f.ft_face) FT_Done_Face(f.ft_face);
    }
    if (ft_lib_) FT_Done_FreeType(static_cast<FT_Library>(ft_lib_));
}

bool FontManager::init() {
    if (ready_) return true;

    FT_Library lib = nullptr;
    if (FT_Init_FreeType(&lib) != 0) return false;
    ft_lib_ = lib;

    std::size_t count = 0;
    const fonts::EmbeddedFont* all = fonts::embedded_fonts(count);
    for (std::size_t i = 0; i < count; ++i) {
        FT_Face face = nullptr;
        if (FT_New_Memory_Face(lib, all[i].data, static_cast<FT_Long>(all[i].size), 0, &face) != 0) {
            continue;
        }
        FT_Set_Pixel_Sizes(face, 0, 24);
        FaceEntry entry;
        entry.family = all[i].family;
        entry.style = all[i].style;
        entry.ft_face = face;
        entry.hb_font = hb_ft_font_create_referenced(face);
        entry.current_size_px = 24;
        faces_.push_back(entry);
    }

    ready_ = !faces_.empty();
    return ready_;
}

int FontManager::pt_to_px(float pt, int dpi) {
    float clamped = std::clamp(pt, 6.0f, 72.0f);
    int px = static_cast<int>(std::lround(clamped * static_cast<float>(dpi) / 72.0f));
    return std::max(8, px);
}

const char* FontManager::family_name(FontFamily family) {
    switch (family) {
        case FontFamily::Serif: return "Serif";
        case FontFamily::Sans:  return "Sans";
        case FontFamily::Mono:  return "Mono";
    }
    return "Serif";
}

const char* FontManager::style_name(FontStyle style) {
    switch (style) {
        case FontStyle::Regular:    return "Regular";
        case FontStyle::Bold:       return "Bold";
        case FontStyle::Italic:     return "Italic";
        case FontStyle::BoldItalic: return "BoldItalic";
    }
    return "Regular";
}

int FontManager::face_index_for(FontFamily family, FontStyle style) const {
    const char* fam = family_name(family);
    const char* st = style_name(style);

    for (std::size_t i = 0; i < faces_.size(); ++i) {
        if (faces_[i].family == fam && faces_[i].style == st) {
            return static_cast<int>(i);
        }
    }
    // Fallback to Bold or Italic if BoldItalic missing.
    if (style == FontStyle::BoldItalic) {
        for (const char* alt : {"Bold", "Italic"}) {
            for (std::size_t i = 0; i < faces_.size(); ++i) {
                if (faces_[i].family == fam && faces_[i].style == alt) {
                    return static_cast<int>(i);
                }
            }
        }
    }
    // Fallback to family Regular.
    for (std::size_t i = 0; i < faces_.size(); ++i) {
        if (faces_[i].family == fam && faces_[i].style == "Regular") {
            return static_cast<int>(i);
        }
    }
    return 0;
}

void FontManager::ensure_face_size(int face_idx, int size_px) {
    auto& f = faces_[static_cast<std::size_t>(face_idx)];
    int px = std::max(6, size_px);
    if (f.current_size_px != px) {
        FT_Set_Pixel_Sizes(f.ft_face, 0, static_cast<FT_UInt>(px));
        hb_ft_font_changed(f.hb_font);
        f.current_size_px = px;
    }
}

FontMetrics FontManager::metrics(FontFamily family, FontStyle style, int size_px) {
    FontMetrics m{};
    if (!ready_) return m;
    int idx = face_index_for(family, style);
    ensure_face_size(idx, size_px);
    FT_Size_Metrics& sm = faces_[static_cast<std::size_t>(idx)].ft_face->size->metrics;
    m.ascender = static_cast<float>(sm.ascender) / 64.0f;
    m.descender = static_cast<float>(sm.descender) / 64.0f;
    m.line_height = static_cast<float>(sm.height) / 64.0f;
    return m;
}

ShapedRun FontManager::shape_run(const std::string& utf8, FontFamily family, FontStyle style,
                                 int size_px) {
    ShapedRun out;
    out.family = family;
    out.style = style;
    out.size_px = std::max(6, size_px);
    if (!ready_ || utf8.empty()) return out;

    int idx = face_index_for(family, style);
    ensure_face_size(idx, out.size_px);

    hb_buffer_t* buf = hb_buffer_create();
    hb_buffer_add_utf8(buf, utf8.data(), static_cast<int>(utf8.size()), 0,
                       static_cast<int>(utf8.size()));
    hb_buffer_guess_segment_properties(buf);

    hb_shape(faces_[static_cast<std::size_t>(idx)].hb_font, buf, nullptr, 0);

    unsigned int count = 0;
    hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buf, &count);
    hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &count);

    out.glyphs.reserve(count);
    for (unsigned int i = 0; i < count; ++i) {
        ShapedGlyph g;
        g.glyph_id = infos[i].codepoint;
        g.x_advance = static_cast<float>(pos[i].x_advance) / 64.0f;
        g.x_offset = static_cast<float>(pos[i].x_offset) / 64.0f;
        g.y_offset = static_cast<float>(pos[i].y_offset) / 64.0f;
        out.total_advance += g.x_advance;
        out.glyphs.push_back(g);
    }

    hb_buffer_destroy(buf);
    return out;
}

float FontManager::measure_text(const std::string& utf8, FontFamily family, FontStyle style,
                                int size_px) {
    return shape_run(utf8, family, style, size_px).total_advance;
}

void FontManager::evict_if_needed(std::size_t incoming_bytes) {
    while (!lru_list_.empty() && cache_bytes_used_ + incoming_bytes > cache_budget_bytes_) {
        auto last = std::prev(lru_list_.end());
        cache_bytes_used_ -= last->bytes;
        lru_map_.erase(last->key);
        lru_list_.pop_back();
    }
}

const GlyphBitmap* FontManager::get_glyph(FontFamily family, FontStyle style, int size_px,
                                          uint32_t glyph_id) {
    if (!ready_) return nullptr;
    int idx = face_index_for(family, style);
    int px = std::max(6, size_px);
    CacheKey key{idx, px, glyph_id};

    auto it = lru_map_.find(key);
    if (it != lru_map_.end()) {
        ++cache_hits_;
        lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
        return &it->second->bitmap;
    }

    ++cache_misses_;
    ensure_face_size(idx, px);
    FT_Face face = faces_[static_cast<std::size_t>(idx)].ft_face;
    if (FT_Load_Glyph(face, glyph_id, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0) {
        return nullptr;
    }

    FT_GlyphSlot slot = face->glyph;
    GlyphBitmap bmp;
    bmp.width = static_cast<int>(slot->bitmap.width);
    bmp.height = static_cast<int>(slot->bitmap.rows);
    bmp.bearing_x = slot->bitmap_left;
    bmp.bearing_y = slot->bitmap_top;
    bmp.advance_x = static_cast<float>(slot->advance.x) / 64.0f;

    std::size_t alpha_size = static_cast<std::size_t>(bmp.width) * bmp.height;
    bmp.alpha.resize(alpha_size);
    for (int row = 0; row < bmp.height; ++row) {
        std::memcpy(bmp.alpha.data() + static_cast<std::size_t>(row) * bmp.width,
                    slot->bitmap.buffer + row * slot->bitmap.pitch,
                    static_cast<std::size_t>(bmp.width));
    }

    std::size_t node_bytes = sizeof(CacheNode) + alpha_size;
    evict_if_needed(node_bytes);
    lru_list_.push_front({key, std::move(bmp), node_bytes});
    lru_map_[key] = lru_list_.begin();
    cache_bytes_used_ += node_bytes;
    return &lru_list_.front().bitmap;
}

}  // namespace tome::render
