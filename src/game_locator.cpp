#include "nyt/game_locator.hpp"
#include "nyt/pattern.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <sstream>
#include <vector>

namespace nyt {

namespace {

// Verified GTA VI Xbox Series 1.0.2.1 (`game_scarlett_master.exe`) identity.
constexpr uint32_t kBuild1021Timestamp = 0x6AF783D4u;
constexpr uint32_t kBuild1021ImageSize = 0x0B06D000u;
constexpr uint32_t kMinGameImageSize = 0x04000000u; // 64 MiB

// Known 1.0.2.1 fast-path RVAs (always byte-verified; full .text scan used as fallback).
constexpr uint32_t kFastLayersRva = 0x052A99C0u;
constexpr uint32_t kFastApplyRva = 0x052A9C70u;
constexpr uint32_t kFastRegisterRva = 0x01E0BC40u;

constexpr std::string_view kPatLayers =
    "55 41 57 41 56 41 55 41 54 56 57 53 B8 98 16 00 00 E8 ?? ?? ?? ?? 48 29 C4 48 8D AC 24 80 00 00 00";

constexpr std::string_view kPatApply =
    "56 85 C9 0F 8E ?? ?? ?? ?? C5 FA 10 05 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? "
    "89 C9 45 31 C0 4C 8D 0D ?? ?? ?? ?? 4C 8D 15 ?? ?? ?? ?? C5 F0 57 C9 "
    "48 C1 E1 02 48 8D 0C 49 C5 FA 5C C2 EB ?? C5 E2 59 DA C5 DA 59 E0 C5 DA 5F DB "
    "0F 1F 80 00 00 00 00 C4 81 7A 11 9C 99 80 24 00 00";

constexpr std::string_view kPatRegister =
    "56 57 53 48 83 EC 20 C6 05 ?? ?? ?? ?? 01 48 89 0D ?? ?? ?? ?? "
    "C5 F8 10 02 0F B7 15 ?? ?? ?? ?? C5 F8 11 05 ?? ?? ?? ?? "
    "66 81 FA ?? ?? 77 ?? 0F B7 15 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? "
    "0F B7 15 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 44 0F B7 05 ?? ?? ?? ?? "
    "BE 04 00 00 00 31 FF C6 05 ?? ?? ?? ?? 00 66 41 39 D0 74 ?? 49 89 C9 "
    "45 0F B7 D0 41 FF C0 48 8B 05 ?? ?? ?? ?? 66 44 89 05 ?? ?? ?? ?? "
    "8B 0C 31 48 83 C6 18 42 89 0C D0 42 89 7C D0 04";

constexpr std::array<uint8_t, 10> kExpectedGradePrologue = {
    0x48, 0x83, 0xEC, 0x78,
    0xC5, 0x78, 0x29, 0x4C, 0x24, 0x60
};

struct PeInfo {
    uint32_t timestamp = 0;
    uint32_t image_size = 0;
    uint32_t text_rva = 0;
    uint32_t text_size = 0;
    bool has_xbld = false;
};

bool is_exec_protect(DWORD p) noexcept {
    const DWORD base = p & 0xFFu;
    return base == PAGE_EXECUTE || base == PAGE_EXECUTE_READ ||
           base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
}

bool parse_pe64(const uint8_t* hdr, std::size_t len, PeInfo& out) noexcept {
    if (len < 0x200u || hdr[0] != 'M' || hdr[1] != 'Z') {
        return false;
    }
    uint32_t pe_off = 0;
    std::memcpy(&pe_off, hdr + 0x3Cu, sizeof(pe_off));
    if (pe_off < 0x40u || pe_off + 24u + 112u > len) {
        return false;
    }
    if (std::memcmp(hdr + pe_off, "PE\0\0", 4) != 0) {
        return false;
    }
    uint16_t machine = 0, nsec = 0, opt_sz = 0, magic = 0;
    uint32_t ts = 0, img_sz = 0;
    std::memcpy(&machine, hdr + pe_off + 4u, 2);
    std::memcpy(&nsec, hdr + pe_off + 6u, 2);
    std::memcpy(&ts, hdr + pe_off + 8u, 4);
    std::memcpy(&opt_sz, hdr + pe_off + 20u, 2);
    std::memcpy(&magic, hdr + pe_off + 24u, 2);
    if (machine != 0x8664u || magic != 0x020Bu || opt_sz < 112u || nsec == 0 || nsec > 64u) {
        return false;
    }
    std::memcpy(&img_sz, hdr + pe_off + 24u + 56u, 4);

    const std::size_t sec_off = static_cast<std::size_t>(pe_off) + 24u + opt_sz;
    if (sec_off + static_cast<std::size_t>(nsec) * 40u > len) {
        return false;
    }

    PeInfo info{};
    info.timestamp = ts;
    info.image_size = img_sz;
    for (uint16_t i = 0; i < nsec; ++i) {
        const uint8_t* s = hdr + sec_off + static_cast<std::size_t>(i) * 40u;
        uint32_t vsize = 0, vaddr = 0;
        std::memcpy(&vsize, s + 8u, 4);
        std::memcpy(&vaddr, s + 12u, 4);
        if (std::memcmp(s, ".text\0", 6) == 0 && info.text_rva == 0) {
            info.text_rva = vaddr;
            info.text_size = vsize;
        }
        if (std::memcmp(s, ".xbld\0", 6) == 0) {
            info.has_xbld = true;
        }
    }
    if (info.text_rva == 0 || info.text_size == 0) {
        return false;
    }
    out = info;
    return true;
}

bool match_pattern_at(uintptr_t addr, const BytePattern& pat) noexcept {
    std::vector<uint8_t> buf(pat.bytes.size());
    if (!safe_read(addr, buf.data(), buf.size())) {
        return false;
    }
    for (std::size_t i = 0; i < pat.bytes.size(); ++i) {
        if (!pat.bytes[i].wildcard && buf[i] != pat.bytes[i].value) {
            return false;
        }
    }
    return true;
}

// Scans `.text` safely in chunks via safe_read, returning true iff exactly 1 match exists.
bool scan_text_unique(uintptr_t text_base, uint32_t text_size,
                      const BytePattern& pat, uintptr_t& out_addr) {
    constexpr std::size_t kChunk = 4u * 1024u * 1024u;
    const std::size_t overlap = pat.bytes.size();
    std::vector<uint8_t> buf(kChunk + overlap);
    std::size_t match_count = 0;
    uintptr_t found = 0;

    std::size_t offset = 0;
    while (offset < text_size) {
        const std::size_t to_read = std::min<std::size_t>(kChunk + overlap, text_size - offset);
        if (to_read < pat.bytes.size()) break;
        if (safe_read(text_base + offset, buf.data(), to_read)) {
            const auto hits = scan_pattern(std::span<const uint8_t>(buf.data(), to_read), pat, 2);
            for (std::size_t h : hits) {
                const uintptr_t addr = text_base + offset + h;
                if (match_count == 0 || addr != found) {
                    found = addr;
                    ++match_count;
                    if (match_count > 1) return false;
                }
            }
        }
        offset += kChunk;
    }
    if (match_count == 1) {
        out_addr = found;
        return true;
    }
    return false;
}

bool resolve_rel32(uintptr_t disp_addr, uintptr_t& out_target) noexcept {
    int32_t disp = 0;
    if (!safe_read(disp_addr, &disp, sizeof(disp))) {
        return false;
    }
    out_target = static_cast<uintptr_t>(
        static_cast<int64_t>(disp_addr + 4u) + static_cast<int64_t>(disp));
    return true;
}

bool resolve_grade_from_layers(uintptr_t layers_addr, uintptr_t base, uint32_t image_size,
                               uintptr_t& out_grade, uintptr_t& out_smoothed_temp) noexcept {
    // Inside `layers`, look for:
    //   3D 1A 81 00 45  cmp eax, 0x4500811A
    //   74 <disp8>      je  call_grade
    // where call_grade is:
    //   E8 <rel32>      call grade
    std::array<uint8_t, 0x300> code{};
    if (!safe_read(layers_addr, code.data(), code.size())) {
        return false;
    }
    constexpr std::array<uint8_t, 6> kCmpJe = {0x3D, 0x1A, 0x81, 0x00, 0x45, 0x74};
    uintptr_t grade_addr = 0;
    for (std::size_t i = 0; i + 7u <= code.size(); ++i) {
        if (std::memcmp(code.data() + i, kCmpJe.data(), kCmpJe.size()) == 0) {
            const int8_t jrel = static_cast<int8_t>(code[i + 6u]);
            const int64_t call_off = static_cast<int64_t>(i + 7u) + static_cast<int64_t>(jrel);
            if (call_off >= 0 && static_cast<std::size_t>(call_off) + 5u <= code.size() &&
                code[static_cast<std::size_t>(call_off)] == 0xE8u) {
                uintptr_t tgt = 0;
                if (resolve_rel32(layers_addr + static_cast<std::size_t>(call_off) + 1u, tgt) &&
                    tgt > base && tgt < base + image_size) {
                    grade_addr = tgt;
                    break;
                }
            }
        }
    }
    if (grade_addr == 0) {
        return false;
    }

    // Verify grade's exact 10-byte prologue (`sub rsp, 78h; vmovaps [rsp+60h], xmm9`).
    std::array<uint8_t, 10> prol{};
    if (!safe_read(grade_addr, prol.data(), prol.size()) || prol != kExpectedGradePrologue) {
        return false;
    }
    out_grade = grade_addr;

    // Optional: locate smoothed [temp, tint] pair from `C5 FB 10 15 <rel32>` (`vmovsd xmm2, [rip+...]`).
    out_smoothed_temp = 0;
    std::array<uint8_t, 0x200> gcode{};
    if (safe_read(grade_addr, gcode.data(), gcode.size())) {
        constexpr std::array<uint8_t, 4> kVmovsdXmm2 = {0xC5, 0xFB, 0x10, 0x15};
        for (std::size_t i = 0; i + 8u <= gcode.size(); ++i) {
            if (std::memcmp(gcode.data() + i, kVmovsdXmm2.data(), kVmovsdXmm2.size()) == 0) {
                uintptr_t tgt = 0;
                if (resolve_rel32(grade_addr + i + 4u, tgt) &&
                    tgt > base && tgt + 8u <= base + image_size) {
                    out_smoothed_temp = tgt;
                    break;
                }
            }
        }
    }
    return true;
}

} // namespace

bool safe_read(uintptr_t addr, void* dst, std::size_t len) noexcept {
    if (addr == 0 || !dst || len == 0) {
        return false;
    }
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), dst, len, &got) != 0 &&
           got == len;
}

