// bar_accents.h - the letters with accents that Portuguese and Spanish need, made from the game's own fonts.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bar::accents {

// One character of a font: its cover, 0 to 1, row by row from the top.
struct Glyph {
    int width = 0, height = 0;
    std::vector<float> cover;
    float at(int x, int y) const { return x >= 0 && y >= 0 && x < width && y < height ? cover[(size_t)(y * width + x)] : 0.0f; }
};

// A font as the caller has it: the character with this code, or an empty glyph.
struct Font {
    virtual ~Font() = default;
    virtual Glyph glyph(unsigned char code) const = 0;
};

struct Letter {
    unsigned char code;     // Latin-1
    bool spanish;           // one of those that came later, with Spanish: after all the others
    Glyph glyph;
};

// All that can be made from the letters the font has. `soft` for a font of blurred letters (the shadows of another).
// `between` is called before each of them.
std::vector<Letter> letters(const Font& font, bool soft, void (*between)() = nullptr);

// The letter without its accent, for a font that does not have it.
char plain(unsigned char latin1);

} // namespace bar::accents
