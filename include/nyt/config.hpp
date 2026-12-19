#pragma once

#include "nyt/color_math.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace nyt {

struct ModConfig {
    bool enabled = true;
    ColorConfig color{};
    uint32_t toggle_vk = 0x73u; // VK_F4 (VODKA uses F5..F11, so F4 is free)
    std::string toggle_key_name = "F4";
    bool instant_toggle = true;
};

// Parses a key name (e.g. "F4", "U", "INSERT", "0x73", "NONE") into a Windows VK code.
// Returns 0 for NONE/empty; returns false on unrecognized input.
bool parse_vk_name(std::string_view text, uint32_t& out_vk, std::string& out_canonical);

// Parses INI text into `out`, starting from default values.
// Returns true if the input parsed without fatal issues (unknown keys are ignored).
bool parse_ini(std::string_view text, ModConfig& out);

// Returns the commented default INI contents written on first launch.
std::string default_ini_text();

} // namespace nyt
