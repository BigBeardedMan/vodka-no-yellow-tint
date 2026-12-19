cmake_minimum_required(VERSION 3.20)
project(VodkaNoYellowTint VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Statically link the MSVC runtime so NoYellowTint.dll has zero extra runtime dependencies
# beyond Windows system DLLs (kernel32.dll, user32.dll).
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Core pure-logic library (shared by the DLL and the unit test executable)
add_library(no_yellow_tint_core STATIC
    src/color_math.cpp
    src/config.cpp
    src/pattern.cpp
    src/near_hook.cpp
)
target_include_directories(no_yellow_tint_core PUBLIC include)
if(MSVC)
    target_compile_options(no_yellow_tint_core PRIVATE /W4 /WX /EHsc /permissive- /utf-8)
endif()

# Native VODKA mod DLL -> drop into <VODKA>\mods\NoYellowTint.dll
add_library(NoYellowTint SHARED
    src/dllmain.cpp
    src/logger.cpp
    src/game_locator.cpp
    src/mod_runtime.cpp
)
target_link_libraries(NoYellowTint PRIVATE no_yellow_tint_core kernel32 user32)
target_include_directories(NoYellowTint PRIVATE include)
set_target_properties(NoYellowTint PROPERTIES
    OUTPUT_NAME "NoYellowTint"
    PREFIX ""
)
if(MSVC)
    target_compile_options(NoYellowTint PRIVATE /W4 /WX /EHsc /permissive- /utf-8)
    target_link_options(NoYellowTint PRIVATE /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA)
endif()

# Offline unit & hook-machinery tests (run without needing the game running)
enable_testing()
add_executable(no_yellow_tint_tests
    tests/unit_tests.cpp
)
target_link_libraries(no_yellow_tint_tests PRIVATE no_yellow_tint_core kernel32)
target_include_directories(no_yellow_tint_tests PRIVATE include)
if(MSVC)
    target_compile_options(no_yellow_tint_tests PRIVATE /W4 /WX /EHsc /permissive- /utf-8)
endif()
add_test(NAME unit_tests COMMAND no_yellow_tint_tests)
