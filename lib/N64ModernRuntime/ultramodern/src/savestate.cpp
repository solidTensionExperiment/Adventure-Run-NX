#include "ultramodern/ultra64.h"
#include "ultramodern/ultramodern.hpp"

// The runtime's part of a save state (the game's: src/main/bar_savestate.cpp). A state is taken and put back by a game
// thread at one fixed place in its code while every other one waits in a receive, so their native stacks need no saving:
// after a load each goes on from the same place of the same code, with the saved registers (UltraThreadContext).

bool ultramodern::messages_or_tasks_pending() {
    return external_messages_pending() || picture_pending();
}

void ultramodern::save_runtime(RDRAM_ARG SavedRuntime& saved) {
    saved = {};
    saved.ticks = counter_ticks();
    saved.running_queue = (uint32_t)running_queue_head();
    save_events(PASS_RDRAM saved);
}

void ultramodern::load_runtime(RDRAM_ARG const SavedRuntime& saved) {
    drop_external_messages();
    set_counter_ticks(saved.ticks);
    set_running_queue_head((PTR(OSThread))(int32_t)saved.running_queue);
    load_events(PASS_RDRAM saved);
}
