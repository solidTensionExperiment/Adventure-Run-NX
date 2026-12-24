// platform/core_switch.cpp - a minimal mupen64plus "core" for GLideN64.
//
// GLideN64 is built as a mupen64plus video plugin (MUPENPLUSAPI). At PluginStartup it looks up the
// core's configuration store and video extension (VidExt) by name; dlsym() below answers from a
// static table (compat/dlfcn.h). The configuration lives in memory and is seeded with Switch values
// (seed_gliden64_config) before GLideN64 registers its own defaults, which then do not override them.
// The video extension maps onto SDL2: SDL's Switch backend creates the EGL surface on the default
// NWindow, and mesa (nouveau) provides desktop OpenGL 3.3+ on it.
//
// Adapted from DK64Recomp-NX (https://github.com/Trinalord777/DK64Recomp-NX, GPL-3.0).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>

#include <SDL.h>
#include <switch.h>

#include "m64p_config.h"
#include "m64p_types.h"
#include "m64p_vidext.h"

#include "hd_pack.h"
#include "platform.h"
#include "platform_filters.h"
#include "port_menu.h"

namespace {
    struct Param {
        m64p_type type = M64TYPE_INT;
        int int_value = 0;
        float float_value = 0.0f;
        std::string string_value;
    };
    using Section = std::map<std::string, Param>;

    std::map<std::string, Section>& sections() {
        static std::map<std::string, Section> store;
        return store;
    }

    Section* as_section(m64p_handle handle) {
        return static_cast<Section*>(handle);
    }

    const Param* find_param(m64p_handle handle, const char* name) {
        Section* section = as_section(handle);
        auto it = section->find(name);
        return it == section->end() ? nullptr : &it->second;
    }

    void set_param(m64p_handle handle, const char* name, const Param& param, bool only_if_absent) {
        Section* section = as_section(handle);
        if (only_if_absent && section->count(name) != 0) {
            return;
        }
        (*section)[name] = param;
    }

    Param int_param(int value) { Param p; p.type = M64TYPE_INT; p.int_value = value; return p; }
    Param bool_param(bool value) { Param p; p.type = M64TYPE_BOOL; p.int_value = value ? 1 : 0; return p; }

    std::string data_dir_string() {
        return bar::nx::data_dir().string();
    }

    SDL_GLContext gl_context = nullptr;
    int swap_interval = 1;
}

// The one context there is: main thread for the notice (disclaimer_switch.cpp), graphics thread after that.
bool bar::nx::make_gl_context() {
    if (gl_context == nullptr) {
        gl_context = SDL_GL_CreateContext(window);
        if (gl_context == nullptr) {
            std::fprintf(stderr, "[bar-nx] SDL_GL_CreateContext failed: %s\n", SDL_GetError());
            return false;
        }
    }
    return true;
}

void bar::nx::close_window() {
    if (gl_context != nullptr) SDL_GL_DeleteContext(gl_context);
    gl_context = nullptr;
    if (window != nullptr) SDL_DestroyWindow(window);
    window = nullptr;
}

