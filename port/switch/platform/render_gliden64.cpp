// platform/render_gliden64.cpp - GLideN64 behind ultramodern's RendererContext.
//
// The PC port renders with RT64, which needs Vulkan, D3D12 or Metal; none exists on the Switch.
// GLideN64 is a mature HLE renderer for the same microcode (BAR draws through stock F3DEX2, see
// docs/technical/06-graphics.md) and runs on the Switch's OpenGL (mesa/nouveau). It is driven the
// way a mupen64plus core drives it: a GFX_INFO over the recompiled game's RDRAM, ProcessDList() per
// graphics task and UpdateScreen() per VI. RDRAM already has the layout GLideN64 expects (32-bit
// words in host byte order), because that is what the recompiled code writes.
//
// Adapted from DK64Recomp-NX (https://github.com/Trinalord777/DK64Recomp-NX, GPL-3.0), without its
// DK64-specific frame interpolation and RT64 extended-GBI emulation.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>

#define M64P_PLUGIN_PROTOTYPES 1
#include <SDL.h>

#include "m64p_common.h"
#include "m64p_plugin.h"

#include "ultramodern/renderer_context.hpp"

#include "hd_pack.h"
#include "platform.h"
#include "port_menu.h"

namespace ultramodern {
    // events.cpp (__SWITCH__): VI screen updates not queued because one was still pending.
    uint64_t folded_screen_updates();
    // events.cpp (__SWITCH__): RDP completions not sent because BAR's scheduler had faked them.
    uint64_t dropped_dp_completions();
    // events.cpp (__SWITCH__): VIs kept from the game because a picture was taking long.
    uint64_t held_vis();
}

// src/main/bar_state_change.cpp: one line about the game's scheduler.
extern "C" void bar_log_scheduler(uint8_t* rdram);

#if defined(BAR_HOSTTEST)
// hosttest/sdl_egl.cpp: optional extra cost per graphics task (BAR_HOSTTEST_GFX_DELAY_MS).
extern "C" void bar_hosttest_after_dl();
// hosttest/libnx_host.cpp: values written into the game's memory at a time (BAR_HOSTTEST_POKE).
extern "C" void bar_hosttest_poke(uint8_t* rdram);
extern "C" void bar_hosttest_rom_textures(uint8_t* rdram, uint8_t* dmem);
#endif

namespace {
    // osSpTaskLoad leaves the OSTask at the end of DMEM, where the graphics microcode reads it.
    constexpr uint32_t TASK_DMEM_OFFSET = 0xFC0;
    constexpr uint32_t KSEG_MASK = 0x1FFFFFFF;
    // The exact 20-byte internal name at ROM offset 0x20: GLideN64 keys per-game handling on it
    // (GraphicsDrawer.cpp gives "BEETLE" its texrect shadow-map path for the car shadows).
    constexpr char ROM_NAME[] = "Beetle Adventure Rac";

    uint64_t g_last_draw_us = 0;        // the last display list, graphics thread

    uint8_t dmem[0x1000];
    uint8_t imem[0x1000];
    uint8_t rom_header[0x40];
    unsigned int mi_intr_reg;
    unsigned int sp_status_reg;
    unsigned int dpc_start_reg, dpc_end_reg, dpc_current_reg, dpc_status_reg;
    unsigned int dpc_clock_reg, dpc_bufbusy_reg, dpc_pipebusy_reg, dpc_tmem_reg;
    // The N64's RDRAM with the Expansion Pak (BAR's heap tops out at 0x80400000; the high-resolution
    // mode uses the upper 4 MB). GLideN64 masks physical addresses with this size.
    unsigned int rdram_size = 0x800000;

    // ultramodern signals SP/DP completion itself once send_dl returns.
    void check_interrupts() {}

