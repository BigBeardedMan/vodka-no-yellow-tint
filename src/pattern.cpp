#include "nyt/pattern.hpp"

#include <cctype>

namespace nyt {

namespace {

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

} // namespace

bool parse_pattern(std::string_view spec, BytePattern& out) {
    out.bytes.clear();
    std::size_t i = 0;
    while (i < spec.size()) {
        while (i < spec.size() && std::isspace(static_cast<unsigned char>(spec[i]))) {
            ++i;
        }
        if (i >= spec.size()) {
            break;
        }
        std::size_t start = i;
        while (i < spec.size() && !std::isspace(static_cast<unsigned char>(spec[i]))) {
            ++i;
        }
        const std::string_view tok = spec.substr(start, i - start);
        if (tok == "?" || tok == "??") {
            out.bytes.push_back(PatternByte{0, true});
        } else if (tok.size() == 2) {
            const int hi = hex_nibble(tok[0]);
            const int lo = hex_nibble(tok[1]);
            if (hi < 0 || lo < 0) {
                out.bytes.clear();
                return false;
            }
            out.bytes.push_back(PatternByte{static_cast<uint8_t>((hi << 4) | lo), false});
        } else {
            out.bytes.clear();
            return false;
        }
    }
    return !out.bytes.empty();
}

std::vector<std::size_t> scan_pattern(std::span<const uint8_t> haystack,
                                      const BytePattern& pat,
                                      std::size_t max_hits) {
    std::vector<std::size_t> hits;
    if (pat.bytes.empty() || haystack.size() < pat.bytes.size()) {
        return hits;
    }

    // Pick first concrete anchor byte for fast scanning.
    std::size_t anchor_idx = 0;
    bool has_anchor = false;
    for (std::size_t i = 0; i < pat.bytes.size(); ++i) {
        if (!pat.bytes[i].wildcard) {
            anchor_idx = i;
            has_anchor = true;
            break;
        }
    }

    const std::size_t limit = haystack.size() - pat.bytes.size();
    const uint8_t anchor_val = has_anchor ? pat.bytes[anchor_idx].value : 0;

    for (std::size_t pos = 0; pos <= limit; ++pos) {
        if (has_anchor && haystack[pos + anchor_idx] != anchor_val) {
            continue;
        }
        bool match = true;
        for (std::size_t j = 0; j < pat.bytes.size(); ++j) {
            if (!pat.bytes[j].wildcard && haystack[pos + j] != pat.bytes[j].value) {
                match = false;
                break;
            }
        }
        if (match) {
            hits.push_back(pos);
            if (max_hits != 0 && hits.size() >= max_hits) {
                break;
            }
        }
    }
    return hits;
}

bool scan_unique(std::span<const uint8_t> haystack,
                 const BytePattern& pat,
                 std::size_t& out_offset) {
    const auto hits = scan_pattern(haystack, pat, 2);
    if (hits.size() != 1) {
        return false;
    }
    out_offset = hits[0];
    return true;
}

bool resolve_var_indices(std::span<const TimecycleVarName> table,
                         std::span<const uint32_t> hashes,
                         uint32_t max_index,
                         std::span<uint32_t> out_indices) noexcept {
    if (hashes.size() != out_indices.size() || table.empty()) {
        return false;
    }
    for (std::size_t k = 0; k < hashes.size(); ++k) {
        bool found = false;
        for (const auto& entry : table) {
            if (entry.hash == hashes[k]) {
                if (entry.index >= max_index) {
                    return false;
                }
                out_indices[k] = entry.index;
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

} // namespace nyt
