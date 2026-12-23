#include <thread>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>    // BAR FPS probe
#include <cstdlib>   // BAR FPS probe (getenv)
#include <variant>
#include <unordered_map>
#include <utility>
#include <mutex>
#include <queue>
#include <cstring>

#include "blockingconcurrentqueue.h"

#include "ultramodern/ultra64.h"
#include "ultramodern/ultramodern.hpp"
#include "ultramodern/extensions.h"

#include "ultramodern/rsp.hpp"
#include "ultramodern/renderer_context.hpp"

static ultramodern::events::callbacks_t events_callbacks{};

void ultramodern::events::set_callbacks(const ultramodern::events::callbacks_t& callbacks) {
    events_callbacks = callbacks;
}

struct SpTaskAction {
    OSTask task;
};

// A task for the SP task thread. The OSTask is copied when the game starts it, as osSpTaskLoad copies it
// into DMEM on the console: by the time the thread picks it up the game may have reused the memory. BAR
// does on every change of game state, 0.2 s after it unloaded its audio modules (uvSetGameState), and the
// thread then ran a zeroed task ("RSP task type 0").
struct SpThreadTask {
    OSTask task;
    bool quit;
};

struct ScreenUpdateAction {
    ultramodern::renderer::ViRegs regs;
};

struct UpdateConfigAction {
};

struct DummyWorkloadAction {
    int32_t fb_address;
};

using Action = std::variant<SpTaskAction, ScreenUpdateAction, UpdateConfigAction, DummyWorkloadAction>;

struct ViState {
    const OSViMode* mode = nullptr;
    PTR(void) framebuffer;
    PTR(OSMesg) mq;
    OSMesg msg;
    uint32_t state;
    uint32_t control;
    int retrace_count = 1;
};

#define VI_STATE_BLACK 0x20
#define VI_STATE_REPEATLINE 0x40

static struct {
    struct {
        std::thread thread;
        int cur_state;
        int field;
        ViState states[2];
        ultramodern::renderer::ViRegs regs;
        ultramodern::renderer::ViRegs update_screen_regs;

        ViState* get_next_state() {
            return &states[cur_state ^ 1];
        }
        ViState* get_cur_state() {
            return &states[cur_state];
        }
        void update_vi() {
            ViState* next_state = get_next_state();
            const OSViMode* next_mode = next_state->mode;
            if (next_mode == nullptr) {
                // Skip the update if the next mode hasn't been set yet.
                return;
            }

            const OSViCommonRegs* common_regs = &next_mode->comRegs;
            const OSViFieldRegs* field_regs = &next_mode->fldRegs[field];
            PTR(void) framebuffer = osVirtualToPhysical(next_state->framebuffer);
            PTR(void) origin = framebuffer + field_regs->origin;

            // Process the VI state flags.
            uint32_t hStart = common_regs->hStart;
            if (next_state->state & VI_STATE_BLACK) {
                hStart = 0;
            }

            uint32_t yScale = field_regs->yScale;
            if (next_state->state & VI_STATE_REPEATLINE) {
                yScale = 0;
                origin = framebuffer;
            }

            // TODO implement osViFade

            // Update VI registers.
            regs.VI_ORIGIN_REG = origin;
            regs.VI_WIDTH_REG = common_regs->width;
            regs.VI_TIMING_REG = common_regs->burst;
            regs.VI_V_SYNC_REG = common_regs->vSync;
            regs.VI_H_SYNC_REG = common_regs->hSync;
            regs.VI_LEAP_REG = common_regs->leap;
            regs.VI_H_START_REG = hStart;
            regs.VI_V_START_REG = field_regs->vStart; // TODO implement osViExtendVStart
            regs.VI_V_BURST_REG = field_regs->vBurst;
            regs.VI_INTR_REG = field_regs->vIntr;
            regs.VI_X_SCALE_REG = common_regs->xScale; // TODO implement osViSetXScale
            regs.VI_Y_SCALE_REG = yScale; // TODO implement osViSetYScale
            regs.VI_STATUS_REG = next_state->control;
            
            // Swap VI states.
            cur_state ^= 1;
            *get_next_state() = *get_cur_state();
        }
    } vi;
    struct {
        std::thread gfx_thread;
        std::thread task_thread;
        PTR(OSMesgQueue) mq = NULLPTR;
        OSMesg msg = (OSMesg)0;
    } sp;
    struct {
        PTR(OSMesgQueue) mq = NULLPTR;
        OSMesg msg = (OSMesg)0;
    } dp;
    struct {
        PTR(OSMesgQueue) mq = NULLPTR;
        OSMesg msg = (OSMesg)0;
    } ai;
    struct {
        PTR(OSMesgQueue) mq = NULLPTR;
        OSMesg msg = (OSMesg)0;
    } si;
    // The same message queue may be used for multiple events, so share a mutex for all of them
    std::mutex message_mutex;
    uint8_t* rdram;
    moodycamel::BlockingConcurrentQueue<Action> action_queue{};
    moodycamel::BlockingConcurrentQueue<SpThreadTask> sp_task_queue{};
    moodycamel::ConcurrentQueue<OSThread*> deleted_threads{};
} events_context{};

