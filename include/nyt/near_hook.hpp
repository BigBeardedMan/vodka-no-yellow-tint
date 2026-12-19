#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace nyt {

// Thread-safe Windows x64 5-byte near-jump (E9 rel32) inline function hook.
//
// Requirements on `target`:
//   - `move_len` >= 5 and <= 16
//   - The first `move_len` bytes at `target` must be complete x64 instructions
//     containing NO RIP-relative operands (verified against `expected_prologue`).
//
// Trampoline layout (allocated within +/- 2 GiB of `target` in PAGE_EXECUTE_READ):
//   [0x00 .. 0x0D] Relay:      FF 25 00 00 00 00 <uint64_t detour>  (14 bytes)
//   [0x10 ..     ] Trampoline: <move_len original bytes> + FF 25 00 00 00 00 <target + move_len>
//
// Neither the relay nor the trampoline clobbers any general-purpose, XMM, or flag register.
class NearHook {
public:
    NearHook() = default;
    ~NearHook() = default;

    NearHook(const NearHook&) = delete;
    NearHook& operator=(const NearHook&) = delete;

    // If `out_trampoline` is non-null, it is populated BEFORE the jump is patched
    // so a concurrent caller entering the detour immediately sees a valid trampoline.
    bool install(void* target,
                 void* detour,
                 std::span<const uint8_t> expected_prologue,
                 std::atomic<void*>* out_trampoline = nullptr,
                 std::string* out_error = nullptr) noexcept;

    bool uninstall() noexcept;

    bool installed() const noexcept { return installed_; }
    void* trampoline() const noexcept { return trampoline_; }

private:
    void* target_ = nullptr;
    void* stub_page_ = nullptr;
    void* trampoline_ = nullptr;
    uint64_t original_word_ = 0;
    uint64_t patched_word_ = 0;
    std::size_t word_offset_ = 0;
    bool installed_ = false;
};

} // namespace nyt
