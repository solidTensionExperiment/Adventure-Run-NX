// bar_portuguese.h - the Switch build's fourth and fifth language: what bar_menus.cpp and bar_controller.cpp need of it.
#pragma once

#include <cstdint>
#include <vector>

#include "bar_pad_picture.h"
#include "recomp.h"

namespace bar::portuguese {

bool chosen(uint8_t* rdram);         // one of the two
bool spanish(uint8_t* rdram);
void put_language(uint8_t* rdram);   // the game's own, from settings.ini
enum PortTitle { kNoPortTitle = -1, kTitleLoad, kTitleMore, kTitleUpdate };
bool title(uint8_t* rdram, recomp_context* ctx, PortTitle port);
bool draw_title(uint8_t* rdram, recomp_context* ctx, const char* text);     // in any language
void texture_loaded(uint8_t* rdram, uint32_t texture);
void picture_loaded(uint8_t* rdram, uint32_t picture);
void battle_words(std::vector<float>& white, const pad_picture::BattleParts::Word* words);
void battle(std::vector<uint16_t>& pixels, bool own_buttons);

} // namespace bar::portuguese
