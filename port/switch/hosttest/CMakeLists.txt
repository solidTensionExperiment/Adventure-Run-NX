# port/switch/hosttest - runs the Switch build's code on a Linux PC (or WSL), without a console.
#
# The same platform layer (port/switch/platform/), the same GLideN64 configuration and the same
# runtime switches as the .nro, compiled by GCC like devkitA64 compiles them. Only libnx and SDL are
# replaced: libnx_host.cpp (scripted controller, no clocks, error dialogs to stderr) and
# sdl_egl.cpp (an offscreen Mesa EGL context that dumps frames; an audio sink with statistics).
# What this cannot cover: the Switch's GPU driver, libnx itself, timing on the console's CPU and
# the NEON paths of GLideN64 (the x86 build uses GLideN64's generic C++ paths).
#
#   cmake -S port/switch/hosttest -B <build dir> -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DEGL_HEADERS=<folder holding EGL/ and KHR/, e.g. $DEVKITPRO/portlibs/switch/include>
#   cmake --build <build dir>
# Running it is described in port/switch/hosttest/README.md.
cmake_minimum_required(VERSION 3.24)
project(bar_switch_hosttest LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(BUILD_SHARED_LIBS OFF)

get_filename_component(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../.. ABSOLUTE)
set(PORT ${ROOT}/port/switch)

set(EGL_HEADERS "" CACHE PATH "Folder with the Khronos EGL/ and KHR/ headers")
if(NOT EXISTS ${EGL_HEADERS}/EGL/egl.h)
    message(FATAL_ERROR "Set EGL_HEADERS to a folder holding EGL/egl.h and KHR/khrplatform.h.")
endif()
# Only the Khronos headers, so nothing else in that folder can shadow a system header.
file(COPY ${EGL_HEADERS}/EGL ${EGL_HEADERS}/KHR DESTINATION ${CMAKE_BINARY_DIR}/khronos)
set(KHRONOS_INCLUDE ${CMAKE_BINARY_DIR}/khronos)

# The old Switch build compiled the recompiled code without -fno-strict-aliasing. ON reproduces it.
option(BAR_HOSTTEST_STRICT_ALIASING "Compile RecompiledFuncs without -fno-strict-aliasing" OFF)

include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR}/shim)
add_compile_options(-fno-omit-frame-pointer)

add_subdirectory(${ROOT}/lib/N64ModernRuntime ${CMAKE_BINARY_DIR}/N64ModernRuntime)
# The runtime's Switch branches (RDRAM allocated with calloc, mem_size 128 MB, the timer thread
# joined at exit), so they are exercised too.
target_compile_definitions(ultramodern PRIVATE __SWITCH__)
target_compile_definitions(librecomp PRIVATE __SWITCH__)

set(RECOMP_INCLUDES
    ${ROOT}/lib/N64ModernRuntime/ultramodern/include
    ${ROOT}/lib/N64ModernRuntime/librecomp/include
    ${ROOT}/lib/N64ModernRuntime/N64Recomp/include
    ${ROOT}/lib/N64ModernRuntime/thirdparty
)

if(BAR_HOSTTEST_STRICT_ALIASING)
    set(ALIASING_FLAG "")
    message(STATUS "hosttest: RecompiledFuncs WITHOUT -fno-strict-aliasing (old Switch flags)")
else()
    set(ALIASING_FLAG -fno-strict-aliasing)
