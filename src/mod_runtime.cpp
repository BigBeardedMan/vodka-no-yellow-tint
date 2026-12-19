#include "nyt/mod_runtime.hpp"
#include "nyt/color_math.hpp"
#include "nyt/config.hpp"
#include "nyt/game_locator.hpp"
#include "nyt/logger.hpp"
#include "nyt/near_hook.hpp"
#include "nyt/pattern.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace nyt {

namespace {

// Exact verified prologues in GTA VI 1.0.2.1 (`game_scarlett_master.exe`):
//   layers (0x52A99C0): push rbp; push r15; push r14 (5 bytes, exact instruction boundary)
//   grade  (0x0496BF0): sub rsp, 78h; vmovaps [rsp+60h], xmm9 (10 bytes, exact instruction boundary)
constexpr std::array<uint8_t, 5> kLayersPrologue = {0x55, 0x41, 0x57, 0x41, 0x56};
constexpr std::array<uint8_t, 10> kGradePrologue = {
    0x48, 0x83, 0xEC, 0x78,
    0xC5, 0x78, 0x29, 0x4C, 0x24, 0x60
};

// The 8 timecycle variable JOAAT32 hashes resolved from the game's live name table:
//   [0..2] light_dir_col_r / _g / _b (primary directional sunlight RGB)
//   [3..5] secondary directional light RGB
//   [6]    color_temperature_target
//   [7]    color_temperature_tint
constexpr std::array<uint32_t, 8> kVarHashes = {
    joaat("light_dir_col_r"),          // 0xEB32E536
    joaat("light_dir_col_g"),          // 0x53D5B682
    joaat("light_dir_col_b"),          // 0x0E172B06
    0x77B1B6BCu,                       // secondary directional light R
    0xD64A73F0u,                       // secondary directional light G
    0x559AF293u,                       // secondary directional light B
    joaat("color_temperature_target"), // 0x9130F059
    joaat("color_temperature_tint"),   // 0x9C27E2F7
};
static_assert(kVarHashes[0] == 0xEB32E536u);
static_assert(kVarHashes[1] == 0x53D5B682u);
static_assert(kVarHashes[2] == 0x0E172B06u);
static_assert(kVarHashes[6] == 0x9130F059u);
static_assert(kVarHashes[7] == 0x9C27E2F7u);

constexpr uint16_t kMaxNameTableCount = 8192u;
constexpr uint64_t kTelemetryEveryFrames = 18000u; // ~5 minutes at 60 FPS

struct RuntimeState {
    HANDLE stop_event = nullptr;
    HANDLE worker_thread = nullptr;
    std::atomic<bool> stopping{false};

    wchar_t raw_dll_path[MAX_PATH * 4]{};
    std::filesystem::path mod_dir;
    std::filesystem::path ini_path;
    FILETIME last_ini_mtime{};
    bool has_ini_mtime = false;

    // Published lock-free config read by per-frame hooks.
    std::atomic<bool> active{true};
    std::atomic<uint32_t> temp_rem_bits{std::bit_cast<uint32_t>(1.0f)};
    std::atomic<uint32_t> tint_rem_bits{std::bit_cast<uint32_t>(1.0f)};
    std::atomic<uint32_t> sun_str_bits{std::bit_cast<uint32_t>(0.75f)};
    std::atomic<uint32_t> temp_off_bits{std::bit_cast<uint32_t>(0.0f)};
    std::atomic<uint32_t> tint_off_bits{std::bit_cast<uint32_t>(0.0f)};
    std::atomic<bool> instant_toggle{true};
    std::atomic<bool> snap_requested{true};

    // Hotkey state (worker thread only).
    ModConfig config{};
    bool compare_vanilla = false;
    bool key_was_down = false;

    // Resolved game cells (published with release before hooks are installed).
    std::array<volatile uint32_t*, 8> var_cells{};
    volatile uint32_t* smoothed_temp_cell = nullptr;
    volatile uint32_t* smoothed_tint_cell = nullptr;

