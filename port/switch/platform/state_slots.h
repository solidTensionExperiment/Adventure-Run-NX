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

}
