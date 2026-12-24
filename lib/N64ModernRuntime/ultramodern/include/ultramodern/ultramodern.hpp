#ifndef __ultramodern_HPP__
#define __ultramodern_HPP__

#include <thread>
#include <cassert>
#include <stdexcept>
#include <span>
#include <chrono>
#include <filesystem>

#undef MOODYCAMEL_DELETE_FUNCTION
#define MOODYCAMEL_DELETE_FUNCTION = delete
#include "lightweightsemaphore.h"

#include "ultra64.h"

#include "ultramodern/error_handling.hpp"
#include "ultramodern/events.hpp"
#include "ultramodern/input.hpp"
#include "ultramodern/renderer_context.hpp"
#include <vector>
#include "ultramodern/rsp.hpp"
#include "ultramodern/threads.hpp"

struct UltraThreadContext {
    std::thread host_thread;
    moodycamel::LightweightSemaphore running;
    moodycamel::LightweightSemaphore initialized;
    // For save states (savestate.cpp): the N64 thread this is, the registers its recompiled code runs on, and
    // after a load the receive it is waiting in, which may be at another address now.
    PTR(OSThread) self = NULLPTR;
    void* registers = nullptr;
    bool moved = false;
    PTR(OSMesgQueue) moved_queue = NULLPTR;
    PTR(OSMesg) moved_message = NULLPTR;
};

namespace ultramodern {

constexpr uint32_t save_size = 1024 * 1024 / 8; // Maximum save size, 1Mbit for flash

// Initialization.
void preinit(RDRAM_ARG renderer::WindowHandle window_handle);
void init_saving(RDRAM_ARG1);
void init_events(RDRAM_ARG renderer::WindowHandle window_handle);
void init_timers(RDRAM_ARG1);
#ifdef __SWITCH__
void join_timers();
#if defined(__SWITCH__)
void end_game_threads();    // threads.cpp
void end_if_ending();
#endif
#endif
void init_thread_cleanup();

// Saving
void change_save_file(const std::u8string& subfolder, const std::u8string& name);
std::filesystem::path get_save_file_path();

// Thread queues.
constexpr PTR(PTR(OSThread)) running_queue = (PTR(PTR(OSThread)))-1;

void thread_queue_insert(RDRAM_ARG PTR(PTR(OSThread)) queue, PTR(OSThread) toadd);
PTR(OSThread) thread_queue_pop(RDRAM_ARG PTR(PTR(OSThread)) queue);
bool thread_queue_remove(RDRAM_ARG PTR(PTR(OSThread)) queue_, PTR(OSThread) t_);
bool thread_queue_empty(RDRAM_ARG PTR(PTR(OSThread)) queue);
PTR(OSThread) thread_queue_peek(RDRAM_ARG PTR(PTR(OSThread)) queue);

// Message queues.
enum class EventMessageSource : int {
    Timer,
    Sp,
    Si,
    Ai,
    Vi,
    Pi,
    Dp,
};

struct MessageQueueControl {
    bool requeue_timer = true;
    bool requeue_sp = true;
    bool requeue_si = true;
    bool requeue_ai = false;
    bool requeue_vi = false;
    bool requeue_pi = false;
    bool requeue_dp = true;
};
void set_message_queue_control(const MessageQueueControl& mqc);
void enqueue_external_message_src(PTR(OSMesgQueue) mq, OSMesg msg, bool jam, EventMessageSource src);
void enqueue_external_message(PTR(OSMesgQueue) mq, OSMesg msg, bool jam, bool requeue_if_blocked);
void wait_for_external_message(RDRAM_ARG1);
void wait_for_external_message_timed(RDRAM_ARG1, u32 millis);

// Thread scheduling.
void check_running_queue(RDRAM_ARG1);
void run_next_thread_and_wait(RDRAM_ARG1);
void resume_thread_and_wait(RDRAM_ARG OSThread* t);
void schedule_running_thread(RDRAM_ARG PTR(OSThread) t);
void cleanup_thread(UltraThreadContext* thread_context);

// Save states (savestate.cpp). What the runtime keeps outside the N64's memory, as plain numbers.
struct SavedVi {
    uint32_t mode = 0, framebuffer = 0, mq = 0, msg = 0, state = 0, control = 0, retrace_count = 1;
};
struct SavedRuntime {
    uint64_t ticks = 0;                     // of the N64's counter
    uint32_t running_queue = 0;
    uint32_t event_queue[4] = {}, event_message[4] = {};    // SP, DP, AI, SI
    SavedVi vi[2];                          // the one shown, the next
    uint32_t vi_regs[14] = {};
};
// All of these: from the running game thread, which is the only one that runs.
std::vector<UltraThreadContext*> live_threads(RDRAM_ARG1);  // but this one
bool messages_or_tasks_pending();                           // from outside the game, or a picture being drawn
void save_runtime(RDRAM_ARG SavedRuntime& saved);
void load_runtime(RDRAM_ARG const SavedRuntime& saved);
// The pieces, each in the file that owns the state.
void save_events(RDRAM_ARG SavedRuntime& saved);
void load_events(RDRAM_ARG const SavedRuntime& saved);
bool picture_pending();
bool external_messages_pending();
void drop_external_messages();
uint64_t counter_ticks();
void set_counter_ticks(uint64_t ticks);
PTR(OSThread) running_queue_head();
void set_running_queue_head(PTR(OSThread) head);
struct thread_terminated : std::exception {};

enum class ThreadPriority {
    Low,
    Normal,
    High,
    VeryHigh,
    Critical
};

void set_native_thread_name(const std::string& name);
void set_native_thread_priority(ThreadPriority pri);
PTR(OSThread) this_thread();
void set_entrypoint_thread();
bool is_entrypoint_thread();
bool is_game_thread();
int this_thread_priority(RDRAM_ARG1);   // priority of the running N64 thread, -1 off a game thread
// The interrupt mask osSetIntMask sets, kept per game thread as the N64 keeps it in each thread's status
// register. Nothing is masked on the host; it marks the sections in which the game relies on not being
// preempted, for the cooperative preemption (src/main/bar_preempt.cpp). Returns the previous mask.
uint32_t set_interrupt_mask(uint32_t mask);
bool interrupts_masked();
void submit_rsp_task(RDRAM_ARG PTR(OSTask) task);
void send_si_message();
uint32_t get_speed_multiplier();

// Time
std::chrono::high_resolution_clock::time_point get_start();
std::chrono::high_resolution_clock::duration time_since_start();
void measure_input_latency();
void sleep_milliseconds(uint32_t millis);
void sleep_until(const std::chrono::high_resolution_clock::time_point& time_point);

// Graphics
uint32_t get_target_framerate(uint32_t original);
uint32_t get_display_refresh_rate();
float get_resolution_scale();
void trigger_config_action();

// Audio
void init_audio();
void set_audio_frequency(uint32_t freq);
void queue_audio_buffer(RDRAM_ARG PTR(s16) audio_data, uint32_t byte_count);
uint32_t get_remaining_audio_bytes();

struct audio_callbacks_t {
    using queue_samples_t = void(int16_t*, size_t);
    using get_samples_remaining_t = size_t();
    using set_frequency_t = void(uint32_t);
    queue_samples_t* queue_samples;
    get_samples_remaining_t* get_frames_remaining;
    set_frequency_t* set_frequency;
};

// TODO: Most of the members of this struct are not used by ultramodern. Should we move them to librecomp instead?
struct gfx_callbacks_t {
    using gfx_data_t = void*;
    using create_gfx_t = gfx_data_t();
    using create_window_t = renderer::WindowHandle(gfx_data_t);
    using update_gfx_t = void(gfx_data_t);

