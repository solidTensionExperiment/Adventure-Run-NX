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

// Graphics thread: the menu's picture when it is not the one of `version`, RGBA, top row first, for a 1280x720 screen.
constexpr int kMenuScreenWidth = 1280, kMenuScreenHeight = 720;
bool port_menu_picture(uint32_t& version, std::vector<uint32_t>& pixels, int& width, int& height);
// menu_overlay.cpp: before a present, over the game's picture.
void draw_port_menu();
// The game's picture without the menu, for a save state: taken once after the menu opened (menu_overlay.cpp).
constexpr int kThumbWidth = 288, kThumbHeight = 162;
bool port_menu_wants_picture();
void port_menu_take_picture(std::vector<uint32_t> pixels);
void take_menu_picture();

}
