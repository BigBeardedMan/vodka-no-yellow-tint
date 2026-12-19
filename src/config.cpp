#include "nyt/config.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>

namespace nyt {

namespace {

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string to_upper(std::string_view s) {
    std::string out(s.size(), '\0');
    for (std::size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    }
    return out;
}

std::string to_lower(std::string_view s) {
    std::string out(s.size(), '\0');
    for (std::size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    }
    return out;
}

bool parse_bool(std::string_view val, bool& out) {
    const std::string v = to_lower(trim(val));
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        out = true;
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        out = false;
        return true;
    }
    return false;
}

bool parse_float(std::string_view val, float& out) {
    const std::string_view t = trim(val);
    if (t.empty()) return false;
    std::string tmp(t);
    bool percent = false;
    if (!tmp.empty() && tmp.back() == '%') {
        percent = true;
        tmp.pop_back();
    }
    char* end = nullptr;
    const float parsed = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str() || !std::isfinite(parsed)) {
        return false;
    }
    while (*end != '\0') {
        if (!std::isspace(static_cast<unsigned char>(*end))) return false;
        ++end;
    }
    out = percent ? (parsed / 100.0f) : parsed;
    return true;
}

} // namespace

bool parse_vk_name(std::string_view text, uint32_t& out_vk, std::string& out_canonical) {
    const std::string u = to_upper(trim(text));
    if (u.empty() || u == "NONE" || u == "OFF" || u == "DISABLED") {
        out_vk = 0u;
        out_canonical = "NONE";
        return true;
    }
    if (u.size() == 1 && ((u[0] >= 'A' && u[0] <= 'Z') || (u[0] >= '0' && u[0] <= '9'))) {
        out_vk = static_cast<uint32_t>(static_cast<unsigned char>(u[0]));
        out_canonical = u;
        return true;
    }
    if (u.size() >= 2 && u[0] == 'F') {
        uint32_t n = 0;
        const auto res = std::from_chars(u.data() + 1, u.data() + u.size(), n);
        if (res.ec == std::errc{} && res.ptr == u.data() + u.size() && n >= 1u && n <= 24u) {
            out_vk = 0x70u + (n - 1u); // VK_F1 = 0x70
            out_canonical = u;
            return true;
        }
    }
    if (u.size() > 2 && u[0] == '0' && u[1] == 'X') {
        uint32_t code = 0;
        const auto res = std::from_chars(u.data() + 2, u.data() + u.size(), code, 16);
        if (res.ec == std::errc{} && res.ptr == u.data() + u.size() && code >= 1u && code <= 0xFEu) {
            out_vk = code;
            out_canonical = u;
            return true;
        }
    }

    struct NamedKey { const char* name; uint32_t vk; };
    static constexpr NamedKey kNamed[] = {
        {"INSERT", 0x2Du}, {"INS", 0x2Du},
        {"DELETE", 0x2Eu}, {"DEL", 0x2Eu},
        {"HOME", 0x24u},
        {"END", 0x23u},
        {"PAGEUP", 0x21u}, {"PGUP", 0x21u},
        {"PAGEDOWN", 0x22u}, {"PGDN", 0x22u},
        {"PAUSE", 0x13u},
        {"SCROLLLOCK", 0x91u}, {"SCROLL", 0x91u},
        {"NUMPAD0", 0x60u}, {"NUMPAD1", 0x61u}, {"NUMPAD2", 0x62u}, {"NUMPAD3", 0x63u},
        {"NUMPAD4", 0x64u}, {"NUMPAD5", 0x65u}, {"NUMPAD6", 0x66u}, {"NUMPAD7", 0x67u},
        {"NUMPAD8", 0x68u}, {"NUMPAD9", 0x69u},
        {"MULTIPLY", 0x6Au}, {"ADD", 0x6Bu}, {"SUBTRACT", 0x6Du}, {"DIVIDE", 0x6Fu},
        {"OEM_3", 0xC0u}, {"TILDE", 0xC0u}, {"GRAVE", 0xC0u},
    };
    for (const auto& nk : kNamed) {
        if (u == nk.name) {
            out_vk = nk.vk;
            out_canonical = nk.name;
            return true;
        }
    }
    return false;
}

