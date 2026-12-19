#include "nyt/color_math.hpp"

#include <algorithm>
#include <cmath>

namespace nyt {

namespace {
// Subtle natural high-sun daylight white (barely warm, avoids clinical cyan).
constexpr std::array<float, 3> kHighSun = {1.00f, 0.96f, 0.90f};
} // namespace

float luma(std::array<float, 3> rgb) noexcept {
    return 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
}

ColorTempPair adjust_color_temperature(float orig_temp, float orig_tint,
                                       const ColorConfig& cfg) noexcept {
    ColorTempPair out{orig_temp, orig_tint};
    const float temp_rem = std::clamp(cfg.color_temp_removal, 0.0f, 1.0f);
    const float tint_rem = std::clamp(cfg.color_tint_removal, 0.0f, 1.0f);
    const float temp_off = std::isfinite(cfg.temp_offset) ? std::clamp(cfg.temp_offset, -1.0f, 1.0f) : 0.0f;
    const float tint_off = std::isfinite(cfg.tint_offset) ? std::clamp(cfg.tint_offset, -1.0f, 1.0f) : 0.0f;

    if (std::isfinite(orig_temp)) {
        out.temperature = orig_temp * (1.0f - temp_rem) + temp_off;
    }
    if (std::isfinite(orig_tint)) {
        out.tint = orig_tint * (1.0f - tint_rem) + tint_off;
    }
    return out;
}

std::array<float, 3> whiten_sunlight(std::array<float, 3> rgb, float strength) noexcept {
    const float s = std::isfinite(strength) ? std::clamp(strength, 0.0f, 1.0f) : 0.0f;
    if (s <= 0.0f) {
        return rgb;
    }
    for (float c : rgb) {
        if (!std::isfinite(c) || c < 0.0f) {
            return rgb;
        }
    }
    const float bright = luma(rgb);
    if (bright <= 0.0f || rgb[0] <= 0.0f) {
        return rgb;
    }
    // Already white or cool (overcast, night/moonlight): leave untouched.
    if (rgb[2] >= rgb[0] * kHighSun[2]) {
        return rgb;
    }
    // Preserve warm golden-hour sunrises/sunsets (where B/R is very low) while
    // applying full strength to harsh midday yellow sunlight.
    const float ratio = rgb[2] / rgb[0];
    const float t = std::clamp((ratio - 0.05f) / 0.25f, 0.30f, 1.0f);
    const float amount = s * t;
    const float scale = bright / luma(kHighSun);

    return {
        rgb[0] + (kHighSun[0] * scale - rgb[0]) * amount,
        rgb[1] + (kHighSun[1] * scale - rgb[1]) * amount,
        rgb[2] + (kHighSun[2] * scale - rgb[2]) * amount,
    };
}

} // namespace nyt
