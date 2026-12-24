// platform/port_menu.h - the port's own menu, over the paused game (port_menu.cpp, menu_overlay.cpp).
#pragma once
#include <cstdint>
#include <vector>

namespace bar::nx {

enum MenuKeys : unsigned {
    kMenuUp = 1, kMenuDown = 2, kMenuLeft = 4, kMenuRight = 8, kMenuAccept = 16, kMenuBack = 32,
};

// Any thread.
bool port_menu_open();
// Main thread. show: pauses the game; `players` has a bit for each one with a controller, `keys` are those already held.
void port_menu_show(unsigned players, unsigned keys, uint64_t now);
void port_menu_keys(unsigned keys, uint64_t now);
// Main thread, all the time: goes on with a save state that is being saved or loaded.
void port_menu_tick();
// Main thread: "Slot n loaded, press A to continue", over the game that is paused already (game_slots.cpp).
void port_menu_ready(int slot);

// Graphics thread: the menu's picture when it is not the one of `version`, RGBA, top row first, for a 1280x720 screen.
constexpr int kMenuScreenWidth = 1280, kMenuScreenHeight = 720;
bool port_menu_picture(uint32_t& version, std::vector<uint32_t>& pixels, int& width, int& height);
// menu_overlay.cpp: before a present, over the game's picture.
void draw_port_menu();
// The game's picture without the menus, for a save state (menu_overlay.cpp).
constexpr int kThumbWidth = 288, kThumbHeight = 162;
void take_menu_picture();
// The same for the next slot to be saved (game_slots.cpp). want: the graphics thread takes it at the next present (menu_overlay.cpp).
void want_state_picture();
bool state_picture_wanted();
void take_state_picture(std::vector<uint32_t> pixels);
// A state was loaded: the race that was kept is not on the screen any more. The other gives the picture of its slot.
bool scene_was_replaced();
bool state_picture_held();      // the question about saving after a race is on the screen
bool take_loaded_picture();

}