ultramodern::renderer::ViRegs* ultramodern::renderer::get_vi_regs() {
    return &events_context.vi.update_screen_regs;
}

// Save states (savestate.cpp). A mode is saved as its place in the N64's memory; the dummies used before the game
// starts are not in it and keep what is there now.
void ultramodern::save_events(RDRAM_ARG SavedRuntime& saved) {
    std::lock_guard lock{ events_context.message_mutex };
    const auto event = [&](int i, const auto& e) { saved.event_queue[i] = (uint32_t)e.mq; saved.event_message[i] = (uint32_t)e.msg; };
    event(0, events_context.sp);
    event(1, events_context.dp);
    event(2, events_context.ai);
    event(3, events_context.si);
    for (int i = 0; i < 2; i++) {
        const ViState& from = i == 0 ? *events_context.vi.get_cur_state() : *events_context.vi.get_next_state();
        const uint8_t* const mode = reinterpret_cast<const uint8_t*>(from.mode);
        const bool in_memory = mode >= rdram && mode < rdram + 0x800000;
        saved.vi[i] = { in_memory ? 0x80000000u + (uint32_t)(mode - rdram) : 0u, (uint32_t)from.framebuffer, (uint32_t)from.mq,
                        (uint32_t)from.msg, from.state, from.control, (uint32_t)from.retrace_count };
    }
    static_assert(sizeof(events_context.vi.regs) <= sizeof(saved.vi_regs));
    std::memcpy(saved.vi_regs, &events_context.vi.regs, sizeof(events_context.vi.regs));
}

void ultramodern::load_events(RDRAM_ARG const SavedRuntime& saved) {
    std::lock_guard lock{ events_context.message_mutex };
    const auto event = [&](int i, auto& e) { e.mq = (PTR(OSMesgQueue))saved.event_queue[i]; e.msg = (OSMesg)saved.event_message[i]; };
    event(0, events_context.sp);
    event(1, events_context.dp);
    event(2, events_context.ai);
    event(3, events_context.si);
    for (int i = 0; i < 2; i++) {
        ViState& to = i == 0 ? *events_context.vi.get_cur_state() : *events_context.vi.get_next_state();
        const SavedVi& from = saved.vi[i];
        if (from.mode != 0) to.mode = TO_PTR(OSViMode, (PTR(OSViMode))from.mode);
        to.framebuffer = (PTR(void))from.framebuffer;
        to.mq = (PTR(OSMesg))from.mq;
        to.msg = (OSMesg)from.msg;
        to.state = from.state;
        to.control = from.control;
        to.retrace_count = (int)from.retrace_count;
    }
    std::memcpy(&events_context.vi.regs, saved.vi_regs, sizeof(events_context.vi.regs));
}

extern "C" void osSetEventMesg(RDRAM_ARG OSEvent event_id, PTR(OSMesgQueue) mq_, OSMesg msg) {
    std::lock_guard lock{ events_context.message_mutex };

    switch (event_id) {
        case OS_EVENT_SP:
            events_context.sp.msg = msg;
            events_context.sp.mq = mq_;
            break;
        case OS_EVENT_DP:
            events_context.dp.msg = msg;
            events_context.dp.mq = mq_;
            break;
        case OS_EVENT_AI:
            events_context.ai.msg = msg;
            events_context.ai.mq = mq_;
            break;
        case OS_EVENT_SI:
            events_context.si.msg = msg;
            events_context.si.mq = mq_;
    }
}

extern "C" void osViSetEvent(RDRAM_ARG PTR(OSMesgQueue) mq_, OSMesg msg, u32 retrace_count) {
    std::lock_guard lock{ events_context.message_mutex };
    ViState* next_state = events_context.vi.get_next_state();
    next_state->mq = mq_;
    next_state->msg = msg;
    next_state->retrace_count = retrace_count;
}

uint64_t total_vis = 0;


extern std::atomic_bool exited;
extern moodycamel::LightweightSemaphore graphics_shutdown_ready;

void set_dummy_vi(bool odd);

// Pause state for the in-game pause menu. While paused, vi_thread_func still posts ScreenUpdateAction
// (the render context re-renders the last frame so the overlay stays live) but stops sending VI/AI
// events to the game, freezing the simulation at a frame boundary (it blocks in osRecvMesg).
static std::atomic<bool> g_sim_paused{false};
void ultramodern::set_paused(bool paused) { g_sim_paused.store(paused, std::memory_order_relaxed); }
bool ultramodern::is_paused() { return g_sim_paused.load(std::memory_order_relaxed); }