extern "C" {

m64p_error nx_ConfigOpenSection(const char* name, m64p_handle* handle) {
    *handle = &sections()[name];
    return M64ERR_SUCCESS;
}

// Clearing (not erasing) keeps handles GLideN64 already holds valid.
m64p_error nx_ConfigDeleteSection(const char* name) {
    sections()[name].clear();
    return M64ERR_SUCCESS;
}

m64p_error nx_ConfigSaveSection(const char*) { return M64ERR_SUCCESS; }
m64p_error nx_ConfigSaveFile(void) { return M64ERR_SUCCESS; }

m64p_error nx_ConfigSetDefaultInt(m64p_handle handle, const char* name, int value, const char*) {
    set_param(handle, name, int_param(value), true);
    return M64ERR_SUCCESS;
}

m64p_error nx_ConfigSetDefaultFloat(m64p_handle handle, const char* name, float value, const char*) {
    Param p;
    p.type = M64TYPE_FLOAT;
    p.float_value = value;
    set_param(handle, name, p, true);
    return M64ERR_SUCCESS;
}

m64p_error nx_ConfigSetDefaultBool(m64p_handle handle, const char* name, int value, const char*) {
    set_param(handle, name, bool_param(value != 0), true);
    return M64ERR_SUCCESS;
}

m64p_error nx_ConfigSetDefaultString(m64p_handle handle, const char* name, const char* value, const char*) {
    Param p;
    p.type = M64TYPE_STRING;
    p.string_value = value;
    set_param(handle, name, p, true);
    return M64ERR_SUCCESS;
}

int nx_ConfigGetParamInt(m64p_handle handle, const char* name) {
    const Param* p = find_param(handle, name);
    return p == nullptr ? 0 : (p->type == M64TYPE_FLOAT ? static_cast<int>(p->float_value) : p->int_value);
}

float nx_ConfigGetParamFloat(m64p_handle handle, const char* name) {
    const Param* p = find_param(handle, name);
    return p == nullptr ? 0.0f : (p->type == M64TYPE_FLOAT ? p->float_value : static_cast<float>(p->int_value));
}

int nx_ConfigGetParamBool(m64p_handle handle, const char* name) {
    return nx_ConfigGetParamInt(handle, name) != 0;
}

const char* nx_ConfigGetParamString(m64p_handle handle, const char* name) {
    const Param* p = find_param(handle, name);
    return p == nullptr ? "" : p->string_value.c_str();
}

// No per-game GLideN64.custom.ini on the Switch: the values that matter are seeded below.
m64p_error nx_ConfigExternalOpen(const char*, m64p_handle*) { return M64ERR_FILES; }
m64p_error nx_ConfigExternalClose(m64p_handle) { return M64ERR_SUCCESS; }
m64p_error nx_ConfigExternalGetParameter(m64p_handle, const char*, const char*, char*, int) { return M64ERR_INPUT_NOT_FOUND; }

const char* nx_ConfigGetSharedDataFilepath(const char*) { static std::string d = data_dir_string(); return d.c_str(); }
const char* nx_ConfigGetUserConfigPath(void) { static std::string d = data_dir_string(); return d.c_str(); }
const char* nx_ConfigGetUserDataPath(void) { static std::string d = data_dir_string(); return d.c_str(); }
const char* nx_ConfigGetUserCachePath(void) { static std::string d = data_dir_string(); return d.c_str(); }

m64p_error nx_VidExt_Init(void) { return M64ERR_SUCCESS; }

m64p_error nx_VidExt_Quit(void) {
    if (gl_context != nullptr) {
        SDL_GL_DeleteContext(gl_context);
        gl_context = nullptr;
    }
    return M64ERR_SUCCESS;
}

m64p_error nx_VidExt_ListFullscreenModes(m64p_2d_size* modes, int* count) {
    if (*count >= 1) {
        modes[0].uiWidth = bar::nx::screen_width();
        modes[0].uiHeight = bar::nx::screen_height();
        *count = 1;
    }
    return M64ERR_SUCCESS;
}

m64p_error nx_VidExt_ListFullscreenRates(m64p_2d_size, int* count, int* rates) {
    if (*count >= 1) {
        rates[0] = 60;
        *count = 1;
    }
    return M64ERR_SUCCESS;
}

// Runs on ultramodern's gfx thread (from RomOpen), which then owns the GL context for good.
m64p_error nx_VidExt_SetVideoMode(int, int, int, m64p_video_mode, m64p_video_flags) {
    if (!bar::nx::make_gl_context()) {
        return M64ERR_SYSTEM_FAIL;
    }
    SDL_GL_MakeCurrent(bar::nx::window, gl_context);
    SDL_GL_SetSwapInterval(swap_interval);
    return M64ERR_SUCCESS;
}

m64p_error nx_VidExt_SetVideoModeWithRate(int width, int height, int, int bpp, m64p_video_mode mode, m64p_video_flags flags) {
    return nx_VidExt_SetVideoMode(width, height, bpp, mode, flags);
}

m64p_error nx_VidExt_ResizeWindow(int, int) { return M64ERR_SUCCESS; }
m64p_error nx_VidExt_SetCaption(const char*) { return M64ERR_SUCCESS; }
m64p_error nx_VidExt_ToggleFullScreen(void) { return M64ERR_SUCCESS; }

m64p_function nx_VidExt_GL_GetProcAddress(const char* name) {
    return reinterpret_cast<m64p_function>(SDL_GL_GetProcAddress(name));
}

m64p_error nx_VidExt_GL_SetAttribute(m64p_GLattr attr, int value) {
    switch (attr) {
        case M64P_GL_DOUBLEBUFFER: SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, value); break;
        case M64P_GL_BUFFER_SIZE: SDL_GL_SetAttribute(SDL_GL_BUFFER_SIZE, value); break;
        case M64P_GL_DEPTH_SIZE: SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, value); break;
        case M64P_GL_RED_SIZE: SDL_GL_SetAttribute(SDL_GL_RED_SIZE, value); break;
        case M64P_GL_GREEN_SIZE: SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, value); break;
        case M64P_GL_BLUE_SIZE: SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, value); break;
        case M64P_GL_ALPHA_SIZE: SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, value); break;
        case M64P_GL_SWAP_CONTROL: swap_interval = value; break;
        case M64P_GL_MULTISAMPLEBUFFERS: SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, value); break;
        case M64P_GL_MULTISAMPLESAMPLES: SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, value); break;
        case M64P_GL_CONTEXT_MAJOR_VERSION: SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, value); break;
        case M64P_GL_CONTEXT_MINOR_VERSION: SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, value); break;
        case M64P_GL_CONTEXT_PROFILE_MASK:
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                value == M64P_GL_CONTEXT_PROFILE_ES ? SDL_GL_CONTEXT_PROFILE_ES :
                value == M64P_GL_CONTEXT_PROFILE_COMPATIBILITY ? SDL_GL_CONTEXT_PROFILE_COMPATIBILITY :
                SDL_GL_CONTEXT_PROFILE_CORE);
            break;
        default: return M64ERR_INPUT_INVALID;
    }
    return M64ERR_SUCCESS;
}

