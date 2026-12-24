// platform/updater.h - a newer version of the port, from its releases on GitHub (updater_switch.cpp).
#pragma once

#include <string>

namespace bar::nx {

// Looks for one on a thread of its own, once; `program` is argv[0]. Nothing comes of it without a network, without a newer
// version, or with one the player does not want to hear of.
void update_look(const char* program);
// The update is in its place, the player has been told, and the game is to start again.
bool update_wants_restart();
// Before the process ends: not between the two moves that put the update in place.
void update_settle();
// What the loader gets for that: where the program is.
const std::string& update_program();

} // namespace bar::nx