#if defined(__SWITCH__)
// The Switch presents with vsync: each screen update the graphics thread handles blocks until the
// display's next refresh, so it can present at most one per refresh. One update is queued per VI,
// so once the graphics thread falls behind (a frame that draws for longer than a refresh, shader
// compiles, a display a little slower than the 60 Hz VI timer) the backlog can never shrink, the
// game's next display list waits behind all of it, and the game slows down further and further
// (console video of 2026-12-18: the 3D intro at about one picture a second, flicking between an
// old and a new frame). So at most one screen update is queued; VIs that arrive while it is still
// pending only replace the register state it will present. The game still gets every VI message.
// BAR_FOLD_SCREEN_UPDATES=0 in the environment restores one update per VI (host-test comparison).
namespace {
    std::atomic<bool> switch_screen_update_pending{false};
    std::atomic<uint64_t> switch_screen_updates_folded{0};
    std::mutex switch_latest_vi_regs_mutex;
    ultramodern::renderer::ViRegs switch_latest_vi_regs{};

    bool fold_switch_screen_updates() {
        static const bool fold = [] {
            const char* value = std::getenv("BAR_FOLD_SCREEN_UPDATES");
            return value == nullptr || value[0] != '0';
        }();
        return fold;
    }

    void queue_switch_screen_update(const ultramodern::renderer::ViRegs& regs) {
        if (!fold_switch_screen_updates()) {
            events_context.action_queue.enqueue(ScreenUpdateAction{ regs });
            return;
        }
        {
            std::lock_guard lock{ switch_latest_vi_regs_mutex };
            switch_latest_vi_regs = regs;
        }
        if (switch_screen_update_pending.exchange(true)) {
            switch_screen_updates_folded.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        events_context.action_queue.enqueue(ScreenUpdateAction{ regs });
    }

    // The newest VI state, read when the graphics thread gets to the queued update. Cleared first,
    // so a VI during the present queues the next update instead of being folded into this one.
    ultramodern::renderer::ViRegs take_switch_screen_update(const ultramodern::renderer::ViRegs& queued) {
        if (!fold_switch_screen_updates()) {
            return queued;
        }
        switch_screen_update_pending.store(false);
        std::lock_guard lock{ switch_latest_vi_regs_mutex };
        return switch_latest_vi_regs;
    }
}

namespace ultramodern {
    // Read by port/switch/platform/render_gliden64.cpp for its bar.log perf line.
    uint64_t folded_screen_updates() {
        return switch_screen_updates_folded.load(std::memory_order_relaxed);
    }
}

// RDP completions the game has already faked. BAR's scheduler (decomp src/sched.c, _uvScHandleRetrace)
// counts the VIs the RDP stays busy; past 50 more than the RSP (the RSP is reported done at submission
// here, so about 0.83 s) it sends the RDP-done message to itself, and _uvScDlistRecover does the same.
// The graphics thread's real completion then arrived as a second one, _uvScHandleRDP ran twice and the
// game ended with every thread waiting for a message: no graphics task ever again, while VIs went on
// (port/switch/hosttest, 2026-12-19: at 3x with fragment depth writes off, the intro hung in 1 of 3 to 3 of
// 3 runs after draws of 0.4-0.5 s queued behind others; gdb showed all game threads in osRecvMesg). A
// fake that stands in for a task still queued or drawing cancels that task's real completion.
namespace {
    std::mutex switch_dp_mutex;
    uint32_t switch_dp_outstanding = 0;  // graphics tasks submitted whose dp_complete() has not run
    uint32_t switch_dp_faked = 0;        // of those, completions the game already sent itself
    std::atomic<uint64_t> switch_dp_dropped{0};
    // VI messages the game got since the graphics thread last finished a task, while one was outstanding. The game
    // gives a frame up at 50 (above) and reuses its buffers and, at a scene change, its memory, while the renderer
    // still draws from it and fills into it: crashes in game code on words of 0x00010001, two black pixels
    // (port/switch/hosttest with the process on few cores: 2 of 4 runs of the intro). So a VI the game would
    // count past 40 is not sent, and it waits for the picture instead.
    uint32_t switch_dp_vis = 0;
    std::atomic<uint64_t> switch_vis_held{0};
    constexpr uint32_t kSwitchMaxVisPerTask = 40;