m64p_error nx_VidExt_GL_GetAttribute(m64p_GLattr attr, int* value) {
    SDL_GLattr sdl_attr;
    switch (attr) {
        case M64P_GL_DOUBLEBUFFER: sdl_attr = SDL_GL_DOUBLEBUFFER; break;
        case M64P_GL_BUFFER_SIZE: sdl_attr = SDL_GL_BUFFER_SIZE; break;
        case M64P_GL_DEPTH_SIZE: sdl_attr = SDL_GL_DEPTH_SIZE; break;
        case M64P_GL_RED_SIZE: sdl_attr = SDL_GL_RED_SIZE; break;
        case M64P_GL_GREEN_SIZE: sdl_attr = SDL_GL_GREEN_SIZE; break;
        case M64P_GL_BLUE_SIZE: sdl_attr = SDL_GL_BLUE_SIZE; break;
        case M64P_GL_ALPHA_SIZE: sdl_attr = SDL_GL_ALPHA_SIZE; break;
        case M64P_GL_SWAP_CONTROL: *value = SDL_GL_GetSwapInterval(); return M64ERR_SUCCESS;
        case M64P_GL_MULTISAMPLEBUFFERS: sdl_attr = SDL_GL_MULTISAMPLEBUFFERS; break;
        case M64P_GL_MULTISAMPLESAMPLES: sdl_attr = SDL_GL_MULTISAMPLESAMPLES; break;
        case M64P_GL_CONTEXT_MAJOR_VERSION: sdl_attr = SDL_GL_CONTEXT_MAJOR_VERSION; break;
        case M64P_GL_CONTEXT_MINOR_VERSION: sdl_attr = SDL_GL_CONTEXT_MINOR_VERSION; break;
        default: return M64ERR_INPUT_INVALID;
    }
    return SDL_GL_GetAttribute(sdl_attr, value) == 0 ? M64ERR_SUCCESS : M64ERR_SYSTEM_FAIL;
}

