#pragma once

#include <array>

namespace nyt {

struct ColorConfig {
    float color_temp_removal = 1.0f;  // 0.0 = vanilla, 1.0 = fully neutral
    float color_tint_removal = 1.0f;  // 0.0 = vanilla, 1.0 = fully neutral
    float whiter_sunlight = 0.75f;    // 0.0 = vanilla sunlight, 1.0 = full high-sun white
    float temp_offset = 0.0f;         // optional manual temperature nudge
    float tint_offset = 0.0f;         // optional manual green/magenta tint nudge
};

struct ColorTempPair {
    float temperature = 0.0f;
    float tint = 0.0f;
};

// Rec.709 relative luminance.
float luma(std::array<float, 3> rgb) noexcept;

// Scales the game's colour temperature and tint toward neutral (0.0) and applies
// any user fine-tuning offsets. Non-finite inputs are passed through unchanged.
ColorTempPair adjust_color_temperature(float orig_temp, float orig_tint,
                                       const ColorConfig& cfg) noexcept;

// Takes overly warm/yellow directional sunlight toward natural high-sun white
// while preserving total brightness (Rec.709 luminance).
// Light that is already white or cool (overcast, moonlight) is left untouched,
// and low-angle orange sunrises/sunsets retain most of their warmth.
std::array<float, 3> whiten_sunlight(std::array<float, 3> rgb, float strength) noexcept;

} // namespace nyt
