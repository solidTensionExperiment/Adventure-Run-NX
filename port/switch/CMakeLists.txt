# port/switch/CMakeLists.txt - Nintendo Switch build (homebrew .nro for AtmosphÃ¨re).
#
# Its own root, so the PC CMakeLists (RT64, RmlUi, SDL fetched at configure time) stays untouched.
# Build with scripts/build-switch.ps1 (Windows) or scripts/build-switch.sh (devkitPro MSYS2 / Linux),
# or by hand from devkitPro's MSYS2 shell:
#   cmake -S port/switch -B build/switch -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
#   cmake --build build/switch
#
# Needs RecompiledFuncs/ (N64Recomp + scripts/fix-recompiled.sh, as for the PC build) and
# lib/GLideN64 at 41c7ba2 with port/switch/patches/gliden64-switch.patch applied.
#
# The layout follows DK64Recomp-NX (https://github.com/Trinalord777/DK64Recomp-NX), the working
# N64Recomp port to the Switch this one is modelled on: GLideN64 on OpenGL (mesa/nouveau) instead of
# RT64, which needs Vulkan, D3D12 or Metal.
cmake_minimum_required(VERSION 3.24)
project(bar_switch LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(BUILD_SHARED_LIBS OFF)

get_filename_component(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)

if(NOT EXISTS ${ROOT}/RecompiledFuncs/funcs.h)
    message(FATAL_ERROR "RecompiledFuncs/ is missing: run N64Recomp and scripts/fix-recompiled.sh first (see port/switch/README-SWITCH.md).")
endif()
if(NOT EXISTS ${ROOT}/lib/GLideN64/src/GLideN64.cpp)
    message(FATAL_ERROR "lib/GLideN64 is missing: scripts/build-switch.sh clones it (see port/switch/README-SWITCH.md).")
endif()

# POSIX headers Horizon lacks (sys/mman.h, dlfcn.h) come from compat/, for every target including
# the runtime's.
include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR}/compat)
# newlib hides POSIX declarations (fileno, posix_memalign) under strict -std=c++20 and has no
# putc_unlocked; fmt's file API is not used.
add_compile_definitions(_GNU_SOURCE=1 FMT_USE_FALLBACK_FILE=1)
set(FMT_OS OFF CACHE BOOL "" FORCE)
# Frame records let platform/crash_switch.c print a backtrace.
add_compile_options(-fno-omit-frame-pointer)
# Repository-relative source paths in asserts and logs.
add_compile_options(-ffile-prefix-map=${ROOT}/=)

# ---- N64ModernRuntime (ultramodern + librecomp) ---------------------------------------------------
add_subdirectory(${ROOT}/lib/N64ModernRuntime ${CMAKE_BINARY_DIR}/N64ModernRuntime)

find_package(SDL2 REQUIRED)

set(RECOMP_INCLUDES
    ${ROOT}/lib/N64ModernRuntime/ultramodern/include
    ${ROOT}/lib/N64ModernRuntime/librecomp/include
    ${ROOT}/lib/N64ModernRuntime/N64Recomp/include
    ${ROOT}/lib/N64ModernRuntime/thirdparty
)

