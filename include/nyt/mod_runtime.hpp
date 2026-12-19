#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace nyt {

// Starts the background initialization & config-watcher thread (safe to call from DllMain).
void start_mod(HMODULE self_module) noexcept;

// Signals shutdown and cleanly removes installed hooks on process/DLL detach.
void stop_mod() noexcept;

} // namespace nyt
