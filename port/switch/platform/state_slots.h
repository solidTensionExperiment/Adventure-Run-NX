// platform/state_slots.h - the four save states on the SD card (state_slots.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "main/bar_savestate.h"
#include "port_menu.h"

namespace bar::nx {

constexpr int kStateSlots = 4;

struct StateSlot {
    bool used = false;
    std::string title;              // "Inferno Isle", "Beetle Battle"
    std::string when;               // "23 Dec 2026  14:05"
    std::vector<uint32_t> picture;  // kThumbWidth x kThumbHeight, RGBA, top row first
};

StateSlot read_slot(int slot);
bool write_slot(int slot, const state::Info& info, const std::vector<uint32_t>& picture, const std::vector<uint8_t>& data);
// Empty when there is nothing that can be used.
std::vector<uint8_t> read_slot_data(int slot);

// ---- game_slots.cpp: a slot being saved or loaded. Main thread, one at a time. ----
enum class SlotResult { Working, Saved, NotWritten, NotNow, Unreadable, CannotLoad, Loaded };
// pause: the game is paused now, runs for the moment that it takes, and is paused again.
void slot_job_start(bool save, int slot, bool pause);
SlotResult slot_job_tick();
bool slot_job_busy();       // any thread
// All the time while the port's menu is closed: what the pages in the game's menus asked for.
void game_slots_tick();

}
