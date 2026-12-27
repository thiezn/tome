#include "render/font_manager.hpp"

#include "embedded_fonts.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace tome::render {
namespace {

std::string to_lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string clean_family_name(const std::string& prefix) {
    std::string out;
    out.reserve(prefix.size() + 4);
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        char c = prefix[i];
        if (c == '_') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            continue;
        }
        // Insert space on camelCase / acronym boundaries (e.g. "JetBrainsMonoNL" -> "JetBrains Mono NL").
        if (i > 0 && !out.empty() && out.back() != ' ') {
            unsigned char prev = static_cast<unsigned char>(prefix[i - 1]);
            unsigned char cur = static_cast<unsigned char>(c);
            unsigned char next = (i + 1 < prefix.size()) ? static_cast<unsigned char>(prefix[i + 1]) : 0;
            bool lower_to_upper = std::islower(prev) && std::isupper(cur);
            bool acronym_to_word = std::isupper(prev) && std::isupper(cur) && next != 0 && std::islower(next);
            bool preserve_brand = (out == "Jet" && prefix.compare(i, 6, "Brains") == 0);
            if ((lower_to_upper || acronym_to_word) && !preserve_brand) {
                out.push_back(' ');
            }
        }
        out.push_back(c);
    }
    return out;
}

bool parse_canonical_style(const std::string& style_raw, std::string& out_style) {
    std::string low = to_lower_copy(style_raw);
    if (low == "regular" || low == "normal" || low == "book" || low == "roman") {
        out_style = "Regular";
        return true;
    }
    if (low == "bold") {
        out_style = "Bold";
        return true;
    }
    if (low == "italic" || low == "oblique") {
        out_style = "Italic";
        return true;
    }
    if (low == "bolditalic" || low == "bold_italic" || low == "boldoblique") {
        out_style = "BoldItalic";
        return true;
    }
    return false;
}

}  // namespace

struct FontManager::FaceEntry {
    std::string family;
    std::string style;
    std::string filename;
    bool external = false;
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

int FontManager::load_fonts_dir(const std::string& dir) {
    namespace fs = std::filesystem;
    if (!ft_lib_) return 0;

    std::error_code ec;
    fs::path root(dir);
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return 0;

    std::vector<fs::path> paths;
    for (const auto& ent : fs::recursive_directory_iterator(
             root, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (!ent.is_regular_file(ec)) continue;
        std::string ext = to_lower_copy(ent.path().extension().string());
        if (ext == ".ttf" || ext == ".otf") {
            paths.push_back(ent.path());
        }
    }
    std::sort(paths.begin(), paths.end());

    auto* lib = static_cast<FT_Library>(ft_lib_);
    int loaded = 0;

    for (const auto& p : paths) {
        std::string stem = p.stem().string();
        std::size_t dash = stem.rfind('-');
        std::string fam_raw = (dash != std::string::npos) ? stem.substr(0, dash) : stem;
        std::string style_raw = (dash != std::string::npos) ? stem.substr(dash + 1) : "Regular";

        std::string canonical_style;
        if (!parse_canonical_style(style_raw, canonical_style)) {
            continue;  // Skip extra weights (Thin, Light, Medium, SemiBold, ExtraBold, etc.).
        }

        std::string family = clean_family_name(fam_raw);
        if (family.empty()) continue;

        // Avoid duplicate family+style slots if already loaded.
        bool dup = false;
        for (const auto& existing : faces_) {
            if (existing.external && existing.family == family && existing.style == canonical_style) {
                dup = true;
                break;
            }
        }
        if (dup) continue;

        FT_Face face = nullptr;
        if (FT_New_Face(lib, p.string().c_str(), 0, &face) != 0) {
            continue;
        }
        FT_Set_Pixel_Sizes(face, 0, 24);
        FaceEntry entry;
        entry.family = family;
        entry.style = canonical_style;
        entry.filename = p.filename().string();
        entry.external = true;
        entry.ft_face = face;
        entry.hb_font = hb_ft_font_create_referenced(face);
        entry.current_size_px = 24;
        faces_.push_back(std::move(entry));

        if (std::find(external_families_.begin(), external_families_.end(), family) ==
            external_families_.end()) {
            external_families_.push_back(family);
        }
        ++loaded;
    }

    // Sort external families alphabetically, keeping "KF Libron" first when present.
    std::sort(external_families_.begin(), external_families_.end(),
              [](const std::string& a, const std::string& b) {
                  if (a == "KF Libron" && b != "KF Libron") return true;
                  if (b == "KF Libron" && a != "KF Libron") return false;
                  return a < b;
              });

    ready_ = !faces_.empty();
    return loaded;
}

std::vector<std::string> FontManager::available_families() const {
    std::vector<std::string> out = external_families_;
    out.push_back("Serif");
    out.push_back("Sans");
    out.push_back("Mono");
    return out;
}

bool FontManager::has_family(const std::string& name) const {
    if (name.empty()) return false;
    if (name == "Serif" || name == "Sans" || name == "Mono") return true;
    return std::find(external_families_.begin(), external_families_.end(), name) !=
           external_families_.end();
}

std::string FontManager::default_body_font() const {
    if (has_family("KF Libron")) return "KF Libron";
    return "Serif";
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

int FontManager::face_index_for(FontFamily family, FontStyle style,
                                const std::string& custom_family) const {
    const char* fam = custom_family.empty() ? family_name(family) : custom_family.c_str();
    const char* st = style_name(style);

    auto find_in_family = [&](const char* f, const char* s) -> int {
        for (std::size_t i = 0; i < faces_.size(); ++i) {
            if (faces_[i].family == f && faces_[i].style == s) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };

    int idx = find_in_family(fam, st);
    if (idx >= 0) return idx;
    if (style == FontStyle::BoldItalic) {
        idx = find_in_family(fam, "Bold");
        if (idx >= 0) return idx;
        idx = find_in_family(fam, "Italic");
        if (idx >= 0) return idx;
    }
    idx = find_in_family(fam, "Regular");
    if (idx >= 0) return idx;

    // If a custom family wasn't found, fall back to built-in FontFamily enum.
    if (!custom_family.empty()) {
        return face_index_for(family, style, "");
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

FontMetrics FontManager::metrics(FontFamily family, FontStyle style, int size_px,
                                  const std::string& custom_family) {
    FontMetrics m{};
    if (!ready_) return m;
    int idx = face_index_for(family, style, custom_family);
    ensure_face_size(idx, size_px);
    FT_Size_Metrics& sm = faces_[static_cast<std::size_t>(idx)].ft_face->size->metrics;
    m.ascender = static_cast<float>(sm.ascender) / 64.0f;
    m.descender = static_cast<float>(sm.descender) / 64.0f;
    m.line_height = static_cast<float>(sm.height) / 64.0f;
    return m;
}

ShapedRun FontManager::shape_run(const std::string& utf8, FontFamily family, FontStyle style,
                                 int size_px, const std::string& custom_family) {
    ShapedRun out;
    out.family = family;
    out.family_name = custom_family;
    out.style = style;
    out.size_px = std::max(6, size_px);
    if (!ready_ || utf8.empty()) return out;

    int idx = face_index_for(family, style, custom_family);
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
                                int size_px, const std::string& custom_family) {
    return shape_run(utf8, family, style, size_px, custom_family).total_advance;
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
                                          uint32_t glyph_id, const std::string& custom_family) {
    if (!ready_) return nullptr;
    int idx = face_index_for(family, style, custom_family);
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
