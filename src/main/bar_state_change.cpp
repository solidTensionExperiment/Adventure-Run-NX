// bar_state_change.cpp - let the audio task in flight finish before a change of game state reuses its memory.
//
// uvSetGameState (decomp src/game_init.c) runs on every change of screen: into a race, out of it, New
// Track. It unloads the MIDI, EMIT and AMGR modules - AMGR's unload destroys the audio thread and frees
// its buffers - and then means to wait 0.2 s for whatever the scheduler still has in hand:
//
//     sec = uvClkGetSec(0x6A);
//     while (sec + 0.2f < uvClkGetSec(0x6A)) {   // the comparison is the wrong way round
//     }
//
// so it never waits. The audio thread's last OSScTask (inside the freed memory) may still be queued,
// running, or finished but not yet reported. On the console loading the next modules from the cartridge
// takes long enough to hide that. Here a load is a memcpy: the new AMGR clears the same memory within a
// few milliseconds, and the scheduler then completes a zeroed task - osSendMesg(NULL) from
// _uvScDoneAud. On the Linux host test that crashed; a send to a garbage queue that reads as full
// blocks the scheduler for good instead, which is a frozen game.
//
// The fix waits for the thing the game's 0.2 s stood for: no audio task queued for, or held by, the
// scheduler. The audio thread is gone by then, so no new one can appear. Normally one or two retraces.
//
//   BAR_NO_STATE_WAIT=1   the original behaviour, for comparison.
//
// Called from uvSetGameState after _uvScInitClientList (scripts/fix-recompiled.sh, rule K).
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "recomp.h"

extern "C" void yield_self_1ms(uint8_t* rdram);

namespace {
    // decomp src/sched.c
    constexpr gpr kScheduler = (gpr)(int32_t)0x8002F4F8;       // OSSched* gScheduler
    constexpr gpr kAudioTask = (gpr)(int32_t)0x8002EDF8;       // OSScTask* D_8002EDF8, the audio task in hand
    constexpr gpr kRspStatus = (gpr)(int32_t)0x8002F251;       // gSchedRspStatus: 'a' while the RSP runs it
    constexpr int kCmdQueueCount = 0x78 + 0x8;                 // gScheduler->cmdQ.validCount
    constexpr int kLimitMs = 1000;

    bool audio_task_outstanding(uint8_t* rdram) {
        const gpr scheduler = MEM_W(0, kScheduler);
        return MEM_W(0, kAudioTask) != 0 || MEM_BU(0, kRspStatus) == 'a' ||
               (scheduler != 0 && MEM_W(kCmdQueueCount, scheduler) > 0);
    }
}

extern "C" void bar_wait_audio_task(uint8_t* rdram) {
    static const bool off = std::getenv("BAR_NO_STATE_WAIT") != nullptr;
    if (off || !audio_task_outstanding(rdram)) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto elapsed_ms = [&start] {
        return (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    };
    while (audio_task_outstanding(rdram)) {
        if (elapsed_ms() >= kLimitMs) {
            std::fprintf(stderr, "[bar] state change: an audio task is still outstanding after %d ms (task %08X, RSP status %02X)\n",
                         kLimitMs, (unsigned)MEM_W(0, kAudioTask), (unsigned)MEM_BU(0, kRspStatus));
            return;
        }
        yield_self_1ms(rdram);
    }
    std::fprintf(stderr, "[bar] state change: waited %d ms for the last audio task\n", elapsed_ms());
}

// The scheduler's state in one line, for a log when the game has stopped drawing (the Switch build's
// render_gliden64.cpp). Reads RDRAM from another thread: a snapshot, not a synchronised one.
extern "C" void bar_log_scheduler(uint8_t* rdram) {
    const auto word = [rdram](uint32_t address) { return (unsigned)MEM_W(0, (gpr)(int32_t)address); };
    const auto byte = [rdram](uint32_t address) { return (unsigned)MEM_BU(0, (gpr)(int32_t)address); };
    const uint32_t scheduler = word(0x8002F4F8);
    std::fprintf(stderr,
                 "[bar] scheduler: game state %u, audio task %08X, graphics tasks %08X %08X, RSP status %02X, RDP status %02X,"
                 " %d commands and %d interrupts queued\n",
                 word(0x80025D94), word(0x8002EDF8), word(0x8002EE00), word(0x8002EE04), byte(0x8002F251), byte(0x8002F252),
                 scheduler != 0 ? (int)word(scheduler + kCmdQueueCount) : -1,
                 scheduler != 0 ? (int)word(scheduler + 0x40 + 0x8) : -1);
}