    bool hold_switch_vi() {
        std::lock_guard lock{switch_dp_mutex};
        if (switch_dp_outstanding == 0) {
            switch_dp_vis = 0;
            return false;
        }
        if (switch_dp_vis >= kSwitchMaxVisPerTask) {
            switch_vis_held.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        switch_dp_vis++;
        return false;
    }

    void note_switch_gfx_submitted() {
        std::lock_guard lock{switch_dp_mutex};
        switch_dp_outstanding++;
    }

    // True when this completion was already faked by the game and must not be sent.
    bool take_switch_dp_completion() {
        std::lock_guard lock{switch_dp_mutex};
        switch_dp_vis = 0;
        if (switch_dp_outstanding > 0) {
            switch_dp_outstanding--;
        }
        if (switch_dp_faked > 0) {
            switch_dp_faked--;
            switch_dp_dropped.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        return false;
    }
}

namespace ultramodern {
    // mesgqueue.cpp: every message a game thread sends with osSendMesg or osJamMesg.
    void note_game_message(PTR(OSMesgQueue) mq, OSMesg msg) {
        if (mq == NULLPTR || mq != events_context.dp.mq || msg != events_context.dp.msg) {
            return;
        }
        std::lock_guard lock{switch_dp_mutex};
        if (switch_dp_faked < switch_dp_outstanding) {
            switch_dp_faked++;
        }
    }

    bool picture_pending() {
        std::lock_guard lock{switch_dp_mutex};
        return switch_dp_outstanding != 0;
    }

    // Read by port/switch/platform/render_gliden64.cpp for its bar.log perf line.
    uint64_t dropped_dp_completions() {
        return switch_dp_dropped.load(std::memory_order_relaxed);
    }
    uint64_t held_vis() {
        return switch_vis_held.load(std::memory_order_relaxed);
    }
}
#else
bool ultramodern::picture_pending() { return false; }
#endif

void vi_thread_func() {
    ultramodern::set_native_thread_name("VI Thread");
    // This thread should be prioritized over every other thread in the application, as it's what allows
    // the game to generate new audio and gfx lists.
    ultramodern::set_native_thread_priority(ultramodern::ThreadPriority::Critical);
    using namespace std::chrono_literals;

    int remaining_retraces = 1;

    while (!exited) {
        // Determine the next VI time (more accurate than adding 16ms each VI interrupt)
        auto next = ultramodern::get_start() + (total_vis * 1000000us) / (60 * ultramodern::get_speed_multiplier());
        //if (next > std::chrono::high_resolution_clock::now()) {
        //    printf("Sleeping for %" PRIu64 " us to get from %" PRIu64 " us to %" PRIu64 " us \n",
        //        (next - std::chrono::high_resolution_clock::now()) / 1us,
        //        (std::chrono::high_resolution_clock::now() - events_context.start) / 1us,
        //        (next - events_context.start) / 1us);
        //} else {
        //    printf("No need to sleep\n");
        //}
        // Detect if there's more than a second to wait and wait a fixed amount instead for the next VI if so, as that usually means the system clock went back in time.
        if (std::chrono::floor<std::chrono::seconds>(next - std::chrono::high_resolution_clock::now()) > 1s) {
            // printf("Skipping the next VI wait\n");
            next = std::chrono::high_resolution_clock::now();
        }
        ultramodern::sleep_until(next);
        auto time_now = ultramodern::time_since_start();
        // Calculate how many VIs have passed
        uint64_t new_total_vis = (time_now * (60 * ultramodern::get_speed_multiplier()) / 1000ms) + 1;
        if (new_total_vis > total_vis + 1) {
            //printf("Skipped % " PRId64 " frames in VI interupt thread!\n", new_total_vis - total_vis - 1);
        }
        total_vis = new_total_vis;

        // If the game hasn't started yet, set a dummy VI mode and origin.
        if (!ultramodern::is_game_started()) {
            static bool odd = false;
            set_dummy_vi(odd);
            odd = !odd;

            events_context.action_queue.enqueue(DummyWorkloadAction{events_context.vi.get_next_state()->framebuffer});
        }

        // Queue a screen update for the graphics thread with the current VI register state.
        // Doing this before the VI update is equivalent to updating the screen after the previous frame's scanout finished.
#if defined(__SWITCH__)
        queue_switch_screen_update(events_context.vi.regs);
#else
        events_context.action_queue.enqueue(ScreenUpdateAction{ events_context.vi.regs });
#endif

        // Update VI registers and swap VI modes.
        events_context.vi.update_vi();

        // If the game has started, handle sending VI and AI events. Skipped while paused so the game
        // blocks waiting for the next VI message (frozen sim); ScreenUpdateAction above still fires.
        if (ultramodern::is_game_started() && !g_sim_paused.load(std::memory_order_relaxed)
#if defined(__SWITCH__)
            && !hold_switch_vi()
#endif
        ) {
            remaining_retraces--;
            
            std::lock_guard lock{ events_context.message_mutex };
            ViState* cur_state = events_context.vi.get_cur_state();
            if (remaining_retraces == 0) {
                if (cur_state->mq != NULLPTR) {
                    // Send a message to the VI queue, and do not set it to be requeued if the queue was full.
                    // The worst case scenario is that the game misses a VI message and has to wait a little longer for the next. 
                    ultramodern::enqueue_external_message_src(cur_state->mq, cur_state->msg, false, ultramodern::EventMessageSource::Vi);
                }
                remaining_retraces = cur_state->retrace_count;
            }
            if (events_context.ai.mq != NULLPTR) {
                // Send a message to the VI queue, and do not set it to be requeued if the queue was full for the same reason as the VI message above.
                ultramodern::enqueue_external_message_src(events_context.ai.mq, events_context.ai.msg, false, ultramodern::EventMessageSource::Ai);
            }
        }

        if (events_callbacks.vi_callback != nullptr) {
            events_callbacks.vi_callback();
        }
    }
}

void sp_complete() {
    uint8_t* rdram = events_context.rdram;
    std::lock_guard lock{ events_context.message_mutex };
    ultramodern::enqueue_external_message_src(events_context.sp.mq, events_context.sp.msg, false, ultramodern::EventMessageSource::Sp);
}

void dp_complete() {
#if defined(__SWITCH__)
    if (take_switch_dp_completion()) {
        return;
    }
#endif
    uint8_t* rdram = events_context.rdram;
    std::lock_guard lock{ events_context.message_mutex };
    ultramodern::enqueue_external_message_src(events_context.dp.mq, events_context.dp.msg, false, ultramodern::EventMessageSource::Dp);
}

void task_thread_func(uint8_t* rdram, moodycamel::LightweightSemaphore* thread_ready) {
    ultramodern::set_native_thread_name("SP Task Thread");
    ultramodern::set_native_thread_priority(ultramodern::ThreadPriority::Normal);

    // Notify the caller thread that this thread is ready.
    thread_ready->signal();

    while (true) {
        // Wait until an RSP task has been sent
        SpThreadTask action;
        events_context.sp_task_queue.wait_dequeue(action);

        if (action.quit) {
            return;
        }

        if (!ultramodern::rsp::run_task(PASS_RDRAM &action.task)) {
            fprintf(stderr, "Failed to execute task type: %" PRIu32 "\n", action.task.t.type);
            ULTRAMODERN_QUICK_EXIT();
        }

        // Tell the game that the RSP has completed
        sp_complete();
    }
}

std::atomic_uint32_t display_refresh_rate = 60;
std::atomic<float> resolution_scale = 1.0f;

uint32_t ultramodern::get_target_framerate(uint32_t original) {
    auto& config = ultramodern::renderer::get_graphics_config();

    switch (config.rr_option) {
        case ultramodern::renderer::RefreshRate::Original:
        default:
            return original;
        case ultramodern::renderer::RefreshRate::Manual:
            return config.rr_manual_value;
        case ultramodern::renderer::RefreshRate::Display:
            return display_refresh_rate.load();
    }
}

uint32_t ultramodern::get_display_refresh_rate() {
    return display_refresh_rate.load();
}

float ultramodern::get_resolution_scale() {
    return resolution_scale.load();
}

void ultramodern::trigger_config_action() {
    events_context.action_queue.enqueue(UpdateConfigAction{});
}

std::atomic<ultramodern::renderer::SetupResult> renderer_setup_result = ultramodern::renderer::SetupResult::Success;
std::atomic<ultramodern::renderer::GraphicsApi> renderer_chosen_api = ultramodern::renderer::GraphicsApi::Auto;

void gfx_thread_func(uint8_t* rdram, moodycamel::LightweightSemaphore* thread_ready, ultramodern::renderer::WindowHandle window_handle) {
    bool enabled_instant_present = false;
    using namespace std::chrono_literals;

    ultramodern::set_native_thread_name("Gfx Thread");
    ultramodern::set_native_thread_priority(ultramodern::ThreadPriority::Normal);

    auto old_config = ultramodern::renderer::get_graphics_config();

    auto renderer_context = ultramodern::renderer::create_render_context(rdram, window_handle, ultramodern::renderer::get_graphics_config().developer_mode);

    renderer_chosen_api.store(renderer_context->get_chosen_api());
    if (!renderer_context->valid()) {
        renderer_setup_result.store(renderer_context->get_setup_result());
        // Notify the caller thread that this thread is ready.
        thread_ready->signal();
        return;
    }

    if (events_callbacks.gfx_init_callback != nullptr) {
        events_callbacks.gfx_init_callback();
    }

    ultramodern::rsp::init();

    // Notify the caller thread that this thread is ready.
    thread_ready->signal();

    while (!exited) {
        // Try to pull an action from the queue
        Action action;
        if (events_context.action_queue.wait_dequeue_timed(action, 1ms)) {
            // Determine the action type and act on it
            if (const auto* task_action = std::get_if<SpTaskAction>(&action)) {
                // Tell the game that the RSP completed instantly. This will allow it to queue other task types, but it won't
                // start another graphics task until the RDP is also complete. Games usually preserve the RSP inputs until the RDP
                // is finished as well, so sending this early shouldn't be an issue in most cases.
                // If this causes issues then the logic can be replaced with responding to yield requests.
#if !defined(__SWITCH__)
                // The Switch build signals this in submit_rsp_task() instead.
                sp_complete();
#endif
                ultramodern::measure_input_latency();

                PTR(u64) displaylist = task_action->task.t.data_ptr;
                ultramodern::extensions::on_displaylist_submitted(displaylist);

                [[maybe_unused]] auto renderer_start = std::chrono::high_resolution_clock::now();
                renderer_context->send_dl(&task_action->task);
                [[maybe_unused]] auto renderer_end = std::chrono::high_resolution_clock::now();

                dp_complete();
                // TODO hook the parsed event up to the actual parsing point when a callback is added to RT64.
                ultramodern::extensions::on_displaylist_parsed(displaylist);
                ultramodern::extensions::on_displaylist_completed(displaylist);
                // printf("Renderer ProcessDList time: %d us\n", static_cast<u32>(std::chrono::duration_cast<std::chrono::microseconds>(renderer_end - renderer_start).count()));
            }
            else if (const auto* screen_update_action = std::get_if<ScreenUpdateAction>(&action)) {
#if defined(__SWITCH__)
                events_context.vi.update_screen_regs = take_switch_screen_update(screen_update_action->regs);
#else
                events_context.vi.update_screen_regs = screen_update_action->regs;
#endif
                renderer_context->update_screen();
                display_refresh_rate = renderer_context->get_display_framerate();
                resolution_scale = renderer_context->get_resolution_scale();
            }
            else if (const auto* config_action = std::get_if<UpdateConfigAction>(&action)) {
                (void)config_action;
                auto new_config = ultramodern::renderer::get_graphics_config();
                if (renderer_context->update_config(old_config, new_config)) {
                    old_config = new_config;
                }
            }
            else if (const auto* dummy_workload_action = std::get_if<DummyWorkloadAction>(&action)) {
                renderer_context->send_dummy_workload(dummy_workload_action->fb_address);
            }
        }
    }

    graphics_shutdown_ready.wait();
    renderer_context->shutdown();
}

#define VI_CTRL_TYPE_16             0x00002
#define VI_CTRL_TYPE_32             0x00003
#define VI_CTRL_GAMMA_DITHER_ON     0x00004
#define VI_CTRL_GAMMA_ON            0x00008
#define VI_CTRL_DIVOT_ON            0x00010
#define VI_CTRL_SERRATE_ON          0x00040
#define VI_CTRL_ANTIALIAS_MASK      0x00300
#define VI_CTRL_ANTIALIAS_MODE_1    0x00100
#define VI_CTRL_ANTIALIAS_MODE_2    0x00200
#define VI_CTRL_ANTIALIAS_MODE_3    0x00300
#define VI_CTRL_PIXEL_ADV_MASK      0x01000
#define VI_CTRL_PIXEL_ADV_1         0x01000
#define VI_CTRL_PIXEL_ADV_2         0x02000
#define VI_CTRL_PIXEL_ADV_3         0x03000
#define VI_CTRL_DITHER_FILTER_ON    0x10000

static const OSViMode dummy_mode = []() {
    OSViMode ret{};

    ret.type = 2;
    ret.comRegs.ctrl = VI_CTRL_TYPE_16 | VI_CTRL_GAMMA_DITHER_ON | VI_CTRL_GAMMA_ON | VI_CTRL_DIVOT_ON | VI_CTRL_ANTIALIAS_MODE_1 | VI_CTRL_PIXEL_ADV_3;
    ret.comRegs.width = 0x140;
    ret.comRegs.burst = 0x03E52239;
    ret.comRegs.vSync = 0x20D;
    ret.comRegs.hSync = 0xC15;
    ret.comRegs.leap = 0x0C150C15;
    ret.comRegs.hStart = 0x006C02EC;
    ret.comRegs.xScale = 0x200;
    ret.comRegs.vCurrent = 0x0;

    for (int field = 0; field < 2; field++) {
        ret.fldRegs[field].origin = 0x280;
        ret.fldRegs[field].yScale = 0x400;
        ret.fldRegs[field].vStart = 0x2501FF;
        ret.fldRegs[field].vBurst = 0xE0204;
        ret.fldRegs[field].vIntr = 0x2;
    }

    return ret;
}();

// Same dummy mode, but scanning out from a different line offset. See set_dummy_vi below: this is how
// the pre-game VI origin is made to change without changing the framebuffer address the game reads
// back through osViGetCurrentFramebuffer().
static const OSViMode dummy_mode_alt = []() {
    OSViMode ret = dummy_mode;
    for (int field = 0; field < 2; field++) {
        ret.fldRegs[field].origin = dummy_mode.fldRegs[field].origin + 0x25800;
    }
    return ret;
}();

void set_dummy_vi(bool odd) {
    ViState* next_state = events_context.vi.get_next_state();
    // Two constraints meet here, and they pull in opposite directions.
    //
    // (1) BAR boots with osViBlack(TRUE)+osViSwapBuffer(0x100000) and un-blacks ONLY once its gfx
    //     manager sees osViGetCurrentFramebuffer()==0x100000 (uvgfxmgr_rom.c). That getter returns
    //     this ViState's framebuffer verbatim, and the check runs while the last dummy state is still
    //     current -- so if this field is ever anything else when the game starts, BAR never un-blacks
    //     and the screen stays black forever (RT64 refuses to present a VI whose hStart==0, which is
    //     what VI_STATE_BLACK forces). Upstream's 0x80700000 is wrong for BAR; do not "restore" it on
    //     a future merge without re-testing the boot.
    //
    // (2) Presentation before a game starts is driven by the VI *origin* changing -- emphatically so
    //     in Console presentation mode, which presents strictly from that origin. Pinned to one
    //     address, RT64 sees the same frame forever and stops presenting: recompui's draw_hook never
    //     runs, and the launcher paints once and then ignores every click and keypress.
    //
    // Alternating next_state->framebuffer satisfies (2) but breaks (1) HALF THE TIME -- whether BAR
    // un-blacks then depends on the parity of the last dummy frame before is_game_started() flips,
    // which is a coin toss that presents as an intermittent permanent black screen. So instead the
    // framebuffer stays pinned at 0x100000 for (1), and the alternation moves into the mode's field
    // origin, which update_vi() adds to the framebuffer when it computes VI_ORIGIN_REG. The scanout
    // address changes every frame for (2); the address the game reads back never does.
    next_state->mode = odd ? &dummy_mode_alt : &dummy_mode;
    next_state->control = next_state->mode->comRegs.ctrl;
    next_state->framebuffer = 0x100000;
}

extern "C" void osViSwapBuffer(RDRAM_ARG PTR(void) frameBufPtr) {
    // BAR perf probe: count game-frame swaps and report FPS once per second when BAR_FPS is set.
    // Negligible cost (off entirely unless the env var is present), useful for before/after measuring.
    {
        static const bool fps_enabled = std::getenv("BAR_FPS") != nullptr;
        if (fps_enabled) {
            static int frames = 0;
            static auto last = std::chrono::steady_clock::now();
            ++frames;
            auto now = std::chrono::steady_clock::now();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();
            if (ms >= 1000) {
                std::fprintf(stderr, "[BeetleRecomp] FPS %.1f\n", frames * 1000.0 / (double)ms);
                std::fflush(stderr);
                frames = 0;
                last = now;
            }
        }
    }
    std::lock_guard lock{ events_context.message_mutex };
    events_context.vi.get_next_state()->framebuffer = frameBufPtr;
}

extern "C" void osViSetMode(RDRAM_ARG PTR(OSViMode) mode_) {
    std::lock_guard lock{ events_context.message_mutex };
    OSViMode* mode = TO_PTR(OSViMode, mode_);
    ViState* next_state = events_context.vi.get_next_state();
    next_state->mode = mode;
    next_state->control = next_state->mode->comRegs.ctrl;
}

#define OS_VI_GAMMA_ON          0x0001
#define OS_VI_GAMMA_OFF         0x0002
#define OS_VI_GAMMA_DITHER_ON   0x0004
#define OS_VI_GAMMA_DITHER_OFF  0x0008
#define OS_VI_DIVOT_ON          0x0010
#define OS_VI_DIVOT_OFF         0x0020
#define OS_VI_DITHER_FILTER_ON  0x0040
#define OS_VI_DITHER_FILTER_OFF 0x0080

extern "C" void osViSetSpecialFeatures(uint32_t func) {
    std::lock_guard lock{ events_context.message_mutex };
    ViState* next_state = events_context.vi.get_next_state();
    uint32_t* control_out = &next_state->control;
    if ((func & OS_VI_GAMMA_ON) != 0) {
        *control_out |= VI_CTRL_GAMMA_ON;
    }

    if ((func & OS_VI_GAMMA_OFF) != 0) {
        *control_out &= ~VI_CTRL_GAMMA_ON;
    }

    if ((func & OS_VI_GAMMA_DITHER_ON) != 0) {
        *control_out |= VI_CTRL_GAMMA_DITHER_ON;
    }

    if ((func & OS_VI_GAMMA_DITHER_OFF) != 0) {
        *control_out &= ~VI_CTRL_GAMMA_DITHER_ON;
    }

    if ((func & OS_VI_DIVOT_ON) != 0) {
        *control_out |= VI_CTRL_DIVOT_ON;
    }

    if ((func & OS_VI_DIVOT_OFF) != 0) {
        *control_out &= ~VI_CTRL_DIVOT_ON;
    }

    if ((func & OS_VI_DITHER_FILTER_ON) != 0) {
        *control_out |= VI_CTRL_DITHER_FILTER_ON;
        *control_out &= ~VI_CTRL_ANTIALIAS_MASK;
    }

    if ((func & OS_VI_DITHER_FILTER_OFF) != 0) {
        *control_out &= ~VI_CTRL_DITHER_FILTER_ON;
        *control_out |= next_state->mode->comRegs.ctrl & VI_CTRL_ANTIALIAS_MASK;
    }
}

extern "C" void osViBlack(uint8_t active) {
    std::lock_guard lock{ events_context.message_mutex };
    ViState* next_state = events_context.vi.get_next_state();
    uint32_t* state_out = &next_state->state;
    if (active) {
        *state_out |= VI_STATE_BLACK;
    } else {
        *state_out &= ~VI_STATE_BLACK;
    }
}

extern "C" void osViRepeatLine(uint8_t active) {
    std::lock_guard lock{ events_context.message_mutex };
    ViState* next_state = events_context.vi.get_next_state();
    uint32_t* state_out = &next_state->state;
    if (active) {
        *state_out |= VI_STATE_REPEATLINE;
    } else {
        *state_out &= ~VI_STATE_REPEATLINE;
    }
}

extern "C" void osViSetXScale(float scale) {
    if (scale != 1.0f) {
        assert(false);
    }
}

extern "C" void osViSetYScale(float scale) {
    if (scale != 1.0f) {
        assert(false);
    }
}

extern "C" PTR(void) osViGetNextFramebuffer() {
    return events_context.vi.get_next_state()->framebuffer;
}

extern "C" PTR(void) osViGetCurrentFramebuffer() {
    return events_context.vi.get_cur_state()->framebuffer;
}

void ultramodern::submit_rsp_task(RDRAM_ARG PTR(OSTask) task_) {
    OSTask* task = TO_PTR(OSTask, task_);

    // Send gfx tasks to the graphics action queue
    if (task->t.type == M_GFXTASK) {
#if defined(__SWITCH__)
        note_switch_gfx_submitted();
#endif
        events_context.action_queue.enqueue(SpTaskAction{ *task });
#if defined(__SWITCH__)
        // The Switch build reports the RSP done here, at submission, rather than when the graphics thread picks the
        // task up. BAR's scheduler (decomp src/sched.c, _uvScHandleRetrace) treats an RSP still busy one VI after
        // it asked for a yield as a crashed display list: it fakes RSP and RDP completion (_uvScDlistRecover) and the
        // game reuses the list's buffer. GLideN64 renders inside send_dl() and falls a VI or more behind on shader
        // compiles and scene loads, so completion at pick-up tripped that recovery: lists were overwritten while
        // GLideN64 drew them (port/switch/hosttest: 736 and 4156 unknown GBI commands in two runs, one jump to
        // 0x00010001). Completion after send_dl() kept the RSP busy for the whole render and was worse: in 4 of 6
        // runs every game thread ended up waiting for a message at the first scene change (inference: on the
        // duplicate completions the recovery adds). The real RSP finishes a list within milliseconds, and the game
        // waits for the RDP, signalled after send_dl(), before it reuses the buffer.
        sp_complete();
#endif
    }
    // Set all other tasks as the RSP task
    else {
        events_context.sp_task_queue.enqueue(SpThreadTask{ *task, false });
    }
}

void ultramodern::send_si_message() {
    ultramodern::enqueue_external_message_src(events_context.si.mq, events_context.si.msg, false, ultramodern::EventMessageSource::Si);
}

void ultramodern::init_events(RDRAM_ARG ultramodern::renderer::WindowHandle window_handle) {
    moodycamel::LightweightSemaphore gfx_thread_ready;
    moodycamel::LightweightSemaphore task_thread_ready;
    events_context.rdram = rdram;
    events_context.sp.gfx_thread = std::thread{ gfx_thread_func, rdram, &gfx_thread_ready, window_handle };
    events_context.sp.task_thread = std::thread{ task_thread_func, rdram, &task_thread_ready };

    // Wait for the two sp threads to be ready before continuing to prevent the game from
    // running before we're able to handle RSP tasks.
    gfx_thread_ready.wait();
    task_thread_ready.wait();

    ultramodern::renderer::SetupResult setup_result = renderer_setup_result.load();
    if (setup_result != ultramodern::renderer::SetupResult::Success) {
        auto show_renderer_error = [](const std::string& msg) {
            std::string error_msg = "An error has been encountered on startup: " + msg;

            ultramodern::error_handling::message_box(error_msg.c_str());
        };

        const std::string driver_os_suffix = "\nPlease make sure your GPU drivers and your OS are up to date.";
        switch (setup_result) {
            case ultramodern::renderer::SetupResult::Success:
                break;
            case ultramodern::renderer::SetupResult::DynamicLibrariesNotFound:
                show_renderer_error("Failed to load dynamic libraries. Make sure the DLLs are next to the recomp executable.");
                break;
            case ultramodern::renderer::SetupResult::InvalidGraphicsAPI:
                show_renderer_error(ultramodern::renderer::get_graphics_api_name(renderer_chosen_api.load()) + " is not supported on this platform. Please select a different graphics API.");
                break;
            case ultramodern::renderer::SetupResult::GraphicsAPINotFound:
                show_renderer_error("Unable to initialize " + ultramodern::renderer::get_graphics_api_name(renderer_chosen_api.load()) + "." + driver_os_suffix);
                break;
            case ultramodern::renderer::SetupResult::GraphicsDeviceNotFound:
                show_renderer_error("Unable to find compatible graphics device." + driver_os_suffix);
                break;
        }
        throw std::runtime_error("Failed to initialize the renderer");
    }

    events_context.vi.thread = std::thread{ vi_thread_func };
}

void ultramodern::join_event_threads() {
    events_context.sp.gfx_thread.join();
    events_context.vi.thread.join();

    // Tell the RSP task thread to exit.
    events_context.sp_task_queue.enqueue(SpThreadTask{ {}, true });
    events_context.sp.task_thread.join();
}
