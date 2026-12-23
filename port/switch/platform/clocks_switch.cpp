// platform/clocks_switch.cpp - optional CPU boost while the game runs.
//
// Docked and handheld both run applications at a 1020 MHz CPU by default. The recompiled game, the
// RSP audio microcode and GLideN64's command processing are all CPU-bound, so settings.ini
// cpu_boost=1 (the default) raises the CPU to 1785 MHz - the clock the console's own boost mode
// uses - and restores the previous clock on exit. The GPU and memory clocks are left to the system.
#include <cstdio>

#include <switch.h>

#include "platform.h"

namespace {
    constexpr u32 kBoostHz = 1785000000;
    bool g_session_open = false;
    ClkrstSession g_cpu_session;
    u32 g_previous_hz = 0;
}

void bar::nx::clocks_boost() {
    if (settings().cpu_boost == 0 || g_session_open) {
        return;
    }
    Result rc = clkrstInitialize();
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[bar-nx] clkrst unavailable (0x%x): CPU stays at its default clock\n", rc);
        return;
    }
    rc = clkrstOpenSession(&g_cpu_session, PcvModuleId_CpuBus, 3);
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[bar-nx] clkrstOpenSession failed (0x%x)\n", rc);
        clkrstExit();
        return;
    }
    clkrstGetClockRate(&g_cpu_session, &g_previous_hz);
    rc = clkrstSetClockRate(&g_cpu_session, kBoostHz);
    u32 now_hz = 0;
    clkrstGetClockRate(&g_cpu_session, &now_hz);
    std::printf("[bar-nx] CPU clock %u -> %u MHz%s\n", g_previous_hz / 1000000, now_hz / 1000000,
                R_FAILED(rc) ? " (boost refused)" : "");
    g_session_open = true;
}

// The HOME menu suspends the game: it gets the previous clock back meanwhile, and the boost again
// when the game is in focus (the system may also have changed the clock while it was away).
void bar::nx::clocks_focus(bool in_focus) {
    if (!g_session_open) {
        return;
    }
    const u32 wanted = in_focus ? kBoostHz : g_previous_hz;
    if (wanted == 0) {
        return;
    }
    u32 before_hz = 0;
    clkrstGetClockRate(&g_cpu_session, &before_hz);
    const Result rc = clkrstSetClockRate(&g_cpu_session, wanted);
    std::printf("[bar-nx] CPU clock %u -> %u MHz (%s)%s\n", before_hz / 1000000, wanted / 1000000,
                in_focus ? "back in focus" : "out of focus", R_FAILED(rc) ? " refused" : "");
}

void bar::nx::clocks_restore() {
    if (!g_session_open) {
        return;
    }
    if (g_previous_hz != 0) {
        clkrstSetClockRate(&g_cpu_session, g_previous_hz);
    }
    clkrstCloseSession(&g_cpu_session);
    clkrstExit();
    g_session_open = false;
}
