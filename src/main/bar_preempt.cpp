// bar_preempt.cpp — cooperative preemption for the audio producer thread.
//
// THE PROBLEM: ultramodern runs N64 threads cooperatively with NO preemption — a thread holds the run
// token until it does an os message op (osRecvMesg/osSendMesg) or blocks. So a long stretch of straight-line
// game-thread compute (a heavy physics/AI/collision/gfx-list frame) never yields, and the higher-priority
// audio-manager thread (which only runs when the game thread yields) is starved: no new PCM is produced and
// the host SDL audio queue drains to empty -> underrun crackle. On real N64 the audio thread is preemptive
// (priority + timer interrupts) so this never happens.
//
// THE FIX (cooperative preemption, NOT forcible OS preemption — see docs): a host timer raises a global
// "should-yield" flag every few ms; a one-line poll injected at every recompiled-function prologue (by
// scripts/fix-recompiled.sh rule F) consumes the flag and calls ultramodern's yield_self_1ms(), letting the
// audio manager run. Because the yield only ever fires at a point the game thread *chose* (a function entry),
// exactly one N64 thread is ever on the token — the single-writer-to-RDRAM determinism is preserved by
// construction. This is the general form of the targeted MIDI-spin yield (fix-recompiled.sh rule E).
//
// The port's own code has no such polls. In Portuguese every page of the menus had its title drawn anew on the App thread,
// 17 to 37 ms on a PC and many times that on the Switch, and the music broke off whenever a page changed.
// bar_portuguese.cpp now has them drawn by another thread, and other long work of the port's calls bar_breathe() as it goes.
//
// We deliberately do NOT use SuspendThread-style forcible preemption: it would resume the scheduler while the
// game thread is mid-mutation of the (lockless) running_queue, can deadlock on the CRT/heap lock, and can tear
// RDRAM message-queue writes — all of which corrupt game state.
#include <atomic>
#include <thread>
#include <chrono>
#include <cstdlib>   // R6 bisect: std::getenv(BAR_NO_PREEMPT)

#include <ultramodern/ultramodern.hpp>   // is_game_thread, is_game_started, set_native_thread_name

static std::atomic<bool> g_should_yield{false};
static std::thread       g_preempt_thread;
static std::atomic<bool> g_preempt_run{true};
static uint8_t*          g_yield_rdram = nullptr;     // the same all the time; for bar_breathe

#if defined(BAR_HOSTTEST)
#include <cstdio>
#include <cstring>
#include <ctime>
#include <execinfo.h>
// BAR_DBG_HOLD=<us>: a stretch of the App thread's own CPU time without a poll, or with every poll refused inside a masked
// section, that is at least this long, with the functions the poll that ended it came from (addr2line -f -e bar_hosttest).
extern "C" const char __executable_start;
static void bar_dbg_hold(uint8_t* rdram, const void* from) {
    static const long least = [] { const char* v = std::getenv("BAR_DBG_HOLD"); return v != nullptr ? std::atol(v) : 0L; }();
    if (least <= 0 || !ultramodern::is_game_thread() || !ultramodern::is_game_started() ||
        ultramodern::this_thread_priority(rdram) >= 100) return;
    static thread_local long last = 0;
    static thread_local const void* before = nullptr;
    timespec t{}, real{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    const long now = t.tv_sec * 1000000L + t.tv_nsec / 1000;
    const bool masked = ultramodern::interrupts_masked();
    if (last != 0 && now - last >= least) {
        clock_gettime(CLOCK_MONOTONIC, &real);
        std::fprintf(stderr, "[hold] %ld.%03ld %ld us, from %lx to %lx%s\n", real.tv_sec, real.tv_nsec / 1000000, now - last,
                     (unsigned long)((const char*)before - &__executable_start), (unsigned long)((const char*)from - &__executable_start),
                     masked ? " (masked)" : "");
        void* frames[12];
        const int n = backtrace(frames, 12);
        std::fprintf(stderr, "[held]");
        for (int i = 1; i < n; i++) std::fprintf(stderr, " %lx", (unsigned long)((const char*)frames[i] - &__executable_start));
        std::fprintf(stderr, "\n");
    }
    if (!masked) { last = now; before = from; }
}

// BAR_HOSTTEST_SLOW=<n>[@<s>]: from s seconds on, the App thread as slow as on a console n times slower than this PC. At each poll that finds the
// flag up, the time it worked since the last one is slept n - 1 times more, with the token held: nothing else of the game
// runs, as when the console's core is still busy.
static double bar_slow() {
    static const char* const v = std::getenv("BAR_HOSTTEST_SLOW");
    if (v == nullptr) return 1.0;
    static const char* const at = std::strchr(v, '@');
    static const double n = std::atof(v), from = at != nullptr ? std::atof(at + 1) : 0.0;
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::steady_clock::now() - start >= std::chrono::duration<double>(from) ? n : 1.0;
}
static thread_local long g_slow_from = 0;
static long bar_thread_ns() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1000000000L + t.tv_nsec;
}
static void bar_be_slow() {
    if (bar_slow() <= 1.0) { g_slow_from = 0; return; }
    const long now = bar_thread_ns();
    if (g_slow_from != 0) std::this_thread::sleep_for(std::chrono::nanoseconds((long)((now - g_slow_from) * (bar_slow() - 1.0))));
    g_slow_from = bar_thread_ns();
    g_should_yield.store(false, std::memory_order_relaxed);     // what the timer raised meanwhile: it runs n times faster too
}
#endif