    NearHook grade_hook;
    NearHook layers_hook;
    std::atomic<void*> orig_grade{nullptr};
    std::atomic<void*> orig_layers{nullptr};
    std::atomic<bool> hooks_ready{false};

    // Lightweight live telemetry snapshot (written by hook thread, read/logged by worker thread).
    std::atomic<uint64_t> frame_counter{0};
    std::atomic<uint32_t> last_orig_temp{0};
    std::atomic<uint32_t> last_orig_tint{0};
    std::atomic<uint32_t> last_new_temp{0};
    std::atomic<uint32_t> last_new_tint{0};
    std::atomic<uint32_t> last_orig_sun_r{0};
    std::atomic<uint32_t> last_orig_sun_g{0};
    std::atomic<uint32_t> last_orig_sun_b{0};
    std::atomic<uint32_t> last_new_sun_r{0};
    std::atomic<uint32_t> last_new_sun_g{0};
    std::atomic<uint32_t> last_new_sun_b{0};
};

RuntimeState g_rt;

inline float read_cell_f32(volatile uint32_t* cell) noexcept {
    return std::bit_cast<float>(*cell);
}

inline void write_cell_f32(volatile uint32_t* cell, float val) noexcept {
    *cell = std::bit_cast<uint32_t>(val);
}

inline ColorConfig load_atomic_color_cfg() noexcept {
    ColorConfig c{};
    c.color_temp_removal = std::bit_cast<float>(g_rt.temp_rem_bits.load(std::memory_order_relaxed));
    c.color_tint_removal = std::bit_cast<float>(g_rt.tint_rem_bits.load(std::memory_order_relaxed));
    c.whiter_sunlight = std::bit_cast<float>(g_rt.sun_str_bits.load(std::memory_order_relaxed));
    c.temp_offset = std::bit_cast<float>(g_rt.temp_off_bits.load(std::memory_order_relaxed));
    c.tint_offset = std::bit_cast<float>(g_rt.tint_off_bits.load(std::memory_order_relaxed));
    return c;
}

void publish_config(bool request_snap) noexcept {
    const bool eff_active = g_rt.config.enabled && !g_rt.compare_vanilla;
    g_rt.temp_rem_bits.store(std::bit_cast<uint32_t>(g_rt.config.color.color_temp_removal), std::memory_order_relaxed);
    g_rt.tint_rem_bits.store(std::bit_cast<uint32_t>(g_rt.config.color.color_tint_removal), std::memory_order_relaxed);
    g_rt.sun_str_bits.store(std::bit_cast<uint32_t>(g_rt.config.color.whiter_sunlight), std::memory_order_relaxed);
    g_rt.temp_off_bits.store(std::bit_cast<uint32_t>(g_rt.config.color.temp_offset), std::memory_order_relaxed);
    g_rt.tint_off_bits.store(std::bit_cast<uint32_t>(g_rt.config.color.tint_offset), std::memory_order_relaxed);
    g_rt.instant_toggle.store(g_rt.config.instant_toggle, std::memory_order_relaxed);
    g_rt.active.store(eff_active, std::memory_order_release);
    if (request_snap && g_rt.config.instant_toggle) {
        g_rt.snap_requested.store(true, std::memory_order_release);
    }
}

// Detour for `grade()` (`title + 0x496BF0`, 0 args, void return).
// Runs right before the game smooths color_temperature_target and color_temperature_tint
// into the post-processing shader uniforms.
void __fastcall hook_grade() noexcept {
    using GradeFn = void(__fastcall*)();
    if (g_rt.hooks_ready.load(std::memory_order_acquire)) {
        const float orig_temp = read_cell_f32(g_rt.var_cells[6]);
        const float orig_tint = read_cell_f32(g_rt.var_cells[7]);
        g_rt.last_orig_temp.store(std::bit_cast<uint32_t>(orig_temp), std::memory_order_relaxed);
        g_rt.last_orig_tint.store(std::bit_cast<uint32_t>(orig_tint), std::memory_order_relaxed);

        float target_temp = orig_temp;
        float target_tint = orig_tint;
        if (g_rt.active.load(std::memory_order_acquire)) {
            const ColorConfig cfg = load_atomic_color_cfg();
            const ColorTempPair adj = adjust_color_temperature(orig_temp, orig_tint, cfg);
            target_temp = adj.temperature;
            target_tint = adj.tint;
            write_cell_f32(g_rt.var_cells[6], target_temp);
            write_cell_f32(g_rt.var_cells[7], target_tint);
        }

        g_rt.last_new_temp.store(std::bit_cast<uint32_t>(target_temp), std::memory_order_relaxed);
        g_rt.last_new_tint.store(std::bit_cast<uint32_t>(target_tint), std::memory_order_relaxed);

        if (g_rt.snap_requested.exchange(false, std::memory_order_acq_rel)) {
            if (g_rt.smoothed_temp_cell && g_rt.smoothed_tint_cell &&
                std::isfinite(target_temp) && std::isfinite(target_tint)) {
                write_cell_f32(g_rt.smoothed_temp_cell, target_temp);
                write_cell_f32(g_rt.smoothed_tint_cell, target_tint);
            }
        }
    }

    auto orig = reinterpret_cast<GradeFn>(g_rt.orig_grade.load(std::memory_order_acquire));
    if (orig) {
        orig();
    }
}

// Detour for `layers(uint32_t pass)` (`title + 0x52A99C0`, 1 arg in ecx, void return).
// Runs after pass 1 finishes applying all timecycle modifiers onto the active frame array.
void __fastcall hook_layers(uint32_t pass) noexcept {
    using LayersFn = void(__fastcall*)(uint32_t);
    auto orig = reinterpret_cast<LayersFn>(g_rt.orig_layers.load(std::memory_order_acquire));
    if (orig) {
        orig(pass);
    }

    if (pass != 1u || !g_rt.hooks_ready.load(std::memory_order_acquire)) {
        return;
    }

    const std::array<float, 3> sun0 = {
        read_cell_f32(g_rt.var_cells[0]),
        read_cell_f32(g_rt.var_cells[1]),
        read_cell_f32(g_rt.var_cells[2]),
    };
    g_rt.last_orig_sun_r.store(std::bit_cast<uint32_t>(sun0[0]), std::memory_order_relaxed);
    g_rt.last_orig_sun_g.store(std::bit_cast<uint32_t>(sun0[1]), std::memory_order_relaxed);
    g_rt.last_orig_sun_b.store(std::bit_cast<uint32_t>(sun0[2]), std::memory_order_relaxed);

    std::array<float, 3> out0 = sun0;
    if (g_rt.active.load(std::memory_order_acquire)) {
        const float sun_str = std::bit_cast<float>(g_rt.sun_str_bits.load(std::memory_order_relaxed));
        if (sun_str > 0.0f) {
            out0 = whiten_sunlight(sun0, sun_str);
            write_cell_f32(g_rt.var_cells[0], out0[0]);
            write_cell_f32(g_rt.var_cells[1], out0[1]);
            write_cell_f32(g_rt.var_cells[2], out0[2]);

            const std::array<float, 3> sun1 = {
                read_cell_f32(g_rt.var_cells[3]),
                read_cell_f32(g_rt.var_cells[4]),
                read_cell_f32(g_rt.var_cells[5]),
            };
            const auto out1 = whiten_sunlight(sun1, sun_str);
            write_cell_f32(g_rt.var_cells[3], out1[0]);
            write_cell_f32(g_rt.var_cells[4], out1[1]);
            write_cell_f32(g_rt.var_cells[5], out1[2]);
        }
    }

    g_rt.last_new_sun_r.store(std::bit_cast<uint32_t>(out0[0]), std::memory_order_relaxed);
    g_rt.last_new_sun_g.store(std::bit_cast<uint32_t>(out0[1]), std::memory_order_relaxed);
    g_rt.last_new_sun_b.store(std::bit_cast<uint32_t>(out0[2]), std::memory_order_relaxed);
    g_rt.frame_counter.fetch_add(1u, std::memory_order_relaxed);
}

bool get_file_mtime(const std::filesystem::path& path, FILETIME& out) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    out = fad.ftLastWriteTime;
    return true;
}

