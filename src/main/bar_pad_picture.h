// bar_pad_picture.h - the Switch controller drawn into the Controller options' background picture.
#pragma once

#include <cstdint>
#include <vector>

namespace bar::pad_picture {

// The game's picture, and where it is on the 320x240 screen: pixel (x, y) is at (40 + x, 209 - y),
// with the screen's y counted from the bottom as the label functions do.
constexpr int kWidth = 240;
constexpr int kHeight = 178;
constexpr float kScreenLeft = 40.0f;
constexpr float kScreenTop = 209.0f;

// Checksums (checksum() below) of the two pictures in the USA ROM, without their row padding and with
// the odd rows' words put back in order (bar_controller.cpp, bar_picture_loaded).
constexpr uint32_t kControllerPicture = 0x46929E6Au;   // UVBT 0x1D, the Controller screen
constexpr uint32_t kCustomPicture = 0x036FE371u;       // UVBT 0x57, behind the Custom list

// The controller (bar_pad_image.inc, 114x81) and its buttons, in the picture's pixels.
constexpr float kCentreX = 122.0f;
constexpr int kImageLeft = 65, kImageTop = 44;
constexpr float kStickX = 89.5f, kStickY = 68.8f;
constexpr float kDpadX = 104.1f, kDpadY = 85.1f;
constexpr float kRightStickX = 137.5f, kRightStickY = 84.0f;
constexpr float kFaceX = 153.5f, kFaceY = 68.5f, kFaceStep = 9.0f, kFaceStepY = 8.0f;
constexpr float kPlusStep = 14.5f, kPlusY = 59.5f;
constexpr float kShoulderX = 32.0f, kShoulderY = 45.0f;       // from kCentreX: ZL / ZR, the top of the ridge
constexpr float kBumperX = 42.0f, kBumperY = 50.0f;           // L / R, its outer end

// The help page before a Beetle Battle: another picture with the N64 controller, in tiles of 48x42.
constexpr int kBattleWidth = 240, kBattleHeight = 166, kBattleTile = 48;
constexpr uint32_t kBattlePicture = 0x4858E75Eu;
// What draw_battle put together, for scripts/make-hd-textures.py, which does it again four times as large: the picture
// without words, lines and letters, the same without the controller as well, and where they go (picture's pixels).
struct BattleParts {
    std::vector<uint16_t> base, background;
    struct Word { int x, y, w, h, to_x, to_y; };        // from the game's picture
    struct Line { float x0, y0, x1, y1; };
    struct Letter { float x, y; char name; };           // its middle
    std::vector<Word> words;
    std::vector<Line> lines;
    std::vector<Letter> letters;
};
// The Switch controller there, with the lines from "reverse", "weapon", "gas" and "brake" to Y, B, ZR and ZL. `write`, if there
// is one, makes the cover of the four words itself (kBattleWidth x kBattleHeight), at to_x and to_y.
void draw_battle(std::vector<uint16_t>& pixels, BattleParts* parts = nullptr,
                 void (*write)(std::vector<float>& white, const BattleParts::Word* words) = nullptr);

// Repaints `pixels` (kWidth x kHeight, RGBA5551). `pale`: in the Custom picture's blue tones.
void draw(std::vector<uint16_t>& pixels, bool pale);
uint32_t checksum(const std::vector<uint16_t>& pixels);

} // namespace bar::pad_picture
