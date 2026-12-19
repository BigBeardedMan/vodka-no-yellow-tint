#include "nyt/color_math.hpp"
#include "nyt/config.hpp"
#include "nyt/near_hook.hpp"
#include "nyt/pattern.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(x) check(static_cast<bool>(x), #x, __LINE__)

void test_joaat() {
    CHECK(nyt::joaat("light_dir_col_r") == 0xEB32E536u);
    CHECK(nyt::joaat("light_dir_col_g") == 0x53D5B682u);
    CHECK(nyt::joaat("light_dir_col_b") == 0x0E172B06u);
    CHECK(nyt::joaat("color_temperature_target") == 0x9130F059u);
    CHECK(nyt::joaat("color_temperature_tint") == 0x9C27E2F7u);
    CHECK(nyt::joaat("COLOR_TEMPERATURE_TARGET") == 0x9130F059u);
}

void test_color_temperature() {
    nyt::ColorConfig cfg{};
    cfg.color_temp_removal = 1.0f;
    cfg.color_tint_removal = 1.0f;

    auto res = nyt::adjust_color_temperature(0.85f, 0.25f, cfg);
    CHECK(std::fabs(res.temperature) < 1e-6f);
    CHECK(std::fabs(res.tint) < 1e-6f);

    cfg.color_temp_removal = 0.5f;
    cfg.color_tint_removal = 0.25f;
    cfg.tint_offset = 0.05f;
    res = nyt::adjust_color_temperature(0.80f, 0.40f, cfg);
    CHECK(std::fabs(res.temperature - 0.40f) < 1e-6f);
    CHECK(std::fabs(res.tint - 0.35f) < 1e-6f);

    // Non-finite values stay untouched
    const float nan = std::numeric_limits<float>::quiet_NaN();
    res = nyt::adjust_color_temperature(nan, 0.2f, cfg);
    CHECK(std::isnan(res.temperature));
}

void test_whiten_sunlight() {
    const std::array<float, 3> noon = {0.89f, 0.675f, 0.392f};
    CHECK(nyt::whiten_sunlight(noon, 0.0f) == noon);

    for (float s : {0.25f, 0.5f, 0.75f, 1.0f}) {
        const auto out = nyt::whiten_sunlight(noon, s);
        CHECK(std::fabs(nyt::luma(out) - nyt::luma(noon)) < 1e-4f);
        CHECK(out[2] > noon[2] && out[0] < noon[0]);
        CHECK(out[0] >= out[1] && out[1] >= out[2]);
    }

    const auto full = nyt::whiten_sunlight(noon, 1.0f);
    CHECK(std::fabs(full[2] / full[0] - 0.90f) < 1e-3f);

    // Cool/neutral/zero/NaN lights remain bit-identical
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (std::array<float, 3> cool : {
             std::array<float, 3>{0.5f, 0.6f, 0.9f},
             std::array<float, 3>{1.0f, 1.0f, 1.0f},
             std::array<float, 3>{0.0f, 0.0f, 0.0f},
             std::array<float, 3>{nan, 0.5f, 0.1f},
         }) {
        const auto out = nyt::whiten_sunlight(cool, 1.0f);
        for (int i = 0; i < 3; ++i) {
            CHECK(std::bit_cast<uint32_t>(out[i]) == std::bit_cast<uint32_t>(cool[i]));
        }
    }

    // Low orange sunset keeps its warm hue
    const auto sunset = nyt::whiten_sunlight({1.0f, 0.35f, 0.05f}, 1.0f);
    CHECK(sunset[2] / sunset[0] < 0.35f && sunset[1] / sunset[0] < 0.65f);
}