void log_config(const char* prefix) {
    char buf[320];
    std::snprintf(buf, sizeof(buf),
                  "%s enabled=%d temp_removal=%.2f tint_removal=%.2f whiter_sunlight=%.2f "
                  "temp_offset=%.2f tint_offset=%.2f toggle_key=%s instant_toggle=%d",
                  prefix,
                  g_rt.config.enabled ? 1 : 0,
                  g_rt.config.color.color_temp_removal,
                  g_rt.config.color.color_tint_removal,
                  g_rt.config.color.whiter_sunlight,
                  g_rt.config.color.temp_offset,
                  g_rt.config.color.tint_offset,
                  g_rt.config.toggle_key_name.c_str(),
                  g_rt.config.instant_toggle ? 1 : 0);
    Logger::instance().info(buf);
}

void ensure_and_load_ini(bool is_reload) {
    if (!std::filesystem::exists(g_rt.ini_path)) {
        std::ofstream out(g_rt.ini_path, std::ios::out | std::ios::trunc);
        if (out.is_open()) {
            out << default_ini_text();
            out.close();
            Logger::instance().info("created default NoYellowTint.ini");
        }
    }

    std::ifstream in(g_rt.ini_path, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        if (!is_reload) {
            Logger::instance().warn("could not open NoYellowTint.ini; using built-in defaults");
            publish_config(true);
            log_config("config (defaults):");
        }
        return;
    }

    std::ostringstream ss;
    ss << in.rdbuf();
    parse_ini(ss.str(), g_rt.config);
    g_rt.has_ini_mtime = get_file_mtime(g_rt.ini_path, g_rt.last_ini_mtime);
    publish_config(true);
    log_config(is_reload ? "config hot-reloaded:" : "config loaded:");
}

