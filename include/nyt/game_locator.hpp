#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace nyt {

struct GameAddresses {
    uintptr_t image_base = 0;
    uint32_t image_size = 0;
    uint32_t timestamp = 0;

    uintptr_t layers_fn = 0;     // void __fastcall layers(uint32_t pass)
    uintptr_t grade_fn = 0;      // void __fastcall grade(void)
    uintptr_t frame_array = 0;   // float frame[1407+]
    uintptr_t names_ptr = 0;     // const TimecycleVarName* const*
    uintptr_t name_count = 0;    // const uint16_t*
    uintptr_t smoothed_temp = 0; // optional float[2] { smoothed_temp, smoothed_tint }
};

// Safe memory read inside the current process via ReadProcessMemory; never throws AV.
bool safe_read(uintptr_t addr, void* dst, std::size_t len) noexcept;

// Scans the current process's virtual address space for the mapped GTA VI
// executable (`game_scarlett_master.exe`, mapped by VODKA/larp) and resolves
// all timecycle hook targets and data addresses via binary verification & pattern scan.
bool locate_game_addresses(GameAddresses& out, std::string& out_detail);

} // namespace nyt
