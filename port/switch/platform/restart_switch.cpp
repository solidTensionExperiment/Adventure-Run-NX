// platform/restart_switch.cpp - the end of the program by way of the homebrew loader, which starts it again: after an update.
//
// The loader maps the next .nro into this same process and gives it this program's heap. So before the program returns to it no thread of
// ours may be left (it would run in memory that is another program's by then), and no page of the heap may still be lent to a
// driver. The normal exit (exit_process in main_switch.cpp) avoids all that by ending the process, which leads to the HOME menu.
//
// Each step here is therefore checked. When a thread does not end, when a page is still lent, or when it all takes
// too long, the program leaves by the normal exit instead: the update is in place already, and the player starts the game again.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include <unistd.h>

#include <switch.h>

#include <SDL.h>

#include "main/bar_input.hpp"
#include "ultramodern/ultramodern.hpp"

#include "platform.h"
#include "updater.h"

void bar_stop_preempt_timer();                      // src/main/bar_preempt.cpp
extern "C" int bar_nx_join_threads(int ms);         // threads_switch.c: waits for all threads but this one; how many are left

namespace {
    constexpr int kPatience = 12000, kLastThreads = 3000;       // ms
    std::atomic<bool> g_restarting{false}, g_quiet{false};

    // The pages of the heap that something outside this program still uses, or that cannot be written.
    int lent_pages() {
#if defined(BAR_HOSTTEST)
        return 0;
#else
        if (!envHasHeapOverride()) return 0;
        const u64 from = reinterpret_cast<u64>(envGetHeapOverrideAddr()), to = from + envGetHeapOverrideSize();
        int count = 0;
        for (u64 at = from; at < to;) {
            MemoryInfo info{};
            u32 page = 0;
            if (R_FAILED(svcQueryMemory(&info, &page, at)) || info.size == 0) return -1;
            if (info.attr != 0 || info.perm != Perm_Rw) {
                if (count++ < 8) {
                    std::printf("[bar-nx] restart: %llx, %llx bytes: attributes %x, permissions %x\n", (unsigned long long)info.addr,
                                (unsigned long long)info.size, info.attr, info.perm);
                }
            }
            at = info.addr + info.size;
        }
        return count;
#endif
    }
}

bool bar::nx::restarting() { return g_restarting.load(std::memory_order_acquire); }

void bar::nx::restart_begin(void (*leave)(const char* why)) {
    if (!envHasNextLoad()) leave("updated; this loader starts nothing by itself");
    std::printf("[bar-nx] restart: stopping the game\n");
    g_restarting.store(true, std::memory_order_release);
    std::thread([leave] {
        for (int ms = 0; ms < kPatience; ms += 20) {
            if (g_quiet.load(std::memory_order_acquire)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        leave("updated; the game does not stop in time to be started again");
    }).detach();
    ultramodern::quit();
}

void bar::nx::restart_finish() {
    std::printf("[bar-nx] restart: the game has stopped\n");
    bar_stop_preempt_timer();
    bar::input::mempak_flush_all();
    settings_poll();
    clocks_restore();
    audio_shutdown();
    log_flush();
    close_window();
    SDL_Quit();
    g_quiet.store(true, std::memory_order_release);
    const int threads = bar_nx_join_threads(kLastThreads), pages = lent_pages();
    std::printf("[bar-nx] restart: %d threads left, %d parts of the heap in use elsewhere\n", threads, pages);
    if (threads != 0 || pages != 0) return;
    const std::string& program = update_program();
    if (R_FAILED(envSetNextLoad(program.c_str(), ("\"" + program + "\"").c_str()))) return;
    std::printf("[bar-nx] restart: %s\n", program.c_str());
    log_close();
    _exit(0);       // to the loader, without the destructors of what has just been closed
}
