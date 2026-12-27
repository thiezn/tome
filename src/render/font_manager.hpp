#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace tome::render {

enum class FontFamily {
    Serif = 0,
    Sans = 1,
    Mono = 2
};

enum class FontStyle {
    Regular = 0,
    Bold = 1,
    Italic = 2,
    BoldItalic = 3
};

struct GlyphBitmap {
    int width = 0;
    int height = 0;
    int bearing_x = 0;
    int bearing_y = 0;
    float advance_x = 0.0f;
    std::vector<uint8_t> alpha;
};

struct ShapedGlyph {
    uint32_t glyph_id = 0;
    float x_advance = 0.0f;
    float x_offset = 0.0f;
    float y_offset = 0.0f;
};

struct ShapedRun {
    std::vector<ShapedGlyph> glyphs;
    float total_advance = 0.0f;
    FontFamily family = FontFamily::Serif;
    std::string family_name;
    FontStyle style = FontStyle::Regular;
    int size_px = 24;
};

struct FontMetrics {
    float ascender = 0.0f;
    float descender = 0.0f;
    float line_height = 0.0f;
};

class FontManager {
public:
    explicit FontManager(std::size_t glyph_cache_budget_bytes = 4u * 1024u * 1024u);
    ~FontManager();

    FontManager(const FontManager&) = delete;
    FontManager& operator=(const FontManager&) = delete;

    bool init();
    bool ready() const { return ready_; }

    // Recursively load external .ttf/.otf fonts (canonical Regular/Bold/Italic/BoldItalic).
    int load_fonts_dir(const std::string& dir);
    std::vector<std::string> available_families() const;
    bool has_family(const std::string& name) const;
    std::string default_body_font() const;

    static int pt_to_px(float pt, int dpi);
    static const char* family_name(FontFamily family);
    static const char* style_name(FontStyle style);

    FontMetrics metrics(FontFamily family, FontStyle style, int size_px,
                        const std::string& custom_family = "");
    ShapedRun shape_run(const std::string& utf8, FontFamily family, FontStyle style, int size_px,
                        const std::string& custom_family = "");
    float measure_text(const std::string& utf8, FontFamily family, FontStyle style, int size_px,
                       const std::string& custom_family = "");
    const GlyphBitmap* get_glyph(FontFamily family, FontStyle style, int size_px, uint32_t glyph_id,
                                 const std::string& custom_family = "");

    std::size_t cache_bytes_used() const { return cache_bytes_used_; }
    std::size_t cache_hits() const { return cache_hits_; }
    std::size_t cache_misses() const { return cache_misses_; }

private:
    struct FaceEntry;
    struct CacheKey {
        int face_index = 0;
        int size_px = 0;
        uint32_t glyph_id = 0;

        bool operator==(const CacheKey& o) const {
            return face_index == o.face_index && size_px == o.size_px && glyph_id == o.glyph_id;
        }
    };
    struct CacheKeyHash {
        std::size_t operator()(const CacheKey& k) const {
            std::size_t h = static_cast<std::size_t>(k.face_index) * 1315423911u;
            h ^= static_cast<std::size_t>(k.size_px) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= static_cast<std::size_t>(k.glyph_id) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };
    struct CacheNode {
        CacheKey key;
        GlyphBitmap bitmap;
        std::size_t bytes = 0;
    };

    int face_index_for(FontFamily family, FontStyle style,
                       const std::string& custom_family = "") const;
    void ensure_face_size(int face_idx, int size_px);
    void evict_if_needed(std::size_t incoming_bytes);

    void* ft_lib_ = nullptr;
    std::vector<FaceEntry> faces_;
    std::vector<std::string> external_families_;
    bool ready_ = false;

    std::size_t cache_budget_bytes_;
    std::size_t cache_bytes_used_ = 0;
    std::size_t cache_hits_ = 0;
    std::size_t cache_misses_ = 0;
    std::list<CacheNode> lru_list_;
    std::unordered_map<CacheKey, std::list<CacheNode>::iterator, CacheKeyHash> lru_map_;
};

}  // namespace tome::render
