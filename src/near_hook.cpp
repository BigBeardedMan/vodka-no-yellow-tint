#include "nyt/near_hook.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace nyt {

namespace {

constexpr std::size_t kPatchLen = 5u;
constexpr std::size_t kMinMoveLen = 5u;
constexpr std::size_t kMaxMoveLen = 16u;
constexpr std::size_t kAbsJmpLen = 14u; // FF 25 00 00 00 00 <u64>
constexpr std::size_t kTrampolineOffset = 16u;
constexpr int kMaxPatchAttempts = 32;

void set_err(std::string* out, const char* msg) noexcept {
    if (!out) return;
    try {
        *out = msg;
    } catch (...) {
    }
}

void write_abs_jmp(uint8_t* dst, uintptr_t target) noexcept {
    dst[0] = 0xFFu;
    dst[1] = 0x25u;
    dst[2] = 0x00u;
    dst[3] = 0x00u;
    dst[4] = 0x00u;
    dst[5] = 0x00u;
    std::memcpy(dst + 6, &target, sizeof(target));
}

uintptr_t align_up(uintptr_t v, uintptr_t align) noexcept {
    return (v + align - 1u) & ~(align - 1u);
}

uintptr_t align_down(uintptr_t v, uintptr_t align) noexcept {
    return v & ~(align - 1u);
}

bool in_rel32_range(uintptr_t from_next, uintptr_t to) noexcept {
    const int64_t diff = static_cast<int64_t>(to) - static_cast<int64_t>(from_next);
    return diff >= static_cast<int64_t>(std::numeric_limits<int32_t>::min()) &&
           diff <= static_cast<int64_t>(std::numeric_limits<int32_t>::max());
}

// Allocates a single RW page within +/- 2 GiB of `target` so a 5-byte E9 rel32
// jump from `target` can reach the relay stub directly.
void* alloc_near_page(uintptr_t target) noexcept {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    const uintptr_t min_app = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    const uintptr_t max_app = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);

    constexpr uintptr_t kSearchSpan = 0x7FE00000u; // slightly under 2 GiB
    const uintptr_t lo_bound = (target > min_app + kSearchSpan) ? (target - kSearchSpan) : min_app;
    const uintptr_t hi_bound = (max_app > target + kSearchSpan) ? (target + kSearchSpan) : max_app;

    // 1) Search upward from target using VirtualQuery to jump past busy regions.
    uintptr_t cursor = align_up(target + gran, gran);
    while (cursor < hi_bound) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi)) {
            break;
        }
        const uintptr_t reg_base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t reg_end = reg_base + mbi.RegionSize;
        if (mbi.State == MEM_FREE) {
            const uintptr_t cand = align_up(std::max(cursor, reg_base), gran);
            if (cand + 0x1000u <= reg_end && cand < hi_bound && in_rel32_range(target + kPatchLen, cand)) {
                if (void* p = VirtualAlloc(reinterpret_cast<LPVOID>(cand), 0x1000u,
                                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) {
                    return p;
                }
            }
        }
        if (reg_end <= cursor) break;
        cursor = align_up(reg_end, gran);
    }

    // 2) Search downward from target.
    cursor = (target > gran) ? align_down(target - gran, gran) : 0;
    while (cursor >= lo_bound && cursor >= gran) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi)) {
            break;
        }
        const uintptr_t reg_base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t reg_end = reg_base + mbi.RegionSize;
        if (mbi.State == MEM_FREE) {
            const uintptr_t top = std::min(cursor, reg_end >= gran ? align_down(reg_end - gran, gran) : 0);
            const uintptr_t cand = std::max(top, align_up(reg_base, gran));
            if (cand >= reg_base && cand + 0x1000u <= reg_end && cand >= lo_bound &&
                in_rel32_range(target + kPatchLen, cand)) {
                if (void* p = VirtualAlloc(reinterpret_cast<LPVOID>(cand), 0x1000u,
                                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) {
                    return p;
                }
            }
        }
        if (reg_base < gran || reg_base <= lo_bound) break;
        cursor = align_down(reg_base - 1u, gran);
    }

    return nullptr;
}

class SuspendedOtherThreads {
public:
    SuspendedOtherThreads() = default;
    ~SuspendedOtherThreads() { resume_all(); }