    create_gfx_t* create_gfx;
    create_window_t* create_window;
    update_gfx_t* update_gfx;
};

bool is_game_started();
void quit();
// Pause/resume the game simulation (in-game pause menu). While paused, the VI thread stops delivering
// VI/AI events to the game (freezing it at osRecvMesg) but keeps posting screen updates; the render
// context re-submits the last display list each frame so RT64 keeps presenting the frozen scene (so the
// menu overlay stays live). See src/main/rt64_render_context.cpp.
void set_paused(bool paused);
bool is_paused();
void join_event_threads();
void join_thread_cleaner_thread();
void join_saving_thread();

void set_audio_callbacks(const audio_callbacks_t& callbacks);

/**
 * Register all the callbacks used by `ultramodern`, most of them being optional.
 *
 * The following arguments contain mandatory callbacks that need to be registered (i.e., can't be `nullptr`):
 * - `rsp_callbacks`
 * - `renderer_callbacks`
 *
 * It must be called only once and it must be called before `ultramodern::preinit`.
 */
void set_callbacks(
    const rsp::callbacks_t& rsp_callbacks,
    const renderer::callbacks_t& renderer_callbacks,
    const audio_callbacks_t& audio_callbacks,
    const input::callbacks_t& input_callbacks,
    const gfx_callbacks_t& gfx_callbacks,
    const events::callbacks_t& events_callbacks,
    const error_handling::callbacks_t& error_handling_callbacks,
    const threads::callbacks_t& threads_callbacks
);
} // namespace ultramodern

#define MIN(a, b) ((a) < (b) ? (a) : (b))

#define debug_printf(...)
//#define debug_printf(...) printf(__VA_ARGS__);

#endif
