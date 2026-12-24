// bar_text.cpp - every text the game prints passes here (rule W of scripts/fix-recompiled.sh, uvFontPrintStr): it gets its
// Portuguese (bar_portuguese.cpp), and one that is wider than the place it is in is made smaller.
//
// The game centres a text by its width, or starts it at the left of a column, and never looks whether it fits: its own texts
// were made to, and where German and French are too long for the largest font it takes a smaller one. Portuguese, which is
// English for the game, gets the largest. The font module keeps its scale with each printed text (sFontScaleX, sFontScaleY), so
// such a text is printed with a smaller one, in the middle of its place.
//
// BAR_DBG_TEXT=1 checks all that is printed, frame by frame: each text with where it is the first time it is there, "OUTSIDE"
// for one that leaves its card or the screen, "OVERLAP" for two that cover each other. port/switch/hosttest/README.md.
#include <cstdint>

#include "recomp.h"

#if defined(__SWITCH__)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

extern "C" uint32_t bar_font_text(uint8_t* rdram, uint32_t text, uint32_t font);
extern "C" int bar_translated(int index, const char** english, const char** portuguese, const char** spanish);     // bar_portuguese.cpp
extern "C" int bar_menus_card(uint8_t* rdram, int* left, int* right, uint32_t* page);      // bar_menus.cpp

namespace {
    constexpr int kFontSection = 287;
    constexpr uint32_t kSettings = 0x80025CF0;
    enum { kScaleX = 0x9DC, kScaleY = 0x9E0, kSpace = 0x9E4, kCount = 0x9E8, kFont = 0x9EC, kMessages = 0xD20 };        // in the font module
    enum { kGlyphs = 0xC, kEntry = 16, kGlyphWidth = 0, kGlyphHeight = 12 };

    gpr at(uint32_t address) { return (gpr)(int32_t)address; }
    gpr font_module(int offset) { return at((uint32_t)section_addresses[kFontSection] + (uint32_t)offset); }
    float read_float(uint8_t* rdram, gpr address) {
        const int32_t bits = MEM_W(0, address);
        float f;
        std::memcpy(&f, &bits, sizeof(f));
        return f;
    }

    std::string read_text(uint8_t* rdram, uint32_t address) {
        std::string s;
        for (int i = 0; i < 127 && MEM_BU(i, at(address)) != 0; i++) s += (char)MEM_BU(i, at(address));
        return s;
    }

    // What _uvFontStrWidth adds up, before the scale.
    int natural_width(uint8_t* rdram, uint32_t font, const std::string& text) {
        const std::string characters = read_text(rdram, (uint32_t)MEM_W(0, at(font)));
        const gpr glyphs = at((uint32_t)MEM_W(kGlyphs, at(font)));
        int total = 0;
        for (const char c : text) {
            if (c == '\n') continue;
            const size_t g = characters.find(c);
            total += g != std::string::npos ? MEM_H((int)g * kEntry + kGlyphWidth, glyphs) : MEM_W(0, font_module(kSpace));
        }
        return total;
    }

    int32_t g_scale[2] = {};        // the game's, x and y, while a smaller one is in its place
    bool g_scaled = false;
    int g_room_left = 0, g_room_right = 0;
    constexpr int kQueue = 50, kMessageSize = 0x7C;
    bool g_small[kQueue] = {};      // which of the font module's queue have one
    void write_float(uint8_t* rdram, gpr address, float f) {
        int32_t bits;
        std::memcpy(&bits, &f, sizeof(bits));
        MEM_W(0, address) = bits;
    }

    // ---- BAR_DBG_TEXT -------------------------------------------------------------------------------
    struct Printed { int left, bottom, right, top; std::string text; };
    std::vector<Printed> g_frame;
    uint32_t g_page = 0;
    int g_left = 0, g_right = 320;

    // BAR_DBG_TEXT=words: how wide each English text, its Portuguese and its Spanish are, once for each font.
    void compare_words(uint8_t* rdram, uint32_t font) {
        static const bool wanted = std::getenv("BAR_DBG_TEXT") != nullptr && std::strcmp(std::getenv("BAR_DBG_TEXT"), "words") == 0;
        static std::set<uint32_t> done;
        if (!wanted || !done.insert(font).second) return;
        const char *english, *portuguese, *spanish;
        for (int i = 0; bar_translated(i, &english, &portuguese, &spanish); i++) {
            std::fprintf(stderr, "[words] %d|%d|%d|%d|%s|%s|%s\n", (int)MEM_H(kGlyphHeight, at((uint32_t)MEM_W(kGlyphs, at(font)))),
                         natural_width(rdram, font, english), natural_width(rdram, font, portuguese), natural_width(rdram, font, spanish), english,
                         portuguese, spanish);
        }
    }

    bool checking() {
        static const bool on = std::getenv("BAR_DBG_TEXT") != nullptr;
        return on;
    }
    void report(const char* what, const std::string& line) {
        static std::set<std::string> seen;
        if (seen.insert(what + line).second) std::fprintf(stderr, "[text] %-7s %s\n", what, line.c_str());
    }
    std::string described(const Printed& p) {
        char where[64];
        std::snprintf(where, sizeof(where), "%d..%d y %d..%d ", p.left, p.right, p.bottom, p.top);
        return where + ("\"" + p.text + "\"");
    }
}

// bar_menus.cpp: from here on the texts have only this much room. Both 0: that of the page again.
extern "C" void bar_text_room(int left, int right) {
    g_room_left = left;
    g_room_right = right;
}