    bool suspend_all() noexcept {
        const DWORD pid = GetCurrentProcessId();
        const DWORD self_tid = GetCurrentThreadId();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) {
            return false;
        }
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.dwSize >= FIELD_OFFSET(THREADENTRY32, th32OwnerProcessID) + sizeof(DWORD) &&
                    te.th32OwnerProcessID == pid && te.th32ThreadID != self_tid) {
                    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
                    if (h != nullptr) {
                        if (SuspendThread(h) != static_cast<DWORD>(-1)) {
                            handles_.push_back(h);
                        } else {
                            CloseHandle(h);
                        }
                    }
                }
                te.dwSize = sizeof(te);
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
        return true;
    }

    bool any_rip_in(uintptr_t lo, uintptr_t hi) const noexcept {
        for (HANDLE h : handles_) {
            CONTEXT ctx{};
            ctx.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(h, &ctx)) {
                if (ctx.Rip >= lo && ctx.Rip < hi) {
                    return true;
                }
            }
        }
        return false;
    }

    void resume_all() noexcept {
        for (HANDLE h : handles_) {
            ResumeThread(h);
            CloseHandle(h);
        }
        handles_.clear();
    }

private:
    std::vector<HANDLE> handles_;
};

} // namespace

bool NearHook::install(void* target,
                       void* detour,
                       std::span<const uint8_t> expected_prologue,
                       std::atomic<void*>* out_trampoline,
                       std::string* out_error) noexcept {
    if (installed_) {
        set_err(out_error, "hook is already installed");
        return false;
    }
    if (!target || !detour ||
        expected_prologue.size() < kMinMoveLen ||
        expected_prologue.size() > kMaxMoveLen) {
        set_err(out_error, "invalid hook arguments");
        return false;
    }

    const uintptr_t target_addr = reinterpret_cast<uintptr_t>(target);
    const std::size_t move_len = expected_prologue.size();

    // Quick prologue verification before allocating anything.
    if (std::memcmp(target, expected_prologue.data(), move_len) != 0) {
        set_err(out_error, "target prologue bytes did not match expected bytes");
        return false;
    }

    void* page = alloc_near_page(target_addr);
    if (!page) {
        set_err(out_error, "could not allocate executable stub within +/- 2 GiB of target");
        return false;
    }

    const uintptr_t relay_addr = reinterpret_cast<uintptr_t>(page);
    const int64_t rel = static_cast<int64_t>(relay_addr) - static_cast<int64_t>(target_addr + kPatchLen);
    if (rel < static_cast<int64_t>(std::numeric_limits<int32_t>::min()) ||
        rel > static_cast<int64_t>(std::numeric_limits<int32_t>::max())) {
        VirtualFree(page, 0, MEM_RELEASE);
        set_err(out_error, "allocated stub is outside 32-bit relative jump range");
        return false;
    }

    auto* stub = static_cast<uint8_t*>(page);
    std::memset(stub, 0xCC, 0x100u); // int3 padding in unused stub area
    // [0x00 .. 0x0D] Relay jump to our C++ detour
    write_abs_jmp(stub, reinterpret_cast<uintptr_t>(detour));
    // [0x10 ..     ] Trampoline: displaced original instructions + jump back to target + move_len
    std::memcpy(stub + kTrampolineOffset, expected_prologue.data(), move_len);
    write_abs_jmp(stub + kTrampolineOffset + move_len, target_addr + move_len);

    DWORD old_stub_prot = 0;
    if (!VirtualProtect(page, 0x1000u, PAGE_EXECUTE_READ, &old_stub_prot)) {
        VirtualFree(page, 0, MEM_RELEASE);
        set_err(out_error, "could not mark stub page PAGE_EXECUTE_READ");
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), page, kTrampolineOffset + move_len + kAbsJmpLen);

    uint8_t jump_bytes[kPatchLen]{};
    jump_bytes[0] = 0xE9u;
    const int32_t disp32 = static_cast<int32_t>(rel);
    std::memcpy(jump_bytes + 1, &disp32, sizeof(disp32));

    const uintptr_t word_addr = target_addr & ~static_cast<uintptr_t>(7u);
    const std::size_t word_off = target_addr - word_addr;
    const bool atomic_word_ok = (word_off + kPatchLen <= 8u);

    uint64_t orig_word = 0;
    uint64_t new_word = 0;
    bool committed = false;
    const char* fail_reason = "another thread remained inside the target prologue";

    for (int attempt = 0; attempt < kMaxPatchAttempts; ++attempt) {
        SuspendedOtherThreads paused;
        if (!paused.suspend_all()) {
            fail_reason = "could not suspend process threads for safe patching";
            break;
        }
        if (paused.any_rip_in(target_addr, target_addr + move_len)) {
            paused.resume_all();
            Sleep(1);
            continue;
        }
        if (std::memcmp(target, expected_prologue.data(), move_len) != 0) {
            fail_reason = "target bytes changed before patching";
            break;
        }

        DWORD old_prot = 0;
        if (!VirtualProtect(target, move_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
            fail_reason = "VirtualProtect(PAGE_EXECUTE_READWRITE) failed on target";
            break;
        }

        void* const prev_tramp = out_trampoline ? out_trampoline->load(std::memory_order_acquire) : nullptr;
        if (out_trampoline) {
            out_trampoline->store(stub + kTrampolineOffset, std::memory_order_release);
        }

        if (atomic_word_ok) {
            std::memcpy(&orig_word, reinterpret_cast<const void*>(word_addr), sizeof(orig_word));
            uint8_t buf[8];
            std::memcpy(buf, &orig_word, 8);
            std::memcpy(buf + word_off, jump_bytes, kPatchLen);
            std::memcpy(&new_word, buf, 8);
            const LONG64 prev = InterlockedCompareExchange64(
                reinterpret_cast<volatile LONG64*>(word_addr),
                static_cast<LONG64>(new_word),
                static_cast<LONG64>(orig_word));
            committed = (static_cast<uint64_t>(prev) == orig_word);
            if (!committed) {
                fail_reason = "atomic code-word swap saw concurrent modification";
            }
        } else {
            std::memcpy(target, jump_bytes, kPatchLen);
            committed = true;
        }

        if (!committed && out_trampoline) {
            out_trampoline->store(prev_tramp, std::memory_order_release);
        }

        FlushInstructionCache(GetCurrentProcess(), target, move_len);
        DWORD ignored = 0;
        VirtualProtect(target, move_len, old_prot, &ignored);
        break;
    }

    if (!committed) {
        VirtualFree(page, 0, MEM_RELEASE);
        set_err(out_error, fail_reason);
        return false;
    }

    target_ = target;
    stub_page_ = page;
    trampoline_ = stub + kTrampolineOffset;
    original_word_ = orig_word;
    patched_word_ = new_word;
    word_offset_ = word_off;
    installed_ = true;
    return true;
}

