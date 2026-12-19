#include "nyt/mod_runtime.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        nyt::start_mod(hModule);
        break;
    case DLL_PROCESS_DETACH:
        // Only run clean teardown on explicit FreeLibrary; during process exit
        // the OS reclaims everything and worker threads may already be terminated.
        if (lpReserved == nullptr) {
            nyt::stop_mod();
        }
        break;
    default:
        break;
    }
    return TRUE;
}