    // Per-task record of display-list commands GLideN64 could not interpret. A stock F3DEX2 game
    // only produces those when the list was overwritten while it was being drawn, so they are
    // counted rather than logged one by one, and send_dl() reports the first one of each task.
    struct BadCommands {
        uint32_t task = 0;
        uint32_t data_ptr = 0;
        uint32_t unknown = 0;
        uint32_t vertex = 0;
        uint32_t depth = 0;
        uint32_t stack[18] = {};
        char first[96] = {};
    } bad;

    void debug_callback(void*, int level, const char* message) {
        if (level > M64MSG_WARNING) {
            return;
        }
        const bool unknown = std::strstr(message, "UNKNOWN GBI COMMAND") != nullptr;
        const bool vertex = !unknown && std::strstr(message, "Vertex outside buffer") != nullptr;
        if (unknown || vertex) {
            if (bad.unknown + bad.vertex == 0) {
                bad.depth = bar::nx::gliden64_dl_position(bad.stack);
                std::snprintf(bad.first, sizeof(bad.first), "%s", message);
            }
            (unknown ? bad.unknown : bad.vertex)++;
            return;
        }
        std::fprintf(stderr, "[GLideN64] %s\n", message);
    }

    void report_bad_commands() {
        if (bad.unknown + bad.vertex == 0) {
            return;
        }
        static uint32_t reported = 0;
        if (++reported <= 200) {
            char stack[18 * 11 + 1] = {};
            size_t used = 0;
            for (uint32_t i = 0; i <= bad.depth && used + 11 < sizeof(stack); i++) {
                used += std::snprintf(stack + used, sizeof(stack) - used, " %08X", bad.stack[i]);
            }
            std::fprintf(stderr,
                         "[bar-nx] gfx task %u (list 0x%08X): %u unknown commands, %u bad vertex loads; first: %s;"
                         " list stack%s\n",
                         bad.task, bad.data_ptr, bad.unknown, bad.vertex, bad.first, stack);
        }
        bad.unknown = 0;
        bad.vertex = 0;
    }

    // One bar.log line every 5 s while the game runs: how many graphics tasks were drawn and
    // screens presented, how long each took on the graphics thread, and how many VI screen updates
    // the runtime folded together because the graphics thread was still busy (events.cpp). A
    // console that draws slowly shows up here without a video.
    struct Perf {
        using clock = std::chrono::steady_clock;
        clock::time_point since = clock::now();
        uint32_t tasks = 0;
        uint32_t screens = 0;
        uint64_t draw_us = 0;
        uint64_t draw_max_us = 0;
        uint64_t screen_us = 0;
        uint64_t screen_max_us = 0;
        uint64_t folded_at_start = 0;
        double driver_ms = 0;        // of the drawing, what OpenGL took
    } perf;