m64p_error nx_VidExt_GL_SwapBuffers(void) {
    // When the driver supports program binaries, GLideN64's shader save shows a progress screen:
    // it clears the default framebuffer, draws, and swaps from inside the save. Those nested swaps
    // must not present (the cleared frame would flash) and must not start another save: before this
    // guard they recursed until the stack overflowed (port/switch/hosttest on Mesa llvmpipe).
    static bool saving_shaders = false;
    if (saving_shaders) {
        return M64ERR_SUCCESS;
    }
    const bool loading = bar::nx::loading_frame();
    // As an applet (album) the memory for all of them is not there.
    static const bool prefetch_allowed = appletGetAppletType() == AppletType_Application;
    static bool first_frame = true;
    if (first_frame) {
        first_frame = false;
        std::printf("[bar-nx] first frame presented\n");
    }
    // Whether the frame about to be shown has a picture at all (bar.log), every 5 s until the game has shown one.
    // Not for the whole run: reading the picture back waits for the GPU, 50 to 88 ms in a race on the console
    // (bar.log of 2026-12-22, the present max of every perf: line), a hitch every 5 s.
    static uint64_t picture_sampled_at = 0;
    static int last_lit = -2;
    static int lit_samples = 0;
    const uint64_t sample_now = SDL_GetTicks64();
    if (lit_samples < 3 && sample_now - picture_sampled_at >= 5000) {
        picture_sampled_at = sample_now;
        const int lit = bar::nx::sample_picture_lit_percent();
        if ((lit == 0) != (last_lit == 0) || last_lit == -2) {
            std::printf("[bar-nx] picture: %d%% of the middle row lit (%llu ms)\n", lit,
                        static_cast<unsigned long long>(sample_now));
        }
        last_lit = lit;
        lit_samples += lit > 0 ? 1 : 0;
    }
    bar::nx::gl_batch_flush();
    bar::nx::take_menu_picture();
    bar::nx::draw_screen_filter(loading);
    bar::nx::draw_port_menu();
    SDL_GL_SwapWindow(bar::nx::window);
    // While the notice or "Loading" is up there is nothing else to do; later only where the game's pictures are cheap
    // (menus), so that it does not cost a frame.
    if (prefetch_allowed) {
        const double drawn = bar::nx::last_draw_ms();
        bar::nx::hd_pack_prefetch(loading ? 12.0 : drawn < 9.0 ? 4.0 : 0.0);
    }
    // New shaders reach the SD card within 10 s, so the next start compiles them before play. Saved
    // after the present, so whatever the save draws lands in a back buffer the next frame overwrites.
    static uint64_t shaders_saved_at = 0;
    const uint64_t now = SDL_GetTicks64();
    if (now - shaders_saved_at >= 10000) {
        shaders_saved_at = now;
        saving_shaders = true;
        bar::nx::save_gliden64_shaders();
        saving_shaders = false;
    }
    return M64ERR_SUCCESS;
}

uint32_t nx_VidExt_GL_GetDefaultFramebuffer(void) { return 0; }

m64p_error CorePluginGetVersion(m64p_plugin_type* type, int* version, int* api_version, const char** name, int* caps) {
    if (type) *type = M64PLUGIN_CORE;
    if (version) *version = 0x020600;
    if (api_version) *api_version = 0x020001;
    if (name) *name = "BAR Switch core";
    if (caps) *caps = 0;
    return M64ERR_SUCCESS;
}

void* dlsym(void*, const char* name) {
    struct Entry { const char* name; void* fn; };
    static const Entry table[] = {
#define CORE_FN(fn) {#fn, reinterpret_cast<void*>(&nx_##fn)}
        CORE_FN(ConfigOpenSection), CORE_FN(ConfigDeleteSection), CORE_FN(ConfigSaveSection),
        CORE_FN(ConfigSaveFile), CORE_FN(ConfigSetDefaultInt), CORE_FN(ConfigSetDefaultFloat),
        CORE_FN(ConfigSetDefaultBool), CORE_FN(ConfigSetDefaultString), CORE_FN(ConfigGetParamInt),
        CORE_FN(ConfigGetParamFloat), CORE_FN(ConfigGetParamBool), CORE_FN(ConfigGetParamString),
        CORE_FN(ConfigExternalOpen), CORE_FN(ConfigExternalClose), CORE_FN(ConfigExternalGetParameter),
        CORE_FN(ConfigGetSharedDataFilepath), CORE_FN(ConfigGetUserConfigPath),
        CORE_FN(ConfigGetUserDataPath), CORE_FN(ConfigGetUserCachePath),
        CORE_FN(VidExt_Init), CORE_FN(VidExt_Quit), CORE_FN(VidExt_ListFullscreenModes),
        CORE_FN(VidExt_ListFullscreenRates), CORE_FN(VidExt_SetVideoMode),
        CORE_FN(VidExt_SetVideoModeWithRate), CORE_FN(VidExt_ResizeWindow), CORE_FN(VidExt_SetCaption),
        CORE_FN(VidExt_ToggleFullScreen), CORE_FN(VidExt_GL_GetProcAddress),
        CORE_FN(VidExt_GL_SetAttribute), CORE_FN(VidExt_GL_GetAttribute),
        CORE_FN(VidExt_GL_SwapBuffers), CORE_FN(VidExt_GL_GetDefaultFramebuffer),
#undef CORE_FN
        {"PluginGetVersion", reinterpret_cast<void*>(&CorePluginGetVersion)},
    };
    for (const Entry& entry : table) {
        if (std::strcmp(entry.name, name) == 0) {
            return entry.fn;
        }
    }
    std::fprintf(stderr, "[bar-nx] core symbol not provided: %s\n", name);
    return nullptr;
}

} // extern "C"

