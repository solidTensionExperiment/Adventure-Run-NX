// platform/game_slots.cpp - saving and loading one of the four slots while the game runs, for the port's menu
// (port_menu.cpp) and for the pages in the game's own menus (src/main/bar_menus.cpp).
//
// The state is taken and put back on the game's thread (src/main/bar_savestate.cpp). Packing it and the SD card are the
// main thread's: the game goes on meanwhile, with "Saving..." on its page. The picture of a slot is the last one of the
// race before it was paused (menu_overlay.cpp keeps it), never the menu.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "ultramodern/ultramodern.hpp"

#include "platform.h"
#include "port_menu.h"
#include "state_slots.h"

namespace {
    using namespace bar::nx;

    uint64_t now_ms() {
        return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // ---- The slot being saved or loaded: main thread ----------------------------------------------
    std::atomic<bool> g_busy{false};
    bool g_saving = false, g_read = false, g_pause = false;
    int g_slot = 0;
    uint64_t g_started_ms = 0;

    // ---- The picture ------------------------------------------------------------------------------
    std::atomic<bool> g_picture_wanted{false}, g_scene_stale{false};
    std::mutex g_picture_mutex;
    std::vector<uint32_t> g_picture, g_loaded_picture;

    // ---- What the game's page has asked for -------------------------------------------------------
    constexpr int kNoRequest = -1;
    std::atomic<int> g_request{kNoRequest};             // the slot, + 4 to save
    std::atomic<int> g_result{0};                       // src/main/bar_menus.cpp, update_slots
    bool g_for_game = false;
}

void bar::nx::slot_job_start(bool save, int slot, bool pause) {
    g_saving = save;
    g_slot = slot;
    g_pause = pause;
    g_read = false;
    g_started_ms = now_ms();
    g_busy.store(true);
    if (save) {
        state::request_save(pause);
        if (pause) ultramodern::set_paused(false);
    }
}

bool bar::nx::slot_job_busy() {
    return g_busy.load();
}

bar::nx::SlotResult bar::nx::slot_job_tick() {
    const auto done = [](SlotResult result) {
        g_busy.store(false);
        return result;
    };
    if (!g_saving && !g_read) {
        if (now_ms() - g_started_ms < 60) return SlotResult::Working;       // "Loading..." is on the screen first
        std::vector<uint8_t> data = read_slot_data(g_slot);
        if (data.empty()) return done(SlotResult::Unreadable);
        g_read = true;
        g_started_ms = now_ms();
        state::request_load(std::move(data), g_pause);
        if (g_pause) ultramodern::set_paused(false);
        return SlotResult::Working;
    }
    state::Progress progress = state::progress();
    if (progress == state::Progress::Waiting) {
        // A loading screen can keep the game away from its main loop for a while.
        if (now_ms() - g_started_ms < 8000 || !state::cancel()) return SlotResult::Working;
        if (g_pause) ultramodern::set_paused(true);
        progress = state::Progress::Failed;
    }
    SlotResult result = g_saving ? SlotResult::NotNow : SlotResult::CannotLoad;
    if (progress == state::Progress::Taken) {
        state::Info info;
        const std::vector<uint8_t> data = state::take_saved(info);
        std::vector<uint32_t> picture;
        {
            std::lock_guard lock{g_picture_mutex};
            picture = g_picture;
        }
        result = write_slot(g_slot, info, picture, data) ? SlotResult::Saved : SlotResult::NotWritten;
    } else if (progress == state::Progress::Loaded) {
        // Paused already, a state has no picture of its race to be saved with but the one it came with.
        StateSlot slot = read_slot(g_slot);
        {
            std::lock_guard lock{g_picture_mutex};
            g_loaded_picture = std::move(slot.picture);
        }
        g_scene_stale.store(true);
        result = SlotResult::Loaded;
    }
    state::finish();
    return done(result);
}

void bar::nx::game_slots_tick() {
    if (!g_busy.load()) {
        const int request = g_request.exchange(kNoRequest);
        if (request == kNoRequest) return;
        g_for_game = true;
        slot_job_start((request & 4) != 0, request & 3, false);
    }
    if (!g_for_game) return;
    const SlotResult result = slot_job_tick();
    if (result == SlotResult::Working) return;
    g_for_game = false;
    // A race that goes on as it is loaded waits for the player, as from the port's menu.
    if (result == SlotResult::Loaded && ultramodern::is_paused()) port_menu_ready(g_slot);
    g_result.store(result == SlotResult::Saved ? 1 : result == SlotResult::NotWritten ? 2 : result == SlotResult::NotNow ? 3
                 : result == SlotResult::Loaded ? 5 : 4);
}

void bar::nx::want_state_picture() {
    g_picture_wanted.store(true);
}

bool bar::nx::state_picture_wanted() {
    return g_picture_wanted.exchange(false);
}

void bar::nx::take_state_picture(std::vector<uint32_t> pixels) {
    std::lock_guard lock{g_picture_mutex};
    g_picture = std::move(pixels);
}

// The question about saving after a race is on the screen: the picture of the race is the one from before it.
static std::atomic<uint64_t> g_held_at{0};
extern "C" void bar_nx_hold_picture() {
    g_held_at.store(now_ms());
}
bool bar::nx::state_picture_held() {
    return now_ms() - g_held_at.load() < 400;
}

bool bar::nx::scene_was_replaced() {
    return g_scene_stale.exchange(false);
}

bool bar::nx::take_loaded_picture() {
    std::lock_guard lock{g_picture_mutex};
    if (g_loaded_picture.empty()) return false;
    g_picture = g_loaded_picture;
    return true;
}

// ---- The pages in the game's menus (src/main/bar_menus.cpp), on the game's thread -----------------------------------
extern "C" int bar_nx_slot(int slot, char* title, int title_size, char* when, int when_size, uint16_t* picture) {
    const StateSlot found = read_slot(slot);
    if (!found.used) return 0;
    std::snprintf(title, (size_t)title_size, "%s", found.title.c_str());
    std::snprintf(when, (size_t)when_size, "%s", found.when.c_str());
    // Five bits a colour, with the rest spread over the neighbours.
    static const int kSpread[4][4] = {{0, 4, 1, 5}, {6, 2, 7, 3}, {1, 5, 0, 4}, {7, 3, 6, 2}};
    for (int i = 0; i < kThumbWidth * kThumbHeight; i++) {
        const uint32_t p = found.picture[(size_t)i];
        const int spread = kSpread[i / kThumbWidth % 4][i % kThumbWidth % 4];
        const auto five = [spread](uint32_t c) { return (uint32_t)std::min((int)(c & 0xFF) + spread, 255) >> 3; };
        picture[i] = (uint16_t)(five(p) << 11 | five(p >> 8) << 6 | five(p >> 16) << 1 | 1);
    }
    return 1;
}

extern "C" void bar_nx_slots_wanted() {
    want_state_picture();
}

extern "C" void bar_nx_slot_start(int save, int slot) {
    g_result.store(0);
    g_request.store((slot & 3) + (save != 0 ? 4 : 0));
}

extern "C" int bar_nx_slot_result() {
    return g_result.load();
}
