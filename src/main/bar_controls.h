// bar_controls.h - the control profiles of the Switch build (bar_controller.cpp), for its pages in bar_menus.cpp.
#pragma once

#include <cstdint>

#include "bar_gyro.h"
#include "recomp.h"

namespace bar::controls {

// Of a player's controller. Trigger is the N64 controller's only: a Switch controller has the same buttons in it as in Standard.
enum Profile { kStandard, kTrigger, kCustom1, kCustom2, kCustom3, kProfiles };

bool n64_pad(int port);             // Nintendo's N64 controller, which has no gyro
Profile profile(int port);
void step_profile(uint8_t* rdram, int port, int step);      // to the next one, 1, or the one before, -1
Gyro gyro(int port);                // the profile's; off for the N64 controller
void set_gyro(int port, const Gyro& gyro);

} // namespace bar::controls

// bar_menus.cpp: from a player's controller screen to that player's gyro page.
extern "C" void bar_menus_open_gyro(uint8_t* rdram, int port);