bool is_game_window_foreground() noexcept {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == GetCurrentProcessId();
}

void log_telemetry(const char* label) {
    char buf[320];
    std::snprintf(
        buf, sizeof(buf),
        "%s active=%d temp=%.3f->%.3f tint=%.3f->%.3f sun=(%.3f,%.3f,%.3f)->(%.3f,%.3f,%.3f) frames=%llu",
        label,
        g_rt.active.load(std::memory_order_relaxed) ? 1 : 0,
        std::bit_cast<float>(g_rt.last_orig_temp.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_new_temp.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_orig_tint.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_new_tint.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_orig_sun_r.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_orig_sun_g.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_orig_sun_b.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_new_sun_r.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_new_sun_g.load(std::memory_order_relaxed)),
        std::bit_cast<float>(g_rt.last_new_sun_b.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_rt.frame_counter.load(std::memory_order_relaxed)));
    Logger::instance().info(buf);
}

bool wait_ms(DWORD ms) noexcept {
    if (!g_rt.stop_event) {
        Sleep(ms);
        return !g_rt.stopping.load(std::memory_order_acquire);
    }
    return WaitForSingleObject(g_rt.stop_event, ms) == WAIT_TIMEOUT &&
           !g_rt.stopping.load(std::memory_order_acquire);
}