// Called from every recompiled-function prologue (rule F). Returns 1 at most once per timer tick, and only on
// a game thread once the game is running, so the injected caller then does yield_self_1ms(rdram). The hot path
// is a single relaxed load + predicted-not-taken branch (the flag is clear ~99.99% of calls); the thread-id
// gate and the consuming exchange run only on the ~500 Hz set-path.
// Audio manager / scheduler N64 thread priorities to never yield ON (yielding on them would stall their
// own work — e.g. the audio manager could never finish a sequencing pass, which silences audio). Only the
// low-priority App thread (pri ~10), the one running the heavy straight-line compute, should yield.
static constexpr int kBarMaxPreemptPriority = 100;   // audio mgr ~110, scheduler 127 are above this

//
// Never inside a section the game protects with osSetIntMask(OS_IM_NONE). libultra's audio event queue
// (alEvtqPostEvent, alEvtqFlush...) is a linked list that the App thread and the audio manager share, and
// it is relinked with interrupts masked, which on the N64 rules out a thread switch. The functions doing
// the relinking (alUnlink, alCopy, alLink) have polls too: a yield there ran the audio manager on a
// half-linked list, and it then looped forever in alEvtqNextEvent (docs/KNOWN_ISSUES.md, "Freezes and
// crashes when a race is left or started"). The flag stays raised, so the yield comes at the first poll after
// the section. BAR_PREEMPT_IN_MASKED=1 restores the old behaviour, for comparison; a larger value N also
// takes every poll inside a masked section from N seconds after the game's first poll, which turns the
// rare freeze into a quick one (from the start it crashes in alAudioFrame, on a half-linked player list).
extern "C" int bar_consume_yield(uint8_t* rdram) {
#if defined(BAR_HOSTTEST)
    bar_dbg_hold(rdram, __builtin_return_address(0));
#endif
    static const bool bar_no_preempt = std::getenv("BAR_NO_PREEMPT") != nullptr;  // R6 bisect: BAR_NO_PREEMPT=1 disables cooperative-preempt
    static const int in_masked = [] {
        const char* value = std::getenv("BAR_PREEMPT_IN_MASKED");
        return value != nullptr ? std::atoi(value) : 0;
    }();
    if (bar_no_preempt) return 0;
    if (in_masked >= 2 && ultramodern::interrupts_masked() && ultramodern::is_game_thread() &&
        ultramodern::is_game_started() && ultramodern::this_thread_priority(rdram) < kBarMaxPreemptPriority) {
        static const auto first = std::chrono::steady_clock::now();
        if (std::chrono::steady_clock::now() - first >= std::chrono::seconds(in_masked)) {
            return 1;
        }
    }
    if (!g_should_yield.load(std::memory_order_relaxed)) return 0;   // hot path: one relaxed load
    if (!ultramodern::is_game_thread())  return 0;                   // never yield off game threads (RSP task / gfx)
    if (!ultramodern::is_game_started()) return 0;
    if (ultramodern::this_thread_priority(rdram) >= kBarMaxPreemptPriority) return 0;  // only the App thread, never audio/sched
    if (in_masked == 0 && ultramodern::interrupts_masked()) return 0;  // a critical section of the game's
    if (!g_should_yield.exchange(false, std::memory_order_relaxed)) return 0;          // one yield per tick
    g_yield_rdram = rdram;
#if defined(BAR_HOSTTEST)
    bar_be_slow();
#endif
    return 1;
}

// For the port's own code, inside work that may take more than a millisecond: every few hundred microseconds. It does nothing
// on a thread that is not the game's.
extern "C" void yield_self_1ms(uint8_t* rdram);
extern "C" void bar_breathe() {
    if (g_yield_rdram != nullptr && ultramodern::is_game_thread() && bar_consume_yield(g_yield_rdram)) yield_self_1ms(g_yield_rdram);
}

// Raise the yield flag at ~500 Hz. 2 ms is the single tuning knob: raise toward 4 ms if a frame regresses,
// lower toward 1 ms if audio stays tight at a low buffer. A dedicated thread (not the 60 Hz VI thread) is
// required — 60 Hz is too coarse to keep a ~1 VI audio buffer fed across a multi-VI compute frame.
void bar_start_preempt_timer() {
    g_preempt_run.store(true, std::memory_order_relaxed);
    g_preempt_thread = std::thread([] {
        ultramodern::set_native_thread_name("BAR Preempt");
        while (g_preempt_run.load(std::memory_order_relaxed)) {
#if defined(BAR_HOSTTEST)
            std::this_thread::sleep_for(std::chrono::microseconds((long)(2000.0 / (bar_slow() > 1.0 ? bar_slow() : 1.0))));
#else
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
#endif
            g_should_yield.store(true, std::memory_order_relaxed);
        }
    });
}

void bar_stop_preempt_timer() {
    g_preempt_run.store(false, std::memory_order_relaxed);
    if (g_preempt_thread.joinable()) g_preempt_thread.join();
}