endif()
file(GLOB FUNC_SOURCES CONFIGURE_DEPENDS ${ROOT}/RecompiledFuncs/*.c ${ROOT}/RecompiledFuncs/*.cpp)
add_library(RecompiledFuncs STATIC ${FUNC_SOURCES})
target_include_directories(RecompiledFuncs PRIVATE ${RECOMP_INCLUDES} ${ROOT}/RecompiledFuncs)
target_compile_options(RecompiledFuncs PRIVATE
    ${ALIASING_FLAG}
    -falign-functions=16
    -Wno-unused-variable
    $<$<COMPILE_LANGUAGE:C>:-Wno-implicit-function-declaration>
    $<$<COMPILE_LANGUAGE:C>:-Wno-int-conversion>
    $<$<COMPILE_LANGUAGE:C>:-Wno-incompatible-pointer-types>
)

set(GLIDEN64_DIR ${ROOT}/lib/GLideN64/src)
# On the Switch, core_switch.cpp's dlsym() is the only one in the process, and GLideN64's
# MupenPlusAPIImpl.cpp looks the core API up through it. On Linux it would also replace glibc's dlsym
# for everything else (glvnd finds Mesa's EGL through it), so here both files use another name.
set_source_files_properties(${PORT}/platform/core_switch.cpp ${GLIDEN64_DIR}/mupenplus/MupenPlusAPIImpl.cpp
    PROPERTIES COMPILE_DEFINITIONS dlsym=bar_nx_dlsym)
include(${PORT}/gliden64/sources.cmake)
add_library(GLideN64 STATIC ${GLIDEN64_SOURCES} ${PORT}/platform/gliden64_glue.cpp ${PORT}/platform/crack_fill.cpp
    ${PORT}/platform/anti_alias.cpp ${PORT}/platform/sun_query.cpp
    ${PORT}/platform/gl_batch.cpp
    ${PORT}/platform/hd_pack.cpp
    ${PORT}/platform/loading_screen.cpp
    ${PORT}/platform/menu_overlay.cpp
    ${PORT}/platform/screen_filter.cpp)
target_include_directories(GLideN64 PRIVATE
    ${GLIDEN64_DIR}
    ${GLIDEN64_DIR}/inc
    ${GLIDEN64_DIR}/osal
    ${PORT}/gliden64
    ${KHRONOS_INCLUDE}
    ${PORT}/platform
)
target_compile_definitions(GLideN64 PRIVATE MUPENPLUSAPI TXFILTER_LIB OS_LINUX EGL EGL_NO_X11 NDEBUG
    BAR_NX_PORT ZWRAP_USE_ZSTD)
set_target_properties(GLideN64 PROPERTIES CXX_STANDARD 17)
target_compile_options(GLideN64 PRIVATE -Wno-narrowing $<$<COMPILE_LANGUAGE:CXX>:-fpermissive>)

set_source_files_properties(${PORT}/platform/loading_tips.cpp PROPERTIES
    COMPILE_DEFINITIONS "BAR_LOADING_ART=\"${PORT}/loading_art.png\"" OBJECT_DEPENDS ${PORT}/loading_art.png)
set_source_files_properties(${PORT}/platform/https_switch.cpp PROPERTIES
    COMPILE_DEFINITIONS "BAR_UPDATE_ROOTS=\"${PORT}/platform/update_roots.pem\"" OBJECT_DEPENDS ${PORT}/platform/update_roots.pem)
add_executable(bar_hosttest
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
    ${PORT}/platform/main_switch.cpp
    ${PORT}/platform/disclaimer_switch.cpp
    ${PORT}/platform/loading_tips.cpp
    ${PORT}/platform/game_font.cpp
    ${PORT}/platform/core_switch.cpp
    ${PORT}/platform/render_gliden64.cpp
    ${PORT}/platform/input_switch.cpp
    ${PORT}/platform/port_menu.cpp
    ${PORT}/platform/state_slots.cpp
    ${PORT}/platform/game_slots.cpp
    ${PORT}/platform/audio_switch.cpp
    ${PORT}/platform/pak_switch.cpp
    ${PORT}/platform/clocks_switch.cpp
    ${PORT}/platform/settings_switch.cpp
    ${PORT}/platform/log_switch.cpp
    ${PORT}/platform/updater_switch.cpp
    ${PORT}/platform/https_switch.cpp
    ${PORT}/platform/restart_switch.cpp
    libnx_host.cpp
    network_host.cpp
    rom_textures.cpp
    sdl_egl.cpp
)
target_include_directories(bar_hosttest PRIVATE
    ${RECOMP_INCLUDES}
    ${ROOT}/src
    ${ROOT}/RecompiledFuncs
    ${ROOT}/lib/N64ModernRuntime/thirdparty/xxHash
    ${GLIDEN64_DIR}/inc
    ${PORT}/platform
    ${KHRONOS_INCLUDE}
)
# As in the .nro: __SWITCH__ selects the SD-card config folder in src/game/config.cpp.
target_compile_definitions(bar_hosttest PRIVATE __SWITCH__ EGL_NO_X11 BAR_HOSTTEST)
target_compile_options(bar_hosttest PRIVATE -fno-strict-aliasing -fms-extensions)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    # As the PC build: rsp/aspMain.cpp uses SSSE3/SSE4.1 intrinsics on x86.
    target_compile_options(bar_hosttest PRIVATE -march=nehalem)
endif()
target_link_libraries(bar_hosttest PRIVATE
    -Wl,--start-group RecompiledFuncs librecomp ultramodern -Wl,--end-group
    GLideN64
    png
    zstd
    z
    -l:libEGL.so.1
    pthread
    dl
)