    uint64_t elapsed_us(Perf::clock::time_point start) {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(Perf::clock::now() - start).count());
    }

    uint8_t* game_rdram = nullptr;

    void report_perf() {
        const double seconds = std::chrono::duration<double>(Perf::clock::now() - perf.since).count();
        if (seconds < 5.0) {
            return;
        }
        const uint64_t folded = ultramodern::folded_screen_updates();
        std::fprintf(stderr,
                     "[bar-nx] perf: %.1f frames/s drawn, %.1f presents/s, draw avg %.1f ms (driver %.1f) max %.1f ms,"
                     " present avg %.1f ms max %.1f ms, %llu VI updates folded, gfx thread %.0f%% drawing"
                     " %.0f%% presenting, %llu RDP completions the game faked (since start); held VIs %llu\n",
                     perf.tasks / seconds, perf.screens / seconds,
                     perf.tasks ? perf.draw_us / 1000.0 / perf.tasks : 0.0,
                     perf.tasks ? perf.driver_ms / perf.tasks : 0.0, perf.draw_max_us / 1000.0,
                     perf.screens ? perf.screen_us / 1000.0 / perf.screens : 0.0, perf.screen_max_us / 1000.0,
                     static_cast<unsigned long long>(folded - perf.folded_at_start),
                     perf.draw_us / 10000.0 / seconds, perf.screen_us / 10000.0 / seconds,
                     static_cast<unsigned long long>(ultramodern::dropped_dp_completions()),
                     static_cast<unsigned long long>(ultramodern::held_vis()));
        bar::nx::gl_batch_report(perf.tasks);
        // Two windows without a single graphics task: the game is stuck (loads take less). Say where, once.
        static int idle_windows = 0;
        idle_windows = perf.tasks == 0 ? idle_windows + 1 : 0;
        if (idle_windows == 2 && game_rdram != nullptr) {
            bar_log_scheduler(game_rdram);
        }
        perf = Perf{};
        perf.folded_at_start = folded;
    }

    // Racing state, pushed by the game-state hook in src/main/os_unimpl_stubs.cpp once per controller
    // poll (game thread), read on the gfx thread. "Racing" is the PC port's HUD-anchoring condition:
    // game state 5, the countdown or the race running, no replay, a human player still racing.
    std::atomic<int> g_racing{0};
    // The game's pause flag, from the same hook. A paused race stays in 16:9 but drops the HUD
    // anchoring: the pause menu's lower lines sit in the HUD's bottom band, and its darkened backdrop
    // is orthographic like the speedometer needle, so anchoring pulled both to the edges (host test,
    // 2026-12-20, run ms3).
    std::atomic<int> g_paused{0};
    std::atomic<unsigned int> g_game_state{0};
    std::atomic<uint32_t> g_drawn_frames{0};

    // GLideN64 AspectRatio values (Config.h).
    constexpr int kAspectStretch = 0;
    constexpr int kAspect43 = 1;
    constexpr int kAspectAdjust43 = 3;
    int g_current_aspect = -1;
    int g_current_resolution = -1;
    // What shows a track without being a race: 16:9 without the HUD anchoring. 1 = the intro's clips and the demo
    // of an idle menu, 2 = the overview before a race, its result and its replay (os_unimpl_stubs.cpp).
    std::atomic<int> g_wide_scene{0};
    int g_wide_scene_shown = 0;
    bool g_blend_at_once = false;
    // The change between the menus' 4:3 and the race's 16:9 is animated: the picture widens (or
    // narrows) over kBlendSeconds, eased, instead of jumping. g_blend is how far it is (0 = 4:3,
    // 1 = 16:9); only used between those two modes, a stretched menu still switches at once. Measured
    // in time, not screen updates: the host test draws 17 frames a second and the console 30 to 60.
    constexpr float kBlendSeconds = 0.4f;
    float g_blend = 0.0f;
    std::chrono::steady_clock::time_point g_blend_last{};

    // Smoothstep.
    float ease(float t) {
        return t * t * (3.0f - 2.0f * t);
    }

    // GLideN64 reads the header as 32-bit host-order words, like the ROM image mupen64plus keeps.
    void build_rom_header() {
        std::memset(rom_header, 0, sizeof(rom_header));
        for (size_t i = 0; i < sizeof(ROM_NAME) - 1; i++) {
            rom_header[(0x20 + i) ^ 3] = static_cast<uint8_t>(ROM_NAME[i]);
        }
    }

    uint32_t to_physical(uint32_t address) {
        return address & KSEG_MASK;
    }

    const std::string& hd_path() {
        static const std::string path = (bar::nx::data_dir() / "hd_textures.bin").string();
        return path;
    }

    class GLideN64RendererContext final : public ultramodern::renderer::RendererContext {
    public:
        explicit GLideN64RendererContext(uint8_t* rdram) {
            chosen_api = ultramodern::renderer::GraphicsApi::Auto;
            setup_result = ultramodern::renderer::SetupResult::GraphicsDeviceNotFound;
            bar::nx::seed_gliden64_config();
            if (bar::nx::hd_textures_now()) {
                bar::nx::hd_pack_open(hd_path());
            }
            build_rom_header();

            if (PluginStartup(nullptr, nullptr, debug_callback) != M64ERR_SUCCESS) {
                std::fprintf(stderr, "[bar-nx] GLideN64 PluginStartup failed\n");
                return;
            }

            auto* vi = ultramodern::renderer::get_vi_regs();
            GFX_INFO info{};
            info.HEADER = rom_header;
            info.RDRAM = rdram;
            game_rdram = rdram;
            info.DMEM = dmem;
            info.IMEM = imem;
            info.MI_INTR_REG = &mi_intr_reg;
            info.DPC_START_REG = &dpc_start_reg;
            info.DPC_END_REG = &dpc_end_reg;
            info.DPC_CURRENT_REG = &dpc_current_reg;
            info.DPC_STATUS_REG = &dpc_status_reg;
            info.DPC_CLOCK_REG = &dpc_clock_reg;
            info.DPC_BUFBUSY_REG = &dpc_bufbusy_reg;
            info.DPC_PIPEBUSY_REG = &dpc_pipebusy_reg;
            info.DPC_TMEM_REG = &dpc_tmem_reg;
            info.VI_STATUS_REG = &vi->VI_STATUS_REG;
            info.VI_ORIGIN_REG = &vi->VI_ORIGIN_REG;
            info.VI_WIDTH_REG = &vi->VI_WIDTH_REG;
            info.VI_INTR_REG = &vi->VI_INTR_REG;
            info.VI_V_CURRENT_LINE_REG = &vi->VI_V_CURRENT_LINE_REG;
            info.VI_TIMING_REG = &vi->VI_TIMING_REG;
            info.VI_V_SYNC_REG = &vi->VI_V_SYNC_REG;
            info.VI_H_SYNC_REG = &vi->VI_H_SYNC_REG;
            info.VI_LEAP_REG = &vi->VI_LEAP_REG;
            info.VI_H_START_REG = &vi->VI_H_START_REG;
            info.VI_V_START_REG = &vi->VI_V_START_REG;
            info.VI_V_BURST_REG = &vi->VI_V_BURST_REG;
            info.VI_X_SCALE_REG = &vi->VI_X_SCALE_REG;
            info.VI_Y_SCALE_REG = &vi->VI_Y_SCALE_REG;
            info.CheckInterrupts = check_interrupts;
            info.version = 2;
            info.SP_STATUS_REG = &sp_status_reg;
            info.RDRAM_SIZE = &rdram_size;

            if (!InitiateGFX(info)) {
                std::fprintf(stderr, "[bar-nx] GLideN64 InitiateGFX failed\n");
                return;
            }
            const auto rom_open_start = Perf::clock::now();
            if (!RomOpen()) {
                std::fprintf(stderr, "[bar-nx] GLideN64 RomOpen failed (no OpenGL context?)\n");
                return;
            }
            bar::nx::log_gliden64_info(elapsed_us(rom_open_start) / 1000.0);
            std::printf("[bar-nx] GLideN64 ready\n");
            setup_result = ultramodern::renderer::SetupResult::Success;
            opened = true;
        }

        ~GLideN64RendererContext() override {
            shutdown();
        }

        bool valid() override { return opened; }

        bool update_config(const ultramodern::renderer::GraphicsConfig&, const ultramodern::renderer::GraphicsConfig&) override {
            return true;
        }

        void enable_instant_present() override {}

        void send_dl(const OSTask* task) override {
            // Lay the task out in DMEM as osSpTaskLoad does, with physical addresses.
            const OSTask_s& t = task->t;
            const uint32_t words[16] = {
                t.type, t.flags,
                to_physical(t.ucode_boot), t.ucode_boot_size,
                to_physical(t.ucode), t.ucode_size,
                to_physical(t.ucode_data), t.ucode_data_size,
                to_physical(t.dram_stack), t.dram_stack_size,
                to_physical(t.output_buff), t.output_buff_size,
                to_physical(t.data_ptr), t.data_size,
                to_physical(t.yield_data_ptr), t.yield_data_size,
            };
            std::memcpy(&dmem[TASK_DMEM_OFFSET], words, sizeof(words));
            // HALT | BROKE | TASKDONE, set before ProcessDList as GFX_INFO v2 requires.
            sp_status_reg = 0x0203;
            bad.task++;
            bad.data_ptr = to_physical(t.data_ptr);
            const auto start = Perf::clock::now();
            const double driver_before = bar::nx::gl_batch_ms();
            bar::nx::begin_gliden64_scene(
                g_racing.load(std::memory_order_relaxed) != 0 || g_wide_scene.load(std::memory_order_relaxed) != 0,
                bar::nx::antialias_now());
            ProcessDList();
            bar::nx::end_gliden64_scene();
            perf.driver_ms += bar::nx::gl_batch_ms() - driver_before;
#if defined(BAR_HOSTTEST)
            bar_hosttest_after_dl();
            bar_hosttest_poke(game_rdram);
            bar_hosttest_rom_textures(game_rdram, dmem);
#endif
            const uint64_t us = elapsed_us(start);
            g_last_draw_us = us;
            perf.tasks++;
            g_drawn_frames.fetch_add(1, std::memory_order_relaxed);
            perf.draw_us += us;
            perf.draw_max_us = std::max(perf.draw_max_us, us);
            report_bad_commands();
        }

        void send_dummy_workload(uint32_t) override {}

        void update_screen() override {
            // Between two frames: Options > Resolution, and the race in 16:9 with everything else in the
            // menus' mode.
            const int resolution = bar::nx::resolution_now();
            if (resolution != g_current_resolution) {
                if (g_current_resolution >= 0) {
                    bar::nx::set_gliden64_resolution(resolution);
                    std::printf("[bar-nx] resolution: %dx\n", resolution);
                }
                g_current_resolution = resolution;
            }
            const int aspect = bar::nx::wanted_gliden64_aspect();
            if (aspect != g_current_aspect) {
                const bool blendable = (aspect == kAspectAdjust43 && g_current_aspect == kAspect43) ||
                                       (aspect == kAspect43 && g_current_aspect == kAspectAdjust43);
                if (g_current_aspect >= 0 && !blendable) {
                    bar::nx::set_gliden64_aspect(aspect);
                    g_blend = aspect == kAspectAdjust43 ? 1.0f : 0.0f;
                }
                g_current_aspect = aspect;
                // The intro and the demo start and end with a cut or a black screen, the overview before a race
                // starts with one: no animation. Leaving a race for the menus keeps it.
                const int scene = g_wide_scene.load(std::memory_order_relaxed);
                g_blend_at_once = scene != 0 || g_wide_scene_shown == 1;
                g_wide_scene_shown = scene;
                std::printf("[bar-nx] aspect: %s (game state %u)\n",
                            aspect == kAspectAdjust43 ? "16:9" : aspect == kAspectStretch ? "stretched" : "4:3",
                            g_game_state.load(std::memory_order_relaxed));
            }
            const auto blend_now = std::chrono::steady_clock::now();
            // At most a tenth of a second per update, so one long frame (a load) does not skip most of it.
            const float blend_dt = std::min(std::chrono::duration<float>(blend_now - g_blend_last).count(), 0.1f);
            g_blend_last = blend_now;
            const float blend_target = g_current_aspect == kAspectAdjust43 ? 1.0f : 0.0f;
            if ((g_current_aspect == kAspectAdjust43 || g_current_aspect == kAspect43) && g_blend != blend_target) {
                const float step = g_blend_at_once ? 1.0f : blend_dt / kBlendSeconds;
                g_blend = blend_target > g_blend ? std::min(g_blend + step, 1.0f) : std::max(g_blend - step, 0.0f);
                bar::nx::set_gliden64_blend(ease(g_blend));
            }
            bar::nx::set_gliden64_hud_anchor(g_racing.load(std::memory_order_relaxed) != 0 && g_current_aspect == kAspectAdjust43 &&
                                             bar::nx::settings().hud_edges != 0 &&
                                             g_paused.load(std::memory_order_relaxed) == 0,
                                             g_game_state.load(std::memory_order_relaxed) == 6,
                                             g_racing.load(std::memory_order_relaxed) != 0 && g_current_aspect == kAspect43);
            bar::nx::use_hd_textures(bar::nx::hd_textures_now(), hd_path());
            static bool menu = false;
            const bool menu_now = bar::nx::port_menu_open();
            if (menu || menu_now) {
                bar::nx::show_gliden64_again();     // and once without it when it has closed
            }
            menu = menu_now;
            const auto start = Perf::clock::now();
            UpdateScreen();
            const uint64_t us = elapsed_us(start);
            perf.screens++;
            perf.screen_us += us;
            perf.screen_max_us = std::max(perf.screen_max_us, us);
            bar::nx::mark_vi_ticked();
            report_perf();
        }

        void shutdown() override {
            if (bar::nx::restarting()) {     // all of it goes with the context, which the main thread closes
                SDL_GL_MakeCurrent(bar::nx::window, nullptr);
                opened = false;
            }
            if (opened) {
                RomClosed();
                PluginShutdown();
                opened = false;
            }
        }

        uint32_t get_display_framerate() const override { return 60; }
        float get_resolution_scale() const override { return 1.0f; }

    private:
        bool opened = false;
    };
}