// uvFontPrintStr(x, y, string), first thing.
extern "C" void bar_font_print(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t font = (uint32_t)MEM_W(0, font_module(kFont));
    ctx->r6 = (gpr)(int32_t)bar_font_text(rdram, (uint32_t)ctx->r6, font);
    g_scaled = false;
    const uint32_t text = (uint32_t)ctx->r6;
    if (font < 0x80000000u || text < 0x80000000u) return;
    const float scale = read_float(rdram, font_module(kScaleX));
    const std::string characters = read_text(rdram, text);
    const int natural = natural_width(rdram, font, characters);
    int left = 0, right = 320, x = (int)(int32_t)ctx->r4, width = (int)((float)natural * scale);
    uint32_t page = 0;
    bool placed = bar_menus_card(rdram, &left, &right, &page) != 0;
    const int card_left = left, card_right = right;
    if (g_room_right != 0) {
        placed = true;
        left = g_room_left;
        right = g_room_right;
    }
    // Wider than the card, or in a column at its right that is too narrow. (A text far outside is on its way in or out.)
    const bool wide = placed && width > right - left;
    const bool past = placed && !wide && x >= left && x + width > right && (right - x) * 10 >= width * 7;
    // The arenas' names stand in the middle of their pictures, and the first picture is at the card's edge.
    constexpr uint32_t kArenas = 0x1FFE4;
    const bool before = placed && !wide && !past && page == kArenas && x < left && (left - x) * 5 <= width;
    if (wide || past || before) {
        const int room = wide ? right - left : past ? right - x : width - 2 * (left - x);
        const float smaller = (float)room / (float)width;
        const gpr scales[2] = {font_module(kScaleX), font_module(kScaleY)};
        for (int i = 0; i < 2; i++) {
            g_scale[i] = MEM_W(0, scales[i]);
            write_float(rdram, scales[i], read_float(rdram, scales[i]) * smaller);
        }
        g_scaled = true;
        // Centred where the game has centred it; its shadow, which is a pixel or four beside it, stays there.
        if (wide || before) x = std::max(x + (width - room) / 2, left);
        width = room;
        ctx->r4 = (gpr)x;
    }
    const int place = MEM_W(0, font_module(kCount));
    if (place >= 0 && place < kQueue) g_small[place] = g_scaled;
    if (!checking()) return;
    compare_words(rdram, font);
    Printed p;
    const int height = (int)((float)MEM_H(kGlyphHeight, at((uint32_t)MEM_W(kGlyphs, at(font)))) * read_float(rdram, font_module(kScaleY)));
    p.left = x;
    p.right = x + width;
    p.bottom = (int)(int32_t)ctx->r5;
    p.top = p.bottom + height;
    p.text = characters;
    if (p.text.empty() || p.text == "<" || p.text == ">") return;         // the game's arrows touch the word between them
    g_page = page;
    g_left = card_left;
    g_right = card_right;
    g_frame.push_back(p);
}

// The same function, last thing.
extern "C" void bar_font_printed(uint8_t* rdram) {
    if (g_scaled) {
        MEM_W(0, font_module(kScaleX)) = g_scale[0];
        MEM_W(0, font_module(kScaleY)) = g_scale[1];
    }
    g_scaled = false;
}

// uvFontMsgGenDlist(display list, printed text), first thing: the sprite that all texts are drawn with ignores its scale
// without SP_SCALE.
extern "C" void bar_font_sprite(uint8_t* rdram, uint32_t message) {
    constexpr int kSprite = 0x980, kAttributes = 0x14, kScaleBit = 0x10;
    const gpr attributes = ADD32(font_module(kSprite), kAttributes);
    const uint32_t place = (message - (uint32_t)font_module(kMessages)) / kMessageSize;
    const bool scaled = place < kQueue && g_small[place];
    MEM_H(0, attributes) = (int16_t)((MEM_HU(0, attributes) & ~kScaleBit) | (scaled ? kScaleBit : 0));
}

// The font module's queue is emptied before a page is drawn over the race: what was in it is behind the card.
extern "C" void bar_text_behind() { g_frame.clear(); }

// bar_savestate.cpp, once a frame of the game.
extern "C" void bar_text_frame(uint8_t* rdram) {
    if (g_frame.empty()) return;
    char page[40];
    std::snprintf(page, sizeof(page), "state %d page %X ", (int)MEM_W(0xA4, at(kSettings)), (unsigned)g_page);
    for (size_t i = 0; i < g_frame.size(); i++) {
        const Printed& a = g_frame[i];
        report("at", page + described(a));
        if (a.left < g_left || a.right > g_right + 4 || a.bottom < 8 || a.top > 236) report("OUTSIDE", page + described(a));
        for (size_t j = 0; j < i; j++) {
            const Printed& b = g_frame[j];
            if (a.text == b.text && std::abs(a.left - b.left) < 6 && std::abs(a.bottom - b.bottom) < 6) continue;       // its shadow
            const int across = std::min(a.right, b.right) - std::max(a.left, b.left), up = std::min(a.top, b.top) - std::max(a.bottom, b.bottom);
            if (across > 3 && up > 4) report("OVERLAP", page + described(a) + "  and  " + described(b));
        }
    }
    g_frame.clear();
}

#else

extern "C" void bar_font_print(uint8_t*, recomp_context*) {}
extern "C" void bar_font_printed(uint8_t*) {}
extern "C" void bar_font_sprite(uint8_t*, uint32_t) {}
extern "C" void bar_text_room(int, int) {}
extern "C" void bar_text_behind() {}
extern "C" void bar_text_frame(uint8_t*) {}

#endif