void test_config_and_vk() {
    nyt::ModConfig cfg{};
    CHECK(nyt::parse_ini(nyt::default_ini_text(), cfg));
    CHECK(cfg.enabled == true);
    CHECK(std::fabs(cfg.color.color_temp_removal - 1.0f) < 1e-6f);
    CHECK(std::fabs(cfg.color.color_tint_removal - 1.0f) < 1e-6f);
    CHECK(std::fabs(cfg.color.whiter_sunlight - 0.75f) < 1e-6f);
    CHECK(cfg.toggle_vk == 0x73u);
    CHECK(cfg.toggle_key_name == "F4");
    CHECK(cfg.instant_toggle == true);

    const std::string custom =
        "\xEF\xBB\xBF[NoYellowTint]\r\n"
        "enabled = off\r\n"
        "color_temp_removal = 80% ; inline comment\r\n"
        "color_tint_removal = 0.60\r\n"
        "whiter_sunlight = 150% # clamped to 1.0\r\n"
        "temp_offset = -0.10\r\n"
        "tint_offset = 0.05\r\n"
        "toggle_key = insert\r\n"
        "instant_toggle = false\r\n";
    CHECK(nyt::parse_ini(custom, cfg));
    CHECK(cfg.enabled == false);
    CHECK(std::fabs(cfg.color.color_temp_removal - 0.80f) < 1e-6f);
    CHECK(std::fabs(cfg.color.color_tint_removal - 0.60f) < 1e-6f);
    CHECK(std::fabs(cfg.color.whiter_sunlight - 1.0f) < 1e-6f);
    CHECK(std::fabs(cfg.color.temp_offset - (-0.10f)) < 1e-6f);
    CHECK(std::fabs(cfg.color.tint_offset - 0.05f) < 1e-6f);
    CHECK(cfg.toggle_vk == 0x2Du);
    CHECK(cfg.toggle_key_name == "INSERT");
    CHECK(cfg.instant_toggle == false);

    uint32_t vk = 0;
    std::string canon;
    CHECK(nyt::parse_vk_name("u", vk, canon) && vk == 'U' && canon == "U");
    CHECK(nyt::parse_vk_name("none", vk, canon) && vk == 0 && canon == "NONE");
    CHECK(nyt::parse_vk_name("0x7B", vk, canon) && vk == 0x7Bu);
    CHECK(!nyt::parse_vk_name("NOT_A_KEY", vk, canon));
}

void test_pattern_and_table() {
    nyt::BytePattern pat;
    CHECK(nyt::parse_pattern("55 41 ?? 41 56", pat));
    const std::vector<uint8_t> data = {0x00, 0x55, 0x41, 0x57, 0x41, 0x56, 0x90};
    std::size_t off = 0;
    CHECK(nyt::scan_unique(data, pat, off) && off == 1u);

    const std::vector<uint8_t> dup = {0x55, 0x41, 0x01, 0x41, 0x56, 0x55, 0x41, 0x02, 0x41, 0x56};
    CHECK(!nyt::scan_unique(dup, pat, off));

    const std::array<nyt::TimecycleVarName, 3> table = {{
        {nyt::joaat("color_temperature_target"), 1137u},
        {nyt::joaat("color_temperature_tint"), 1139u},
        {nyt::joaat("light_dir_col_r"), 0u},
    }};
    const std::array<uint32_t, 2> wanted = {
        nyt::joaat("color_temperature_target"),
        nyt::joaat("color_temperature_tint"),
    };
    std::array<uint32_t, 2> out{};
    CHECK(nyt::resolve_var_indices(table, wanted, 1407u, out));
    CHECK(out[0] == 1137u && out[1] == 1139u);
    CHECK(!nyt::resolve_var_indices(table, wanted, 1000u, out)); // out-of-bounds index rejected
}

// Live x64 NearHook test using the EXACT 5-byte `layers` prologue and 10-byte `grade` prologue!
std::atomic<void*> g_test_orig_layers{nullptr};
std::atomic<void*> g_test_orig_grade{nullptr};
int g_layers_pass_seen = -1;
int g_grade_pre_hits = 0;
uint32_t g_synth_layers_calls = 0;
uint32_t g_synth_grade_calls = 0;

void __fastcall test_detour_layers(uint32_t pass) {
    using Fn = void(__fastcall*)(uint32_t);
    auto orig = reinterpret_cast<Fn>(g_test_orig_layers.load(std::memory_order_acquire));
    orig(pass);
    g_layers_pass_seen = static_cast<int>(pass);
}

void __fastcall test_detour_grade() {
    using Fn = void(__fastcall*)();
    ++g_grade_pre_hits;
    auto orig = reinterpret_cast<Fn>(g_test_orig_grade.load(std::memory_order_acquire));
    orig();
}