extern "C" void bar_rt64_set_hud_anchor(int racing) {
    g_racing.store(racing != 0 ? 1 : 0, std::memory_order_relaxed);
}

extern "C" void bar_nx_set_wide_scene(int wide) {
    g_wide_scene.store(wide, std::memory_order_relaxed);
}

extern "C" void bar_rt64_set_game_state(unsigned int state) {
    g_game_state.store(state, std::memory_order_relaxed);
}

extern "C" void bar_rt64_set_hud_paused(int paused) {
    g_paused.store(paused != 0 ? 1 : 0, std::memory_order_relaxed);
}

// A race or a Beetle Battle is on the screen, without the pause menu.
bool bar::nx::driving_now() {
    const unsigned state = g_game_state.load(std::memory_order_relaxed);
    return (state == 5 || state == 6) && g_paused.load(std::memory_order_relaxed) == 0;
}

bool bar::nx::race_now() {
    const unsigned state = g_game_state.load(std::memory_order_relaxed);
    return state == 5 || state == 6;
}

uint32_t bar::nx::drawn_frames() {
    return g_drawn_frames.load(std::memory_order_relaxed);
}

double bar::nx::last_draw_ms() {
    return g_last_draw_us / 1000.0;
}

// 16:9 needs a resolution of 1x or more: at 0 (the screen's resolution) the framebuffers are sized
// from the window's 4:3 or 16:9 area, so the mode could not change without rebuilding them.
int bar::nx::wanted_gliden64_aspect() {
    const Settings& s = settings();
    const int menus = s.stretch != 0 ? kAspectStretch : kAspect43;
    // Changed in the port's menu, it takes effect when that closes: the picture behind the menu is the last one the paused
    // game drew, for the other width.
    static bool allowed = widescreen_now();
    if (!port_menu_open()) allowed = widescreen_now();
    if (!allowed || resolution_now() == 0) {
        return menus;
    }
    const bool wide = g_racing.load(std::memory_order_relaxed) != 0 || g_wide_scene.load(std::memory_order_relaxed) != 0;
    return wide ? kAspectAdjust43 : menus;
}

std::unique_ptr<ultramodern::renderer::RendererContext> bar::nx::create_render_context(
    uint8_t* rdram, ultramodern::renderer::WindowHandle, bool) {
    return std::make_unique<GLideN64RendererContext>(rdram);
}
