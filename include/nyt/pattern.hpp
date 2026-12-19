#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace nyt {

struct PatternByte {
    uint8_t value = 0;
    bool wildcard = false;
};

struct BytePattern {
    std::vector<PatternByte> bytes;
};

// Parses an IDA-style byte pattern like "55 41 57 ?? E8".
bool parse_pattern(std::string_view spec, BytePattern& out);

// Finds all offsets in `haystack` matching `pat` (up to `max_hits`, 0 = unlimited).
std::vector<std::size_t> scan_pattern(std::span<const uint8_t> haystack,
                                      const BytePattern& pat,
                                      std::size_t max_hits = 0);

// Finds a single unique match in `haystack`. Returns true iff exactly one match exists.
bool scan_unique(std::span<const uint8_t> haystack,
                 const BytePattern& pat,
                 std::size_t& out_offset);

// Standard RAGE lowercase Jenkins one-at-a-time 32-bit hash.
constexpr uint32_t joaat(std::string_view s) noexcept {
    uint32_t h = 0u;
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<unsigned char>(c + ('a' - 'A'));
        }
        h += c;
        h += (h << 10u);
        h ^= (h >> 6u);
    }
    h += (h << 3u);
    h ^= (h >> 11u);
    h += (h << 15u);
    return h;
}

// One entry in GTA VI's runtime timecycle variable name table (`*names`).
struct TimecycleVarName {
    uint32_t hash;
    uint32_t index;
};
static_assert(sizeof(TimecycleVarName) == 8u);

// Resolves each requested JOAAT hash to its float index in the timecycle frame array.
// Returns true iff every requested hash is found and its index < max_index.
bool resolve_var_indices(std::span<const TimecycleVarName> table,
                         std::span<const uint32_t> hashes,
                         uint32_t max_index,
                         std::span<uint32_t> out_indices) noexcept;

} // namespace nyt