void test_near_hook_live_x64() {
    void* page = VirtualAlloc(nullptr, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    CHECK(page != nullptr);
    if (!page) return;
    auto* code = static_cast<uint8_t*>(page);
    std::memset(code, 0xCC, 0x1000u);

    // Function 1 at +0x00: exact 5-byte `layers` prologue (`push rbp; push r15; push r14`)
    // Increments g_synth_layers_calls by (ecx + 1), pops regs, returns.
    //   55             push rbp
    //   41 57          push r15
    //   41 56          push r14
    //   48 B8 <addr>   mov rax, &g_synth_layers_calls
    //   8D 51 01       lea edx, [rcx+1]
    //   01 10          add [rax], edx
    //   41 5E          pop r14
    //   41 5F          pop r15
    //   5D             pop rbp
    //   C3             ret
    uint8_t* fn1 = code + 0x00;
    const uintptr_t p_layers_cnt = reinterpret_cast<uintptr_t>(&g_synth_layers_calls);
    std::size_t n = 0;
    const uint8_t fn1_head[] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x48, 0xB8};
    std::memcpy(fn1 + n, fn1_head, sizeof(fn1_head)); n += sizeof(fn1_head);
    std::memcpy(fn1 + n, &p_layers_cnt, 8); n += 8;
    const uint8_t fn1_tail[] = {0x8D, 0x51, 0x01, 0x01, 0x10, 0x41, 0x5E, 0x41, 0x5F, 0x5D, 0xC3};
    std::memcpy(fn1 + n, fn1_tail, sizeof(fn1_tail));

    // Function 2 at +0x80: exact 10-byte `grade` prologue (`sub rsp, 78h; vmovaps [rsp+60h], xmm9`)
    // Increments g_synth_grade_calls, restores xmm9, add rsp, 78h, ret.
    //   48 83 EC 78             sub rsp, 78h
    //   C5 78 29 4C 24 60       vmovaps [rsp+60h], xmm9
    //   48 B8 <addr>            mov rax, &g_synth_grade_calls
    //   FF 00                   inc dword ptr [rax]
    //   C5 78 28 4C 24 60       vmovaps xmm9, [rsp+60h]
    //   48 83 C4 78             add rsp, 78h
    //   C3                      ret
    uint8_t* fn2 = code + 0x80;
    const uintptr_t p_grade_cnt = reinterpret_cast<uintptr_t>(&g_synth_grade_calls);
    n = 0;
    const uint8_t fn2_head[] = {
        0x48, 0x83, 0xEC, 0x78,
        0xC5, 0x78, 0x29, 0x4C, 0x24, 0x60,
        0x48, 0xB8
    };
    std::memcpy(fn2 + n, fn2_head, sizeof(fn2_head)); n += sizeof(fn2_head);
    std::memcpy(fn2 + n, &p_grade_cnt, 8); n += 8;
    const uint8_t fn2_tail[] = {
        0xFF, 0x00,
        0xC5, 0x78, 0x28, 0x4C, 0x24, 0x60,
        0x48, 0x83, 0xC4, 0x78,
        0xC3
    };
    std::memcpy(fn2 + n, fn2_tail, sizeof(fn2_tail));

    DWORD old_prot = 0;
    CHECK(VirtualProtect(page, 0x1000u, PAGE_EXECUTE_READ, &old_prot) != 0);
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);

    auto call_layers = reinterpret_cast<void(__fastcall*)(uint32_t)>(fn1);
    auto call_grade = reinterpret_cast<void(__fastcall*)()>(fn2);

    // Baseline unhooked call
    call_layers(1u);
    call_grade();
    CHECK(g_synth_layers_calls == 2u);
    CHECK(g_synth_grade_calls == 1u);
    CHECK(g_layers_pass_seen == -1);
    CHECK(g_grade_pre_hits == 0);

    // Install both NearHooks
    const std::array<uint8_t, 5> prol1 = {0x55, 0x41, 0x57, 0x41, 0x56};
    const std::array<uint8_t, 10> prol2 = {0x48, 0x83, 0xEC, 0x78, 0xC5, 0x78, 0x29, 0x4C, 0x24, 0x60};
    nyt::NearHook h1, h2;
    std::string err;
    CHECK(h1.install(fn1, reinterpret_cast<void*>(&test_detour_layers), prol1, &g_test_orig_layers, &err));
    CHECK(h2.install(fn2, reinterpret_cast<void*>(&test_detour_grade), prol2, &g_test_orig_grade, &err));

    call_layers(0u);
    CHECK(g_synth_layers_calls == 3u && g_layers_pass_seen == 0);
    call_layers(1u);
    CHECK(g_synth_layers_calls == 5u && g_layers_pass_seen == 1);
    call_grade();
    CHECK(g_synth_grade_calls == 2u && g_grade_pre_hits == 1);

    // Uninstall and verify clean restoration
    CHECK(h1.uninstall());
    CHECK(h2.uninstall());
    g_layers_pass_seen = -1;
    call_layers(1u);
    call_grade();
    CHECK(g_synth_layers_calls == 7u && g_layers_pass_seen == -1);
    CHECK(g_synth_grade_calls == 3u && g_grade_pre_hits == 1);

    VirtualFree(page, 0, MEM_RELEASE);
}

} // namespace

int main() {
    test_joaat();
    test_color_temperature();
    test_whiten_sunlight();
    test_config_and_vk();
    test_pattern_and_table();
    test_near_hook_live_x64();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "%d TEST(S) FAILED\n", g_failures);
    return 1;
}
