// bar_savestate.h - the whole game as a block of bytes, taken and put back while it runs (bar_savestate.cpp).
#pragma once
#include <cstdint>
#include <vector>

namespace bar::state {

struct Info {
    int32_t game_state = 0, track = 0, players = 0;
};

enum class Progress { None, Waiting, Taken, Loaded, Failed };

// Any thread. The game must be running (not ultramodern::set_paused) until progress() is no longer Waiting. With `pause` it is
// then paused again, so what was saved is what goes on; a race that was loaded running is always paused. Loading shows
// some frames of the new scene first.
void request_save(bool pause);
void request_load(std::vector<uint8_t> state, bool pause);
Progress progress();
// Gives up a request that the game has not answered; false when it was answered after all.
bool cancel();
// After Taken. Back to None.
std::vector<uint8_t> take_saved(Info& info);
void finish();

}