bool locate_game_addresses(GameAddresses& out, std::string& out_detail) {
    BytePattern pat_layers, pat_apply, pat_register;
    if (!parse_pattern(kPatLayers, pat_layers) ||
        !parse_pattern(kPatApply, pat_apply) ||
        !parse_pattern(kPatRegister, pat_register)) {
        out_detail = "internal error: failed to parse built-in patterns";
        return false;
    }

    const uintptr_t host_exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    uintptr_t addr = 0x10000u;
    constexpr uintptr_t kMaxAddr = 0x7FFFFFFF0000ull;

    std::array<uint8_t, 0x1000> hdr{};
    MEMORY_BASIC_INFORMATION mbi{};

    while (addr < kMaxAddr &&
           VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const uintptr_t reg_base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const std::size_t reg_size = mbi.RegionSize;
        if (reg_size == 0) break;
        const uintptr_t next_addr = reg_base + reg_size;

        if (mbi.State == MEM_COMMIT &&
            reg_base == reinterpret_cast<uintptr_t>(mbi.AllocationBase) &&
            reg_base != host_exe &&
            reg_size >= 0x1000u &&
            safe_read(reg_base, hdr.data(), hdr.size())) {
            PeInfo pe{};
            if (parse_pe64(hdr.data(), hdr.size(), pe) &&
                pe.image_size >= kMinGameImageSize &&
                ((pe.timestamp == kBuild1021Timestamp && pe.image_size == kBuild1021ImageSize) || pe.has_xbld)) {

                // Ensure .text is already mapped and executable (VODKA finished mapping).
                MEMORY_BASIC_INFORMATION tmbi{};
                if (VirtualQuery(reinterpret_cast<LPCVOID>(reg_base + pe.text_rva), &tmbi, sizeof(tmbi)) != sizeof(tmbi) ||
                    tmbi.State != MEM_COMMIT || !is_exec_protect(tmbi.Protect)) {
                    out_detail = "game image found, waiting for .text to become executable";
                    return false;
                }

                uintptr_t layers_addr = 0;
                uintptr_t apply_addr = 0;
                uintptr_t reg_addr = 0;

                // Fast path on verified 1.0.2.1 build, with full .text pattern scan fallback.
                const bool fast_ok =
                    (pe.timestamp == kBuild1021Timestamp && pe.image_size == kBuild1021ImageSize) &&
                    match_pattern_at(reg_base + kFastLayersRva, pat_layers) &&
                    match_pattern_at(reg_base + kFastApplyRva, pat_apply) &&
                    match_pattern_at(reg_base + kFastRegisterRva, pat_register);

                if (fast_ok) {
                    layers_addr = reg_base + kFastLayersRva;
                    apply_addr = reg_base + kFastApplyRva;
                    reg_addr = reg_base + kFastRegisterRva;
                } else {
                    const uintptr_t text_base = reg_base + pe.text_rva;
                    if (!scan_text_unique(text_base, pe.text_size, pat_layers, layers_addr) ||
                        !scan_text_unique(text_base, pe.text_size, pat_apply, apply_addr) ||
                        !scan_text_unique(text_base, pe.text_size, pat_register, reg_addr)) {
                        out_detail = "game image found, but timecycle patterns did not match this build";
                        return false;
                    }
                }

                uintptr_t grade_addr = 0;
                uintptr_t smoothed_addr = 0;
                if (!resolve_grade_from_layers(layers_addr, reg_base, pe.image_size, grade_addr, smoothed_addr)) {
                    out_detail = "resolved layers function, but could not verify grade target inside it";
                    return false;
                }

                uintptr_t frame_owner = 0;
                uintptr_t names_ptr = 0;
                uintptr_t name_count = 0;
                if (!resolve_rel32(apply_addr + 0x20u, frame_owner) ||
                    !resolve_rel32(reg_addr + 0x77u, names_ptr) ||
                    !resolve_rel32(reg_addr + 0x52u, name_count)) {
                    out_detail = "failed to resolve RIP-relative timecycle globals";
                    return false;
                }
                const uintptr_t frame_array = frame_owner + 0x2480u;
                const uintptr_t img_end = reg_base + pe.image_size;
                if (frame_array <= reg_base || frame_array + 4u > img_end || (frame_array & 3u) != 0u ||
                    names_ptr <= reg_base || names_ptr + sizeof(void*) > img_end ||
                    name_count <= reg_base || name_count + sizeof(uint16_t) > img_end) {
                    out_detail = "resolved timecycle globals fell outside the game image";
                    return false;
                }

                out = GameAddresses{};
                out.image_base = reg_base;
                out.image_size = pe.image_size;
                out.timestamp = pe.timestamp;
                out.layers_fn = layers_addr;
                out.grade_fn = grade_addr;
                out.frame_array = frame_array;
                out.names_ptr = names_ptr;
                out.name_count = name_count;
                out.smoothed_temp = smoothed_addr;

                std::ostringstream ss;
                ss << "located game image at 0x" << std::hex << reg_base
                   << " (ts=0x" << pe.timestamp << ", size=0x" << pe.image_size
                   << ", mode=" << (fast_ok ? "verified-1.0.2.1" : "pattern-scan") << ")";
                out_detail = ss.str();
                return true;
            }
        }

        if (next_addr <= addr) break;
        addr = next_addr;
    }

    out_detail = "waiting for GTA VI image to be mapped by VODKA";
    return false;
}

} // namespace nyt