bool NearHook::uninstall() noexcept {
    if (!installed_ || !target_) {
        return false;
    }
    const uintptr_t target_addr = reinterpret_cast<uintptr_t>(target_);
    const uintptr_t word_addr = target_addr & ~static_cast<uintptr_t>(7u);
    const bool atomic_word_ok = (word_offset_ + kPatchLen <= 8u);

    bool restored = false;
    for (int attempt = 0; attempt < kMaxPatchAttempts && !restored; ++attempt) {
        SuspendedOtherThreads paused;
        if (!paused.suspend_all()) {
            break;
        }
        if (paused.any_rip_in(target_addr, target_addr + kPatchLen)) {
            paused.resume_all();
            Sleep(1);
            continue;
        }
        DWORD old_prot = 0;
        if (!VirtualProtect(target_, kPatchLen, PAGE_EXECUTE_READWRITE, &old_prot)) {
            break;
        }
        if (atomic_word_ok) {
            uint64_t cur = 0;
            std::memcpy(&cur, reinterpret_cast<const void*>(word_addr), 8);
            uint8_t cur_b[8], ours_b[8], orig_b[8];
            std::memcpy(cur_b, &cur, 8);
            std::memcpy(ours_b, &patched_word_, 8);
            std::memcpy(orig_b, &original_word_, 8);
            if (std::memcmp(cur_b + word_offset_, ours_b + word_offset_, kPatchLen) == 0) {
                std::memcpy(cur_b + word_offset_, orig_b + word_offset_, kPatchLen);
                uint64_t desired = 0;
                std::memcpy(&desired, cur_b, 8);
                const LONG64 prev = InterlockedCompareExchange64(
                    reinterpret_cast<volatile LONG64*>(word_addr),
                    static_cast<LONG64>(desired),
                    static_cast<LONG64>(cur));
                restored = (static_cast<uint64_t>(prev) == cur);
            }
        } else if (stub_page_) {
            const auto* orig = static_cast<const uint8_t*>(stub_page_) + kTrampolineOffset;
            std::memcpy(target_, orig, kPatchLen);
            restored = true;
        }
        FlushInstructionCache(GetCurrentProcess(), target_, kPatchLen);
        DWORD ignored = 0;
        VirtualProtect(target_, kPatchLen, old_prot, &ignored);
        break;
    }

    if (restored) {
        // Intentionally leak stub_page_ (4 KiB) so any thread mid-trampoline never faults.
        installed_ = false;
        target_ = nullptr;
        trampoline_ = nullptr;
    }
    return restored;
}

} // namespace nyt