DWORD WINAPI worker_main(LPVOID) {
    if (g_rt.raw_dll_path[0] != L'\0') {
        g_rt.mod_dir = std::filesystem::path(g_rt.raw_dll_path).parent_path();
    } else {
        g_rt.mod_dir = std::filesystem::current_path();
    }
    g_rt.ini_path = g_rt.mod_dir / "NoYellowTint.ini";

    Logger::instance().init(g_rt.mod_dir / "NoYellowTint.log");
    Logger::instance().info("NoYellowTint v1.0.0 starting (native VODKA mod for GTA VI 1.0.2.1)");
    ensure_and_load_ini(false);

    // Phase 1: Wait for VODKA to map game_scarlett_master.exe into the process.
    GameAddresses addrs{};
    std::string detail;
    std::string last_detail;
    while (!g_rt.stopping.load(std::memory_order_acquire)) {
        if (locate_game_addresses(addrs, detail)) {
            Logger::instance().info(detail);
            break;
        }
        if (detail != last_detail) {
            Logger::instance().info(detail);
            last_detail = detail;
        }
        if (!wait_ms(250)) {
            return 0;
        }
    }

    // Phase 2: Wait for the game to populate its runtime timecycle variable name table.
    // Waiting until the table is populated guarantees VODKA has finished relocating/hooking
    // the title and the game has initialized its timecycle subsystem.
    std::array<uint32_t, 8> indices{};
    bool resolved = false;
    while (!g_rt.stopping.load(std::memory_order_acquire)) {
        uintptr_t table_ptr = 0;
        uint16_t count = 0;
        if (safe_read(addrs.names_ptr, &table_ptr, sizeof(table_ptr)) &&
            safe_read(addrs.name_count, &count, sizeof(count)) &&
            table_ptr != 0 && count > 0 && count <= kMaxNameTableCount) {
            std::vector<TimecycleVarName> table(count);
            if (safe_read(table_ptr, table.data(), table.size() * sizeof(TimecycleVarName))) {
                const uint32_t frame_cap = static_cast<uint32_t>(
                    (addrs.image_base + addrs.image_size - addrs.frame_array) / sizeof(float));
                if (resolve_var_indices(table, kVarHashes, frame_cap, indices)) {
                    resolved = true;
                    char msg[256];
                    std::snprintf(msg, sizeof(msg),
                                  "resolved all 8 timecycle vars from live table (%u entries): "
                                  "sun=[%u,%u,%u] sun2=[%u,%u,%u] temp=%u tint=%u",
                                  static_cast<unsigned>(count),
                                  indices[0], indices[1], indices[2],
                                  indices[3], indices[4], indices[5],
                                  indices[6], indices[7]);
                    Logger::instance().info(msg);
                    break;
                }
                Logger::instance().warn("timecycle name table present, but expected variable hashes were not found; mod inactive");
                return 0;
            }
        }
        if (!wait_ms(250)) {
            return 0;
        }
    }
    if (!resolved) {
        return 0;
    }

    for (std::size_t i = 0; i < 8u; ++i) {
        g_rt.var_cells[i] = reinterpret_cast<volatile uint32_t*>(
            addrs.frame_array + static_cast<uintptr_t>(indices[i]) * sizeof(float));
    }
    if (addrs.smoothed_temp != 0) {
        g_rt.smoothed_temp_cell = reinterpret_cast<volatile uint32_t*>(addrs.smoothed_temp);
        g_rt.smoothed_tint_cell = reinterpret_cast<volatile uint32_t*>(addrs.smoothed_temp + sizeof(float));
    }

    // Phase 3: Install both hooks (both-or-nothing).
    std::string err;
    if (!g_rt.grade_hook.install(reinterpret_cast<void*>(addrs.grade_fn),
                                 reinterpret_cast<void*>(&hook_grade),
                                 kGradePrologue,
                                 &g_rt.orig_grade,
                                 &err)) {
        Logger::instance().error("failed to hook timecycle grade: " + err);
        return 0;
    }
    if (!g_rt.layers_hook.install(reinterpret_cast<void*>(addrs.layers_fn),
                                  reinterpret_cast<void*>(&hook_layers),
                                  kLayersPrologue,
                                  &g_rt.orig_layers,
                                  &err)) {
        Logger::instance().error("failed to hook timecycle layers: " + err + " (rolling back grade hook)");
        g_rt.grade_hook.uninstall();
        return 0;
    }

    g_rt.hooks_ready.store(true, std::memory_order_release);
    char ready_msg[256];
    std::snprintf(ready_msg, sizeof(ready_msg),
                  "hooks installed: grade=0x%llX layers=0x%llX smoothed=0x%llX - press %s in-game to compare",
                  static_cast<unsigned long long>(addrs.grade_fn),
                  static_cast<unsigned long long>(addrs.layers_fn),
                  static_cast<unsigned long long>(addrs.smoothed_temp),
                  g_rt.config.toggle_key_name.c_str());
    Logger::instance().info(ready_msg);

    // Phase 4: Live watcher loop (50 ms tick): hotkey toggle, 1 s INI hot-reload, periodic telemetry.
    uint32_t ticks = 0;
    bool logged_initial = false;
    uint64_t next_telemetry_frame = kTelemetryEveryFrames;

    while (wait_ms(50)) {
        ++ticks;

        // Live comparison hotkey (only while game window is foreground).
        const uint32_t vk = g_rt.config.toggle_vk;
        if (vk != 0 && is_game_window_foreground()) {
            const bool down = (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
            if (down && !g_rt.key_was_down) {
                g_rt.compare_vanilla = !g_rt.compare_vanilla;
                publish_config(true);
                Logger::instance().info(
                    g_rt.compare_vanilla
                        ? "live compare: VANILLA (yellow tint ON) - press hotkey again to remove tint"
                        : "live compare: MOD ACTIVE (yellow tint REMOVED)");
            }
            g_rt.key_was_down = down;
        } else {
            g_rt.key_was_down = false;
        }

        // Check NoYellowTint.ini every ~1 second for live edits.
        if ((ticks % 20u) == 0u) {
            FILETIME mtime{};
            if (get_file_mtime(g_rt.ini_path, mtime)) {
                if (!g_rt.has_ini_mtime ||
                    mtime.dwLowDateTime != g_rt.last_ini_mtime.dwLowDateTime ||
                    mtime.dwHighDateTime != g_rt.last_ini_mtime.dwHighDateTime) {
                    ensure_and_load_ini(true);
                }
            }
        }

        // Log initial live values once the game has ticked ~60 frames, then every ~5 minutes.
        const uint64_t f = g_rt.frame_counter.load(std::memory_order_relaxed);
        if (!logged_initial && f >= 60u) {
            logged_initial = true;
            log_telemetry("live snapshot (startup):");
        } else if (f >= next_telemetry_frame) {
            next_telemetry_frame = f + kTelemetryEveryFrames;
            log_telemetry("live snapshot:");
        }
    }

    return 0;
}

} // namespace