# ---- The recompiled game -------------------------------------------------------------------------
# Same flags as the PC build. -fno-strict-aliasing is mandatory: recompiled code reads and writes
# RDRAM through int8/int16/int32 pointers to the same bytes (MEM_B/MEM_H/MEM_W), and GCC at -O2
# reorders such accesses when strict aliasing is on. GCC also rejects, by default, the implicit
# declarations and conversions clang only warns about.
set(RECOMP_C_FLAGS
    -fno-strict-aliasing
    -falign-functions=16
    -Wno-unused-variable
    $<$<COMPILE_LANGUAGE:C>:-Wno-implicit-function-declaration>
    $<$<COMPILE_LANGUAGE:C>:-Wno-int-conversion>
    $<$<COMPILE_LANGUAGE:C>:-Wno-incompatible-pointer-types>
)
file(GLOB FUNC_SOURCES CONFIGURE_DEPENDS ${ROOT}/RecompiledFuncs/*.c ${ROOT}/RecompiledFuncs/*.cpp)
add_library(RecompiledFuncs STATIC ${FUNC_SOURCES})
target_include_directories(RecompiledFuncs PRIVATE ${RECOMP_INCLUDES} ${ROOT}/RecompiledFuncs)
target_compile_options(RecompiledFuncs PRIVATE ${RECOMP_C_FLAGS})

# ---- GLideN64 --------------------------------------------------------------------------------------
# A mupen64plus video plugin (MUPENPLUSAPI) on desktop OpenGL through EGL, without texture packs
# (NOHQ) or the on-screen font (NO_OSD). ARM64 paths as in GLideN64's Android builds: hardware
# CRC32 for texture hashing, NEON for matrices and vertex transforms.
set(GLIDEN64_DIR ${ROOT}/lib/GLideN64/src)
include(gliden64/sources.cmake)
list(REMOVE_ITEM GLIDEN64_SOURCES
    ${GLIDEN64_DIR}/CRC32.cpp
    ${GLIDEN64_DIR}/3DMath.cpp
    ${GLIDEN64_DIR}/RSP_LoadMatrix.cpp
)
list(APPEND GLIDEN64_SOURCES
    ${GLIDEN64_DIR}/CRC32_ARMV8.cpp
    ${GLIDEN64_DIR}/Neon/3DMathNeon.cpp
    ${GLIDEN64_DIR}/Neon/gSPNeon.cpp
    ${GLIDEN64_DIR}/Neon/RSP_LoadMatrixNeon.cpp
)
add_library(GLideN64 STATIC ${GLIDEN64_SOURCES} platform/gliden64_glue.cpp platform/crack_fill.cpp
    platform/anti_alias.cpp platform/sun_query.cpp
    platform/gl_batch.cpp
    platform/hd_pack.cpp
    platform/loading_screen.cpp
    platform/menu_overlay.cpp
    platform/screen_filter.cpp)
target_include_directories(GLideN64 PRIVATE
    ${GLIDEN64_DIR}
    ${GLIDEN64_DIR}/inc
    ${GLIDEN64_DIR}/osal
    ${CMAKE_CURRENT_SOURCE_DIR}/gliden64
    ${DEVKITPRO}/portlibs/switch/include
    ${CMAKE_CURRENT_SOURCE_DIR}/platform
)
target_compile_definitions(GLideN64 PRIVATE MUPENPLUSAPI TXFILTER_LIB OS_LINUX EGL NDEBUG __NEON_OPT __VEC4_OPT
    BAR_NX_PORT ZWRAP_USE_ZSTD)
# GLideN64 is C++17 code; its winlnxdefs.h redefines true/false, which C++20's <format> rejects.
set_target_properties(GLideN64 PROPERTIES CXX_STANDARD 17)
target_compile_options(GLideN64 PRIVATE -Wno-narrowing $<$<COMPILE_LANGUAGE:CXX>:-fpermissive>)

# ---- The executable -------------------------------------------------------------------------------
# The picture behind "Loading" is part of the program.
set_source_files_properties(platform/loading_tips.cpp PROPERTIES
    COMPILE_DEFINITIONS "BAR_LOADING_ART=\"${CMAKE_CURRENT_SOURCE_DIR}/loading_art.png\"" OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/loading_art.png)
set_source_files_properties(platform/https_switch.cpp PROPERTIES
    COMPILE_DEFINITIONS "BAR_UPDATE_ROOTS=\"${CMAKE_CURRENT_SOURCE_DIR}/platform/update_roots.pem\"" OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/platform/update_roots.pem)
add_executable(BeetleAdventureRacing
    # Shared with the PC build: game hooks, overlay registration, the audio microcode.
    ${ROOT}/src/game/config.cpp
    ${ROOT}/src/main/os_unimpl_stubs.cpp
    ${ROOT}/src/main/hw_stubs.cpp
    ${ROOT}/src/main/bar_config.cpp
    ${ROOT}/src/main/bar_frustum.cpp
    ${ROOT}/src/main/bar_cheats.cpp
    ${ROOT}/src/main/bar_preempt.cpp
    ${ROOT}/src/main/bar_state_change.cpp
    ${ROOT}/src/main/bar_savestate.cpp
    ${ROOT}/src/main/bar_controller.cpp
    ${ROOT}/src/main/bar_menus.cpp
    ${ROOT}/src/main/bar_portuguese.cpp
    ${ROOT}/src/main/bar_text.cpp
    ${ROOT}/src/main/bar_accents.cpp
    ${ROOT}/src/main/bar_rumble.cpp
    ${ROOT}/src/main/bar_camera.cpp
    ${ROOT}/src/main/bar_pad_picture.cpp
    ${ROOT}/src/main/overlay_bridge.cpp
    ${ROOT}/src/main/register_overlays.cpp
    ${ROOT}/rsp/aspMain.cpp
    # The Switch platform layer.
    platform/main_switch.cpp
    platform/disclaimer_switch.cpp
    platform/loading_tips.cpp
    platform/game_font.cpp
    platform/core_switch.cpp
    platform/render_gliden64.cpp
    platform/input_switch.cpp
    platform/port_menu.cpp
    platform/state_slots.cpp
    platform/game_slots.cpp
    platform/audio_switch.cpp
    platform/pak_switch.cpp
    platform/clocks_switch.cpp
    platform/sysclk_client.cpp
    platform/settings_switch.cpp
    platform/log_switch.cpp
    platform/updater_switch.cpp
    platform/https_switch.cpp
    platform/restart_switch.cpp
    platform/ultramodern_switch.cpp
    platform/threads_switch.c
    platform/mman_switch.c
    platform/crash_switch.c
)
target_include_directories(BeetleAdventureRacing PRIVATE
    ${RECOMP_INCLUDES}
    ${ROOT}/src
    ${ROOT}/RecompiledFuncs
    ${ROOT}/lib/N64ModernRuntime/thirdparty/xxHash
    ${ROOT}/lib/N64ModernRuntime/thirdparty/sse2neon
    ${GLIDEN64_DIR}/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/platform
    ${DEVKITPRO}/portlibs/switch/include
)
target_compile_options(BeetleAdventureRacing PRIVATE -fno-strict-aliasing -fms-extensions)
# libnx gives std::thread a 128 KiB stack and cannot detach threads: see platform/threads_switch.c.
target_link_options(BeetleAdventureRacing PRIVATE -Wl,--wrap=pthread_create,--wrap=pthread_detach,--wrap=pthread_join)
# The recompiled code and the runtime call into each other in both directions; CMake only
# predefines RESCAN groups for desktop platforms.
set(CMAKE_CXX_LINK_GROUP_USING_RESCAN "LINKER:--start-group" "LINKER:--end-group")
set(CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED TRUE)
target_link_libraries(BeetleAdventureRacing PRIVATE
    "$<LINK_GROUP:RESCAN,RecompiledFuncs,librecomp,ultramodern>"
    GLideN64
    png16
    zstd
    z
    SDL2::SDL2
    EGL
    GLESv2
    glapi
    drm_nouveau
    nx
)

nx_generate_nacp(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/BeetleAdventureRacing.nacp
    NAME "Adventure Run NX"
    AUTHOR "beetle-adventure-racing-recomp"
    VERSION "1.1.10"
)
nx_create_nro(BeetleAdventureRacing_nro
    TARGET BeetleAdventureRacing
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/BeetleAdventureRacing.nro
    ICON ${CMAKE_CURRENT_SOURCE_DIR}/icon.jpg
    NACP ${CMAKE_CURRENT_BINARY_DIR}/BeetleAdventureRacing.nacp
)