// Values GLideN64 must not pick by itself on a 720p Tegra X1. GLideN64's own ConfigSetDefault*
// calls run after this and keep whatever is already set.
void bar::nx::seed_gliden64_config() {
    const Settings& s = settings();
    m64p_handle general;
    m64p_handle gliden;
    nx_ConfigOpenSection("Video-General", &general);
    nx_ConfigOpenSection("Video-GLideN64", &gliden);
    set_param(general, "Fullscreen", bool_param(true), false);
    set_param(general, "ScreenWidth", int_param(screen_width()), false);
    set_param(general, "ScreenHeight", int_param(screen_height()), false);
    set_param(general, "VerticalSync", bool_param(true), false);
    set_param(gliden, "UseNativeResolutionFactor", int_param(resolution_now()), false);
    // The menus' mode to start with: 1 = 4:3, 0 = stretched. render_gliden64.cpp switches to 3
    // (adjust: 3D widened to 16:9, 2D kept at its proportions) while racing.
    set_param(gliden, "AspectRatio", int_param(s.stretch != 0 ? 0 : 1), false);
    // GL calls on their own thread measured worse on the Switch's CPU (DK64Recomp-NX).
    set_param(gliden, "ThreadedVideo", bool_param(false), false);
    set_param(gliden, "bilinearMode", bool_param(s.bilinear != 0), false);
    // The port has its own HD textures (hd_pack.cpp); GLideN64's packs stay off.
    set_param(gliden, "txHiresEnable", bool_param(false), false);
    set_param(gliden, "ShowFPS", bool_param(false), false);
    set_param(gliden, "EnableShadersStorage", bool_param(true), false);
    // A CPU depth render every frame only feeds games that read the depth buffer back; it costs
    // frame time on the Switch.
    set_param(gliden, "EnableCopyDepthToRDRAM", int_param(0), false);
    // Mount Mayhem's haze reads the depth buffer back (GLideN64's texturedRectShadowMap, a ZLUT and the
    // game's TLUT), and needs the depth GLideN64's shaders write: without gl_FragDepth, whole trees and
    // cliffs stayed sharp inside the fog (host test 2026-12-20, runs fog11 against fog12, same frame).
    // 0.5.0 turned it off to keep the GPU's early depth test; that was never measured on the console,
    // and the host test (llvmpipe) shows no cost difference.
    set_param(gliden, "EnableFragmentDepthWrite", bool_param(true), false);
    // GPU work BAR does not need, for 3x on the Switch's GPU. Boot to a race in the host test at 3x
    // (2026-12-19, run opt3 against final) drew the same logos, menus, film-roll transitions and race
    // without them. The colour copy is a blit and a read-back every frame for games that read their
    // framebuffer with the CPU; and BAR shows at most 30 new frames a second, so presenting only when
    // the VI origin changes skips every other full-screen blit and vsync wait.
    set_param(gliden, "EnableCopyColorToRDRAM", int_param(0), false);
    set_param(gliden, "BufferSwapMode", int_param(1), false);
    // The game's full-screen pictures and titles are strips of 6 rows, and the last strip of each 64-row
    // piece has 4 but is declared with 6. At 2x and more the bilinear filter blended its last line with the
    // row after it, whatever texture memory held there: a line of white dots across the VW logo and the
    // Coventry Cove title. This keeps a rectangle's texture coordinates to the texels the N64 would read.
    set_param(gliden, "EnableTexCoordBounds", int_param(1), false);
    // settings.ini gliden64.<Option> lines come last and win.
    for (const auto& [name, value] : s.gliden64) {
        set_param(gliden, name.c_str(), int_param(value), false);
    }
    // GLideN64 dumps through its texture filter, which it only starts for a texture pack: a dump with
    // no pack crashed on the first texture (port/switch/hosttest, null txfilter state).
    if (nx_ConfigGetParamInt(gliden, "txDump") != 0) {
        set_param(gliden, "txHiresEnable", bool_param(true), false);
    }
}