void start_mod(HMODULE self_module) noexcept {
    // Keep DllMain minimal (Win32 API calls only, no STL heap allocations under loader lock).
    const DWORD len = GetModuleFileNameW(
        self_module, g_rt.raw_dll_path, static_cast<DWORD>(std::size(g_rt.raw_dll_path)));
    if (len == 0 || len >= std::size(g_rt.raw_dll_path)) {
        g_rt.raw_dll_path[0] = L'\0';
    }
    g_rt.stopping.store(false, std::memory_order_release);
    g_rt.stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_rt.worker_thread = CreateThread(nullptr, 0, &worker_main, nullptr, 0, nullptr);
}

void stop_mod() noexcept {
    g_rt.stopping.store(true, std::memory_order_release);
    g_rt.hooks_ready.store(false, std::memory_order_release);
    if (g_rt.stop_event) {
        SetEvent(g_rt.stop_event);
    }
    if (g_rt.worker_thread) {
        WaitForSingleObject(g_rt.worker_thread, 2000);
        CloseHandle(g_rt.worker_thread);
        g_rt.worker_thread = nullptr;
    }
    if (g_rt.stop_event) {
        CloseHandle(g_rt.stop_event);
        g_rt.stop_event = nullptr;
    }
    g_rt.layers_hook.uninstall();
    g_rt.grade_hook.uninstall();
}

} // namespace nyt