bool parse_ini(std::string_view text, ModConfig& out) {
    ModConfig cfg{};

    // Strip optional UTF-8 BOM.
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = (end < text.size()) ? end + 1 : text.size();

        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') {
            continue;
        }

        // Strip trailing inline comments starting with ';' or '#'.
        const std::size_t semi = line.find(';');
        const std::size_t hash = line.find('#');
        const std::size_t cut = std::min(semi, hash);
        if (cut != std::string_view::npos) {
            line = trim(line.substr(0, cut));
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;

        const std::string key = to_lower(trim(line.substr(0, eq)));
        const std::string_view val = trim(line.substr(eq + 1));

        bool b = false;
        float f = 0.0f;
        if (key == "enabled" && parse_bool(val, b)) {
            cfg.enabled = b;
        } else if (key == "color_temp_removal" && parse_float(val, f)) {
            cfg.color.color_temp_removal = std::clamp(f, 0.0f, 1.0f);
        } else if (key == "color_tint_removal" && parse_float(val, f)) {
            cfg.color.color_tint_removal = std::clamp(f, 0.0f, 1.0f);
        } else if (key == "whiter_sunlight" && parse_float(val, f)) {
            cfg.color.whiter_sunlight = std::clamp(f, 0.0f, 1.0f);
        } else if (key == "temp_offset" && parse_float(val, f)) {
            cfg.color.temp_offset = std::clamp(f, -1.0f, 1.0f);
        } else if (key == "tint_offset" && parse_float(val, f)) {
            cfg.color.tint_offset = std::clamp(f, -1.0f, 1.0f);
        } else if (key == "instant_toggle" && parse_bool(val, b)) {
            cfg.instant_toggle = b;
        } else if (key == "toggle_key") {
            uint32_t vk = 0;
            std::string canon;
            if (parse_vk_name(val, vk, canon)) {
                cfg.toggle_vk = vk;
                cfg.toggle_key_name = std::move(canon);
            }
        }
    }

    out = std::move(cfg);
    return true;
}

std::string default_ini_text() {
    return
        "; NoYellowTint - Native VODKA Mod for GTA VI (1.0.2.1)\n"
        "; Edit and save this file while playing to reload settings live (no restart needed).\n"
        "\n"
        "[NoYellowTint]\n"
        "; Master switch (1 = active, 0 = vanilla colors)\n"
        "enabled = 1\n"
        "\n"
        "; How much of the game's warm yellow colour temperature filter to remove\n"
        "; 0.0 = vanilla yellow tint, 1.0 = fully neutral (0%..100% also accepted)\n"
        "color_temp_removal = 1.0\n"
        "\n"
        "; How much of the game's green/yellow colour temperature tint to remove\n"
        "; 0.0 = vanilla tint, 1.0 = fully neutral\n"
        "color_tint_removal = 1.0\n"
        "\n"
        "; Neutralize overly yellow midday sunlight while keeping sunrises/sunsets warm\n"
        "; and overcast/night lighting untouched (0.0 = vanilla sunlight, 1.0 = neutral white)\n"
        "whiter_sunlight = 0.75\n"
        "\n"
        "; Optional manual fine-tune offsets added after removal (-1.0 .. +1.0, 0.0 = neutral)\n"
        "; Use a tiny positive tint_offset (e.g. 0.05) if neutral greys feel slightly pinkish,\n"
        "; or a tiny negative temp_offset if you prefer slightly cooler tones.\n"
        "temp_offset = 0.0\n"
        "tint_offset = 0.0\n"
        "\n"
        "; Live before/after comparison toggle hotkey while the game window is focused.\n"
        "; VODKA reserves F5-F11, so F4 is free by default. Set to NONE to disable.\n"
        "toggle_key = F4\n"
        "\n"
        "; 1 = instant before/after flip when pressing toggle_key, 0 = smooth 1-2s fade\n"
        "instant_toggle = 1\n";
}

} // namespace nyt
