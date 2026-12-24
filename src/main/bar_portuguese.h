// bar_portuguese.h - the Switch build's fourth language: what bar_menus.cpp and bar_controller.cpp need of it.
#pragma once

#include <cstdint>
#include <vector>

#include "bar_pad_picture.h"
#include "recomp.h"

namespace bar::portuguese {

bool chosen(uint8_t* rdram);
bool title(uint8_t* rdram, recomp_context* ctx, const char* text);
bool draw_title(uint8_t* rdram, recomp_context* ctx, const char* text);     // in any language
void texture_loaded(uint8_t* rdram, uint32_t texture);
void picture_loaded(uint8_t* rdram, uint32_t picture);
void battle_words(std::vector<float>& white, const pad_picture::BattleParts::Word* words);
void battle(std::vector<uint16_t>& pixels, bool own_buttons);

} // namespace bar::portuguese
