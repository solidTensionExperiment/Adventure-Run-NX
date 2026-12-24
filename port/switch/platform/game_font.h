// platform/game_font.h - text in the game's own menu font, read from the user's ROM while running.
// The port contains none of it: without the ROM there is no font.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bar::nx {

class GameFont {
public:
    // Finds the ROM (the stored copy, or any dump of the USA cartridge in the data folder, in any byte
    // order) and reads one of its fonts, by its place there. False: no ROM yet, or another version of the game.
    // Portuguese's letters with accents are added under their Latin-1 codes (src/main/bar_accents.cpp), to the menu font also
    // the German and French ones that the tips use, and parentheses.
    bool load(uint32_t offset);
    bool loaded() const { return !glyphs_.empty(); }

    // `size` is the height of a capital in pixels.
    float width(const std::string& text, float size) const;
    // Draws onto opaque RGBA pixels (0xAABBGGRR, `stride` in pixels), top left corner at x, y, with the
    // black shadow the game gives its menu texts.
    void draw(uint32_t* pixels, int width, int height, int stride, float x, float y, float size, uint32_t colour,
              const std::string& text) const;

    struct Glyph {
        char character = 0;
        int width = 0, height = 0;
        std::vector<uint8_t> alpha;
    };
    const Glyph* find(char c) const;

private:
    void add_german_and_french(int top, int bottom);
    void draw_glyph(uint32_t* pixels, int width, int height, int stride, float x, float y, float scale, uint32_t colour,
                    float softness, float opacity, const Glyph& glyph) const;

    std::vector<Glyph> glyphs_;
    float space_ = 0.0f;
    int capital_ = 0;
};

// The one the start-up screens share; loaded at the first call.
const GameFont& game_font();

}
