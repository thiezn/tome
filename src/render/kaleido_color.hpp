#pragma once

#include <cstddef>
#include <cstdint>

namespace tome::render {

struct KaleidoConfig {
    float vibrance = 1.32f;            // Chroma/vibrance boost in CIELAB a*/b*
    float cfa_lightness_lift = 0.08f;  // Midtone L* lift to counter Kaleido 3 CFA darkening
    uint8_t neutral_threshold = 6;     // Max RGB channel spread treated as 300 PPI neutral gray
    bool enable_blue_noise = true;     // 64x64 blue-noise dither for 4,096-color (RGB444) quantization
};

// Precomputed 64x64 void-and-cluster blue-noise threshold mask (values 0..255).
const uint8_t* blue_noise_mask_64x64();

// Returns true when max(r,g,b) - min(r,g,b) <= threshold (safe for 300 PPI monochrome rendering).
bool is_neutral_gray(uint8_t r, uint8_t g, uint8_t b, uint8_t threshold = 6);

// Precomputed 256-entry contrast-sharpening LUT (gamma=0.85 with clean floor/ceiling)
// so 300 PPI FreeType glyph stems stay crisp on Kaleido 3 without muddy halos.
uint8_t sharpen_eink_glyph_alpha(uint8_t alpha);

// Maps a single sRGB pixel at display coordinate (x, y) for Kaleido 3:
// - Neutral grays take the 300 PPI monochrome fast-path (R==G==B, zero CFA bleed).
// - Chromatic pixels pass through LUT sRGB->CIELAB, CFA midtone lift, vibrance boost
//   with soft gamut rolloff, CIELAB->sRGB, 64x64 blue-noise dithering, and RGB444 quantization.
uint32_t map_kaleido_pixel(uint8_t r, uint8_t g, uint8_t b, int x, int y,
                           const KaleidoConfig& cfg = {});

// Fast stride-sampled check detecting whether an XRGB8888 buffer contains chromatic pixels
// (used to pick RefreshMode::Color / WAVE_GLD16 vs RefreshMode::StandardText / WAVE_GLR16).
bool buffer_has_color(const uint32_t* pixels, std::size_t count, uint8_t threshold = 8);

}  // namespace tome::render
