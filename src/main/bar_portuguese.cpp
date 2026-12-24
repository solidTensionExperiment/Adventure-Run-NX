// bar_portuguese.cpp - the Switch build's fourth and fifth language: Portuguese (Brazil) and, since 1.1.9, Spanish.
//
// The game has English, German and French, each text three times and chosen by gOptionsLanguage where it is used. A fourth
// column in some two hundred tables of twelve modules is not to be had without rebuilding the game. So for the game this language is
// English, and what it writes is translated where all of it passes (written for Portuguese; Spanish is the same with other words):
//
//   * text      _uvFontStrWidth and uvFontPrintStr get the Portuguese for the English string (bar_portuguese_words.h), so
//               what is centred or put to the right is measured in Portuguese as well. The strings that the game puts
//               together ("1. Easy", "Player 2") are taken apart again;
//   * letters   the fonts get the accented letters when the game loads them (bar_accents.cpp), after their own ones and
//               under their Latin-1 codes, in every language: a font loaded in one can be used in another;
//   * pictures  the titles of the menus' pages are drawn anew, and the words in pictures are painted over when the
//               picture is loaded: what the HUD says, the car's three values, the help before a Beetle Battle and more.
//
// Which language it is is in settings.ini ("portuguese", "spanish"), not in the Controller Pak, whose format has no room for a fourth.
// Hooks: scripts/fix-recompiled.sh, rule W. The Options row and the language page are in bar_menus.cpp.
#include <cstdint>

#include "recomp.h"

#if defined(__SWITCH__)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "bar_accents.h"
#include "bar_pad_picture.h"
#include "bar_portuguese.h"
#include "bar_portuguese_words.h"

// port/switch/platform/settings_switch.cpp, game_font.cpp: a character of UVFT file 0 or 6, accents included; its width.
extern "C" {
    int bar_nx_option(int option);
    void bar_nx_set_option(int option, int value);
    int bar_nx_font_glyph(int font, unsigned char code, int* height, const uint8_t** alpha);

    void _uvMemAllocAlign8(uint8_t* rdram, recomp_context* ctx);        // bytes
    void _uvMemFree(uint8_t* rdram, recomp_context* ctx);

    void bar_breathe();                 // bar_preempt.cpp: lets the sound have its turn in long work
}

namespace {
    constexpr int kSelection = 167, kCarAnim = 29;      // section indices in the recompiled ELF
    constexpr uint32_t kLanguage = 0x80025CF0 + 0x174;
    constexpr uint32_t kGfxMgr = 0x80025C08, kGfxState = 0x80025C44;
    constexpr int kTranslationOption = 7, kGameLanguageOption = 12;      // bar_nx_option
    constexpr uint32_t kPortStrings = 0x80FFC000, kPortStringsEnd = 0x80FFDE00;     // bar_menus.cpp's
    constexpr uint32_t kScratch = kPortStringsEnd;      // one string, 0x80 bytes
    constexpr int kPrinted = 50;                        // characters that the font prints
    constexpr int kLanguageNames = 0x2038C, kPageTitle = 0x21CE4;       // in "selection": char* [language]; s32
    constexpr uint32_t kTitlePixels = 0x807EC000, kTitleEnd = 0x80800000;       // after bar_menus.cpp's pictures and lists

    gpr at(uint32_t address) { return (gpr)(int32_t)address; }
    uint32_t sel(int offset) { return (uint32_t)section_addresses[kSelection] + (uint32_t)offset; }

    // 0 none, 1 Portuguese, 2 Spanish. What there is of each stands in this order everywhere below.
    constexpr int kTranslations = 2;
    int translation(uint8_t* rdram) { return MEM_W(0, at(kLanguage)) == 0 ? std::clamp(bar_nx_option(kTranslationOption), 0, kTranslations) : 0; }
    bool on(uint8_t* rdram) { return translation(rdram) != 0; }
    // Of two texts that of the translation that is on.
    const char* text_of(const char* portuguese, const char* spanish) { return bar_nx_option(kTranslationOption) == 2 ? spanish : portuguese; }

    template <typename... Args> int32_t call(uint8_t* rdram, recomp_context* ctx, recomp_func_t* function, Args... args) {
        const int32_t list[sizeof...(args) + 1] = {(int32_t)args..., 0};
        recomp_context c = *ctx;
        c.f_odd = &c.f0.u32h;
        c.r29 = ADD32(c.r29, -0x50);
        gpr* const in[4] = {&c.r4, &c.r5, &c.r6, &c.r7};
        for (size_t i = 0; i < sizeof...(args) && i < 4; i++) *in[i] = (gpr)list[i];
        function(rdram, &c);
        return (int32_t)c.r2;
    }

    // ---- The words --------------------------------------------------------------------------------
    using Dictionary = std::unordered_map<std::string, const char*>;
    struct Dictionaries { Dictionary of[kTranslations]; };
    template <size_t N> Dictionaries dictionaries(const Words (&words)[N]) {
        Dictionaries d;
        for (const Words& w : words) {
            d.of[0].emplace(w.english, w.portuguese);
            d.of[1].emplace(w.english, w.spanish);
        }
        return d;
    }
    enum class From { Game, Port, Colours };

    bool look_up(const std::string& text, From from, std::string& out) {
        static const Dictionaries games = dictionaries(kGameWords), ports = dictionaries(kPortWords), all_colours = dictionaries(kColourWords);
        const int t = bar_nx_option(kTranslationOption) == 2 ? 1 : 0;
        const Dictionary &game = games.of[t], &port = ports.of[t], &colours = all_colours.of[t];
        if (from != From::Game) {
            const Dictionary& first = from == From::Port ? port : colours;
            const auto found = first.find(text);
            if (found != first.end()) {
                out = found->second;
                return true;
            }
        }
        const auto found = game.find(text);
        if (found == game.end()) return false;
        out = found->second;
        return true;
    }

    bool letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
    bool digit(char c) { return c >= '0' && c <= '9'; }

    // "" when there is nothing to translate in it.
    bool translate(const std::string& text, From from, std::string& out, int depth = 0) {
        // Spaces and all: the port has words that differ from others only in one at the end.
        if (from == From::Port && depth == 0 && look_up(text, from, out)) return true;
        size_t first = 0, last = text.size();
        while (first < last && text[first] == ' ') first++;
        while (last > first && text[last - 1] == ' ') last--;
        if (first == last || depth > 3) return false;
        const std::string body = text.substr(first, last - first), before = text.substr(0, first);
        if (std::none_of(body.begin(), body.end(), letter)) return false;
        std::string found;
        if (look_up(body, from, found)) {
            out = before + found;       // what the game pads with spaces at the end is not needed
            return true;
        }
        // "1. Easy", "2 Race"
        size_t number = 0;
        while (number < body.size() && digit(body[number])) number++;
        if (number > 0 && number < body.size()) {
            size_t rest = number + (body[number] == '.' ? 1 : 0);
            const size_t gap = rest;
            while (rest < body.size() && body[rest] == ' ') rest++;
            if (rest > gap && translate(body.substr(rest), from, found, depth + 1)) {
                out = before + body.substr(0, rest) + found;
                return true;
            }
        }
        // "Track - Easy", "Single Race/Novice", two spaces between two words
        for (const char* const between : {"  ", " - ", "/", ": "}) {
            const size_t cut = body.find(between), size = std::char_traits<char>::length(between);
            if (cut == std::string::npos || cut == 0) continue;
            size_t right = cut + size;
            while (right < body.size() && body[right] == ' ') right++;
            const std::string a = body.substr(0, cut), b = body.substr(right);
            std::string pa = a, pb = b;
            const bool ta = translate(a, from, pa, depth + 1), tb = translate(b, from, pb, depth + 1);
            if (ta || tb) {
                out = before + pa + body.substr(cut, right - cut) + pb;
                return true;
            }
        }
        // "Continues 3"
        size_t tail = body.size();
        while (tail > 0 && digit(body[tail - 1])) tail--;
        if (tail < body.size() && tail > 1 && body[tail - 1] == ' ' && translate(body.substr(0, tail - 1), from, found, depth + 1)) {
            out = before + found + body.substr(tail - 1);
            return true;
        }
        return false;
    }

    std::string read_string(uint8_t* rdram, uint32_t address) {
        std::string s;
        for (int i = 0; i < 0x7F; i++) {
            const char c = (char)MEM_B(i, at(address));
            if (c == '\0') break;
            s += c;
        }
        return s;
    }

    bool has_code(uint8_t* rdram, uint32_t characters, unsigned char code) {
        for (int i = 0; i < 160; i++) {
            const unsigned c = MEM_BU(i, at(characters));
            if (c == code) return true;
            if (c == 0) break;
        }
        return false;
    }

    // ---- Pictures of words ------------------------------------------------------------------------
    // One value a pixel, from the top.
    struct Plane {
        int w, h;
        std::vector<float> v;
        Plane(int width, int height, float value = 0.0f) : w(width), h(height), v((size_t)(width * height), value) {}
        float get(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h ? v[(size_t)(y * w + x)] : 0.0f; }
        float& operator()(int x, int y) { return v[(size_t)(y * w + x)]; }
        float operator()(int x, int y) const { return v[(size_t)(y * w + x)]; }
    };

    struct Character { int width = 0, height = 0; const uint8_t* alpha = nullptr; };
    Character character(int font, char c) {
        Character g;
        g.width = bar_nx_font_glyph(font, (unsigned char)c, &g.height, &g.alpha);
        return g;
    }
    constexpr float kSpaceWidth = 6.0f, kGap = 1.0f;

    float text_width(int font, const std::string& text) {
        float total = 0.0f;
        for (const char c : text) {
            const Character g = character(font, c);
            total += g.width > 0 ? (float)g.width + kGap : kSpaceWidth;
        }
        return total > 0.0f ? total - kGap : 0.0f;
    }

    struct Line {
        float x, y;                     // where the top left corner of the font's cells goes, in pixels
        float sx, sy;                   // pixels for each of the font's
        float angle = 0.0f;             // of the whole line, radians, up to the right
        float arc = 0.0f;               // the middle this much higher than the ends
        float sway = 0.0f;              // every other letter turned this much one way, the rest the other
    };

    // Adds the text's cover, 0 to 1. `down`, if there is one, gets how far down in its letter each pixel is, 0 to 1.
    void put_text(Plane& to, int font, const std::string& text, const Line& line, Plane* down = nullptr) {
        constexpr int n = 5;
        const float total = std::max(text_width(font, text), 1.0f), cap = font == 0 ? 19.0f : 13.0f;
        const float slope = std::clamp(1.4f * std::max(line.sx, line.sy) + 0.5f, 1.3f, 4.0f);
        float pen = 0.0f;
        int index = 0;
        for (const char c : text) {
            const Character g = character(font, c);
            if (g.width <= 0) {
                pen += kSpaceWidth;
                continue;
            }
            bar_breathe();
            const float middle = pen + (float)g.width / 2, along = middle / total * 2.0f - 1.0f;
            const float turn = line.angle + (index++ % 2 == 0 ? line.sway : -line.sway) - (line.arc != 0.0f ? along * 4.0f * line.arc / (total * line.sx) : 0.0f);
            // The letter's middle on the page.
            const float ca = std::cos(line.angle), sa = std::sin(line.angle);
            const float ox = middle * line.sx, oy = cap / 2 * line.sy - line.arc * (1.0f - along * along);
            const float mx = line.x + ox * ca + oy * sa, my = line.y - ox * sa + oy * ca;
            const float ct = std::cos(turn), st = std::sin(turn);
            const float reach = std::hypot((float)g.width * line.sx, (float)g.height * line.sy) + 2.0f;
            const auto sample = [&](float u, float v) {
                const int x0 = (int)std::floor(u - 0.5f), y0 = (int)std::floor(v - 0.5f);
                const float fx = u - 0.5f - (float)x0, fy = v - 0.5f - (float)y0;
                const auto a = [&](int x, int y) { return x < 0 || y < 0 || x >= g.width || y >= g.height ? 0.0f : (float)g.alpha[y * g.width + x] / 255.0f; };
                return (a(x0, y0) * (1 - fx) + a(x0 + 1, y0) * fx) * (1 - fy) + (a(x0, y0 + 1) * (1 - fx) + a(x0 + 1, y0 + 1) * fx) * fy;
            };
            for (int y = std::max((int)(my - reach), 0); y < std::min((int)(my + reach) + 1, to.h); y++) {
                bar_breathe();
                for (int x = std::max((int)(mx - reach), 0); x < std::min((int)(mx + reach) + 1, to.w); x++) {
                    float sum = 0.0f, row = 0.0f;
                    for (int s = 0; s < n * n; s++) {
                        const float px = (float)x + ((float)(s % n) + 0.5f) / n - mx, py = (float)y + ((float)(s / n) + 0.5f) / n - my;
                        const float u = (px * ct - py * st) / line.sx + (float)g.width / 2, v = (px * st + py * ct) / line.sy + cap / 2;
                        sum += std::clamp((sample(u, v) - 0.5f) * slope + 0.5f, 0.0f, 1.0f);
                        row += v;
                    }
                    const float cover = sum / (n * n);
                    if (cover <= to(x, y)) continue;
                    to(x, y) = cover;
                    if (down != nullptr) (*down)(x, y) = std::clamp(row / (n * n) / cap, 0.0f, 1.0f);
                }
            }
            pen += (float)g.width + kGap;
        }
    }

    // As wide as `width` allows, in letters `cap` pixels high.
    Line fitted(int font, const std::string& text, float cap, float width) {
        const float sy = cap / (font == 0 ? 19.0f : 10.0f);
        return {0.0f, 0.0f, std::min(sy, width / std::max(text_width(font, text), 1.0f)), sy};
    }

    // The cover and what is near it: 1 up to `solid` pixels away, 0 from `solid + fade` on.
    Plane around(const Plane& from, float solid, float fade) {
        Plane out(from.w, from.h);
        const int reach = (int)std::ceil(solid + fade);
        for (int y = 0; y < from.h; y++) {
            bar_breathe();
            for (int x = 0; x < from.w; x++) {
                float best = 0.0f;
                for (int dy = -reach; dy <= reach; dy++) {
                    for (int dx = -reach; dx <= reach; dx++) {
                        const float a = from.get(x + dx, y + dy);
                        if (a > best) best = std::max(best, a * std::clamp((solid + fade - std::hypot((float)dx, (float)dy)) / fade, 0.0f, 1.0f));
                    }
                }
                out(x, y) = best;
            }
        }
        return out;
    }

    Plane blurred(const Plane& from, float sigma) {
        const int reach = (int)std::ceil(sigma * 3);
        std::vector<float> weight;
        float total = 0.0f;
        for (int d = -reach; d <= reach; d++) {
            weight.push_back(std::exp(-(float)(d * d) / (2 * sigma * sigma)));
            total += weight.back();
        }
        Plane middle(from.w, from.h), out(from.w, from.h);
        for (int pass = 0; pass < 2; pass++) {
            const Plane& in = pass == 0 ? from : middle;
            Plane& to = pass == 0 ? middle : out;
            for (int y = 0; y < from.h; y++) {
                bar_breathe();
                for (int x = 0; x < from.w; x++) {
                    float sum = 0.0f;
                    for (int d = -reach; d <= reach; d++) sum += weight[(size_t)(d + reach)] * (pass == 0 ? in.get(x + d, y) : in.get(x, y + d));
                    to(x, y) = sum / total;
                }
            }
        }
        return out;
    }

    struct Colour { float r, g, b; };
    Colour mixed(Colour a, Colour b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
    uint16_t packed(Colour c, int alpha) {
        const auto five = [](float v) { return std::clamp((int)(v * 31.0f + 0.5f), 0, 31); };
        return (uint16_t)(five(c.r) << 11 | five(c.g) << 6 | five(c.b) << 1 | alpha);
    }
    Colour unpacked(uint16_t v) { return {(float)(v >> 11 & 31) / 31.0f, (float)(v >> 6 & 31) / 31.0f, (float)(v >> 1 & 31) / 31.0f}; }

    // The big painted words: a colour from top to bottom, light on the upper left edge and shadow on the lower right one.
    enum Paint { kFire, kGold, kIce };
    Colour painted(Paint paint, float down, float edge) {
        static constexpr Colour kStops[3][3] = {{{1.0f, 0.93f, 0.0f}, {1.0f, 0.62f, 0.05f}, {0.93f, 0.2f, 0.02f}},
                                                {{1.0f, 0.88f, 0.42f}, {0.93f, 0.66f, 0.22f}, {0.66f, 0.38f, 0.1f}},
                                                {{0.45f, 0.93f, 1.0f}, {0.2f, 0.72f, 0.95f}, {0.08f, 0.4f, 0.78f}}};
        const auto& s = kStops[paint];
        const Colour c = down < 0.5f ? mixed(s[0], s[1], down * 2) : mixed(s[1], s[2], down * 2 - 1);
        return edge > 0 ? mixed(c, {1.0f, 1.0f, 0.85f}, std::min(edge * 0.75f, 1.0f)) : mixed(c, {0.12f, 0.05f, 0.0f}, std::min(-edge * 0.5f, 1.0f));
    }

    // ---- The game's pictures in memory ------------------------------------------------------------
    uint32_t bytes_sum(uint8_t* rdram, uint32_t address, int size) {
        uint32_t h = 2166136261u;
        for (int i = 0; i < size; i++) h = (h ^ MEM_BU(i, at(address))) * 16777619u;
        return h;
    }

    // BAR_DUMP_PICTURES=<folder>: for scripts/make-hd-textures.py, which cannot find these in the ROM.
    void dump(const std::string& name, const std::vector<uint8_t>& bytes) {
        static const char* const folder = std::getenv("BAR_DUMP_PICTURES");
        if (folder == nullptr) return;
        if (std::FILE* f = std::fopen((std::string(folder) + "/" + name).c_str(), "wb")) {
            std::fwrite(bytes.data(), 1, bytes.size(), f);
            std::fclose(f);
        }
    }

    // A UVBT picture: tiles one after the other, the 32-bit halves of every 64 bits swapped in their odd lines.
    struct Picture {
        uint32_t sum;
        int width, row, height, tile_w, tile_h, bits;
        int offset(int x, int y) const {
            const int top = y / tile_h * tile_h, lines = std::min(tile_h, height - top), line = y - top, bytes = bits / 8;
            const int in_row = (x % tile_w) * bytes;
            return top * row * bytes + x / tile_w * tile_w * bytes * lines + line * tile_w * bytes + (in_row ^ (line & 1 ? 4 : 0));
        }
    };
    enum { kLoser, kLoserMask, kWinner, kWinnerMask, kAction, kActionMask, kAdventure, kAdventureMask, kExcitement, kExcitementMask, kMore,
           kMoreMask, kSpills, kSpillsMask, kThrills, kThrillsMask, kNotAvailable, kPictures };
    // UVBT 0x3F to 0x42, 0x45 to 0x50 and 0x58 in the USA ROM.
    constexpr Picture kPicture[kPictures] = {
        {0xFCF5F151u, 90, 100, 30, 100, 20, 16}, {0xED4D72FFu, 90, 96, 30, 96, 42, 8},
        {0xF10D3944u, 106, 108, 34, 108, 18, 16}, {0x2312DF62u, 106, 120, 34, 120, 19, 8},
        {0xE3F58E06u, 125, 128, 47, 128, 16, 16}, {0x24FF0C5Eu, 125, 128, 47, 128, 32, 8},
        {0x3351236Au, 186, 200, 48, 200, 10, 16}, {0x97B7CA2Bu, 186, 200, 48, 200, 20, 8},
        {0xAB0096BCu, 230, 256, 52, 256, 8, 16}, {0xD37FD728u, 230, 256, 52, 256, 16, 8},
        {0xA4C63489u, 230, 240, 42, 48, 42, 16}, {0x79224233u, 230, 256, 42, 256, 16, 8},
        {0x19E7A18Bu, 110, 128, 46, 128, 16, 16}, {0xD1F4CC03u, 110, 128, 46, 128, 32, 8},
        {0x3149BD38u, 125, 128, 45, 128, 16, 16}, {0x9E8B5A73u, 125, 128, 45, 128, 32, 8},
        {0xA298C717u, 195, 200, 158, 200, 10, 16}};
    struct Sign { const char *portuguese, *spanish; Paint paint; const char* text() const { return text_of(portuguese, spanish); } };
    constexpr Sign kSigns[] = {{"Perdedor", "Perdedor", kIce}, {"Vencedor", "Ganador", kGold}, {"A\xE7\xE3o", "Acci\xF3n", kFire}, {"Aventura", "Aventura", kFire},
                               {"Adrenalina", "Adrenalina", kFire}, {"e muito mais...", "\xA1y mucho m\xE1s!", kFire}, {"Batidas", "Choques", kFire},
                               {"Emo\xE7\xE3o", "Emoci\xF3n", kFire}};

    // The word in the middle of a picture, as large as it goes.
    void draw_sign(const Picture& p, const Sign& sign, Plane& cover, Plane& down) {
        const float margin = 5.0f, wide = (float)p.width - 2 * margin, arc = p.height > 40 ? 5.0f : 2.0f;
        const float cap = std::min(((float)p.height - 2 * margin - arc) / 1.2f, wide / text_width(0, sign.text()) * 19.0f * 1.25f);
        Line line = fitted(0, sign.text(), cap, wide);
        line.x = ((float)p.width - text_width(0, sign.text()) * line.sx) / 2;
        line.y = ((float)p.height - cap) / 2 + arc * 0.6f;
        line.arc = arc;
        line.sway = 0.05f;
        put_text(cover, 0, sign.text(), line, &down);
    }

    void dump_picture(uint8_t* rdram, const Picture& p, uint32_t pixels, const char* name) {
        std::vector<uint8_t> raw((size_t)(p.row * p.height * p.bits / 8));
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.row; x++) {
                for (int b = 0; b < p.bits / 8; b++) raw[(size_t)((y * p.row + x) * p.bits / 8 + b)] = (uint8_t)MEM_BU(p.offset(x, y) + b, at(pixels));
            }
        }
        dump("painted_" + std::string(name) + "_" + std::to_string(p.row) + "x" + std::to_string(p.height) + "_" + std::to_string(p.tile_w) + "x" +
             std::to_string(p.tile_h) + (p.bits == 8 ? ".ia8" : name[0] == 'n' ? ".ia16" : ".rgba16"), raw);
    }

    void paint_picture(uint8_t* rdram, int which, uint32_t pixels) {
        const Picture& p = kPicture[which];
        Plane cover(p.width, p.height), down(p.width, p.height);
        if (which == kNotAvailable) {       // along the diagonal: white on what the game makes blue
            const char* const kText = text_of("Indispon\xEDvel", "No disponible");
            Line line = fitted(0, kText, 27.0f, 208.0f);
            line.angle = 0.66f;
            const float length = text_width(0, kText) * line.sx, ca = std::cos(line.angle), sa = std::sin(line.angle);
            line.x = (float)p.width / 2 - length / 2 * ca - 13.5f * sa;
            line.y = (float)p.height / 2 + length / 2 * sa - 13.5f * ca;
            put_text(cover, 0, kText, line);
            const Plane edge = around(cover, 1.6f, 0.9f);
            for (int y = 0; y < p.height; y++) {
                for (int x = 0; x < p.width; x++) {
                    MEM_B(p.offset(x, y), at(pixels)) = (int8_t)(uint8_t)(cover(x, y) * 255.0f + 0.5f);
                    MEM_B(p.offset(x, y) + 1, at(pixels)) = (int8_t)(uint8_t)(edge(x, y) * 255.0f + 0.5f);
                }
            }
            dump_picture(rdram, p, pixels, "notavailable");
            return;
        }
        draw_sign(p, kSigns[which / 2], cover, down);
        if (which % 2 == 1) {       // the mask around the word
            const Plane mask = around(cover, 2.2f, 2.2f);
            for (int y = 0; y < p.height; y++) {
                for (int x = 0; x < p.width; x++) MEM_B(p.offset(x, y), at(pixels)) = (int8_t)(uint8_t)std::clamp((int)(mask(x, y) * 15.0f + 0.5f), 0, 15);
            }
        } else {
            const Plane rim = around(cover, 1.0f, 1.0f);        // what the picture covers: the word and a black edge
            for (int y = 0; y < p.height; y++) {
                for (int x = 0; x < p.width; x++) {
                    const float a = cover(x, y), edge = a - cover.get(x - 1, y - 1) - (a - cover.get(x + 1, y + 1));
                    const Colour c = painted(kSigns[which / 2].paint, down(x, y), edge);
                    const gpr to = ADD32(at(pixels), p.offset(x, y));
                    MEM_H(0, to) = (int16_t)packed({c.r * a, c.g * a, c.b * a}, rim(x, y) > 0.5f ? 1 : 0);
                }
            }
        }
        dump_picture(rdram, p, pixels, ("word" + std::to_string(which)).c_str());
    }

    // ---- The HUD's and the car page's words -------------------------------------------------------
    // UVTX 9, the tops of "Beetle" above the help page's frame: 16 bits, on black. The page's new title is within the frame.
    // UVTX 42, 45, 46, 1420 and 1008: 8 bits, 4 of brightness and 4 of cover, upside down, the halves of 64 bits swapped in odd rows.
    struct Texture { uint32_t sum; int width, height, row; };
    enum { kLap, kBonus, kWrongWay, kCarValues, kExitSign, kBeetleTops, kTextures };
    constexpr Texture kTexture[kTextures] = {{0x0A208CC7u, 56, 17, 56}, {0x01B46A8Cu, 68, 15, 72}, {0x1AA43F15u, 65, 14, 72},
                                             {0xAA79968Bu, 60, 31, 64}, {0xAD45085Bu, 37, 39, 40}, {0xAD9FC67Eu, 90, 12, 184}};

    void paint_texture(uint8_t* rdram, int which, uint32_t pixels) {
        const Texture& t = kTexture[which];
        if (which == kBeetleTops) {
            for (int b = 0; b < t.row * t.height; b += 2) MEM_H(b, at(pixels)) = 1;
            return;
        }
        Plane light(t.width, t.height), cover(t.width, t.height), text(t.width, t.height);
        const auto texel = [&](int x, int y) {
            const int from_below = t.height - 1 - y;
            return ADD32(at(pixels), from_below * t.row + (x ^ (from_below & 1 ? 4 : 0)));
        };
        for (int y = 0; y < t.height; y++) {
            for (int x = 0; x < t.width; x++) {
                const unsigned v = MEM_BU(0, texel(x, y));
                light(x, y) = (float)(v >> 4) / 15.0f;
                cover(x, y) = (float)(v & 15) / 15.0f;
            }
        }
        // Columns [from, to) become as column `like` is; -1 for nothing at all.
        const auto fill = [&](int from, int to, int like) {
            for (int y = 0; y < t.height; y++) {
                const float l = like < 0 ? 0.0f : light(like, y), c = like < 0 ? 0.0f : cover(like, y);
                for (int x = from; x < to; x++) {
                    light(x, y) = l;
                    cover(x, y) = c;
                }
            }
        };
        // A line of text whose right (or left) edge is at `edge`.
        const auto write = [&](const char* s, float edge, bool right, float top, float cap, float width) {
            Line line = fitted(0, s, cap, width);
            line.x = right ? edge - text_width(0, s) * line.sx : edge;
            line.y = top;
            put_text(text, 0, s, line);
        };
        switch (which) {
            case kLap:
                fill(32, t.width, 28);
                write(text_of("volta", "vuelta"), 55.0f, true, 2.6f, 10.4f, 21.5f);         // the number of laps ends just before it
                break;
            case kBonus:
                fill(0, 36, -1);
                fill(36, 50, 58);
                write(text_of("B\xF4nus", "Bonus"), 1.5f, false, 1.6f, 11.4f, 40.0f);
                break;
            case kWrongWay:
                fill(0, t.width, -1);
                write(text_of("Contram\xE3o", "Contramano"), 1.5f, false, 1.4f, 10.6f, 62.0f);
                break;
            case kCarValues:
                fill(0, t.width, -1);
                write(text_of("Velocidade", "Velocidad"), 58.5f, true, 1.0f, 8.2f, 57.0f);
                write(text_of("Acelera\xE7\xE3o", "Aceleraci\xF3n"), 58.5f, true, 11.0f, 8.2f, 57.0f);
                write(text_of("Controle", "Control"), 58.5f, true, 21.3f, 8.2f, 57.0f);
                break;
            default:        // the sign over an arena's exit: black, with an arrow below that stays
                for (int y = 2; y < 23; y++) {
                    for (int x = 2; x < 35; x++) light(x, y) = 0.0f;
                }
                write(text_of("SA\xCD""DA", "SALIDA"), 2.2f, false, 2.4f, 20.4f, 32.6f);
                break;
        }
        const Plane edge = around(text, 0.9f, 0.9f);
        for (int y = 0; y < t.height; y++) {
            for (int x = 0; x < t.width; x++) {
                const bool sign = which == kExitSign;
                const float a = std::max(cover(x, y), edge(x, y)), l = sign ? std::max(light(x, y), text(x, y)) : light(x, y) * (1 - edge(x, y)) + text(x, y);
                light(x, y) = l;
                cover(x, y) = sign ? cover(x, y) : a;
                MEM_B(0, texel(x, y)) = (int8_t)(uint8_t)(std::clamp((int)(l * 15.0f + 0.5f), 0, 15) << 4 | std::clamp((int)(cover(x, y) * 15.0f + 0.5f), 0, 15));
            }
        }
        if (which != kExitSign) return;
        // Its smaller copies, for the distance: width, height, bytes a row, where.
        struct Level { int w, h, row, offset; };
        int before_w = t.width, before_h = t.height;
        for (const Level& level : {Level{18, 19, 24, 1560}, Level{9, 10, 16, 2040}, Level{4, 5, 8, 2200}, Level{2, 3, 8, 2240}, Level{1, 2, 8, 2264}}) {
            Plane small_light(level.w, level.h), small_cover(level.w, level.h);
            for (int y = 0; y < level.h; y++) {
                for (int x = 0; x < level.w; x++) {
                    float l = 0.0f, c = 0.0f, n = 0.0f;
                    for (int fy = y * before_h / level.h; fy < std::max((y + 1) * before_h / level.h, y * before_h / level.h + 1); fy++) {
                        for (int fx = x * before_w / level.w; fx < std::max((x + 1) * before_w / level.w, x * before_w / level.w + 1); fx++) {
                            l += light.get(fx, fy);
                            c += cover.get(fx, fy);
                            n += 1.0f;
                        }
                    }
                    small_light(x, y) = l / n;
                    small_cover(x, y) = c / n;
                    const int from_below = level.h - 1 - y;
                    MEM_B(level.offset + from_below * level.row + (x ^ (from_below & 1 ? 4 : 0)), at(pixels)) =
                        (int8_t)(uint8_t)(std::clamp((int)(l / n * 15.0f + 0.5f), 0, 15) << 4 | std::clamp((int)(c / n * 15.0f + 0.5f), 0, 15));
                }
            }
            light = std::move(small_light);
            cover = std::move(small_cover);
            before_w = level.w;
            before_h = level.h;
        }
    }

    // ---- The titles -------------------------------------------------------------------------------
    // Drawn at three times the N64's resolution: the gold letters and their glow, by the factors that bar_controller.cpp
    // found for the "1" and "2" of the game's own.
    constexpr int kFine = 3, kTitleHeight = 18;
    constexpr float kTitleSize = 0.67f;                 // of font 6, which makes capitals as high as in the game's titles
    constexpr uint32_t kTitleListSize = 0x780;          // three of them after the picture
    // By the number in the game's table of them (func_selection_00413FC4); the controllers' get a number, 1 to 4.
    constexpr int kControllerTitle = 13;
    constexpr const char* kTitles[kTranslations][16] = {{
        "MENU PRINCIPAL", "PISTAS", "ARENAS", "ADVERS\xC1RIOS", "CARROS", "CARROS", "C\xC2MBIO", "CIRCUITOS", "DIFICULDADE", "RECORDES",
        "TIPO DE CORRIDA", "ADVERS\xC1RIOS", "OP\xC7\xD5""ES", "CONTROLE", nullptr, "SEU NOME"}, {
        "MEN\xDA PRINCIPAL", "PISTAS", "ARENAS", "RIVALES", "AUTOS", "AUTOS", "CAMBIOS", "CIRCUITOS", "DIFICULTAD", "R\xC9""CORDS",
        "TIPO DE CARRERA", "RIVALES", "OPCIONES", "CONTROL", nullptr, "TU NOMBRE"}};
    // bar_menus.cpp's, by PortTitle
    constexpr const char* kPortTitles[kTranslations][3] = {{"CARREGAR JOGO", "MAIS OP\xC7\xD5""ES", "ATUALIZA\xC7\xC3O"},
                                                           {"CARGAR PARTIDA", "M\xC1S OPCIONES", "ACTUALIZACI\xD3N"}};
    constexpr const char* kGyroTitle = "GYRO";                                          // in every language

    struct Title { int width = 0; std::vector<uint32_t> pixels; };      // two pixels in each, as in the game's memory

    Title make_title(const std::string& text) {
        constexpr float kGlow[4][3] = {{0.444f, 0.594f, 0.398f}, {0.418f, 0.312f, -0.076f}, {-0.307f, -0.297f, 0.047f}, {0.492f, 0.223f, 0.001f}};
        constexpr int kLeft = 5, kTop = 4;
        Title title;
        const int width = ((int)std::ceil(text_width(6, text) * kTitleSize) + 2 * kLeft + 3) & ~3;
        const int w = width * kFine, h = kTitleHeight * kFine;
        if (kTitlePixels + (uint32_t)(w * h * 2) > kTitleEnd - 3 * kTitleListSize) return title;
        Plane cover(w, h);
        put_text(cover, 6, text, {kLeft * kFine, kTop * kFine, kFine * kTitleSize, kFine * kTitleSize});
        const Plane near = blurred(cover, 1.2f * kFine), far = blurred(cover, 1.4f * kFine);
        title.width = width;
        title.pixels.resize((size_t)(w * h / 2));
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const float parts[4] = {cover(x, y), near(x, y), far(x, y), std::min(far(x, y) * 7.0f, 1.0f)};
                float c[3] = {};
                for (int i = 0; i < 3; i++) {
                    for (int p = 0; p < 4; p++) c[i] += parts[p] * kGlow[p][i];
                }
                const int i = y * w + x;
                title.pixels[(size_t)(i / 2)] |= (uint32_t)packed({c[0], c[1], c[2]}, 1) << (i % 2 == 0 ? 16 : 0);
            }
        }
        return title;
    }

    // One takes 17 to 37 ms on a PC and many times that on the Switch. Drawn when its page opened, it stopped the game and
    // its sound at every page of the menus. So another thread draws them all as soon as the game starts. One that is not
    // there yet is the next it draws, and the page is without a title until then.
    class Titles {
    public:
        ~Titles() {
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                wanted_.clear();
            }
            if (thread_.joinable()) thread_.join();
        }
        // Null while there is none. They stay where they are once made.
        const Title* find(const std::string& text) {
            const std::lock_guard<std::mutex> lock(mutex_);
            const auto found = made_.find(text);
            if (found != made_.end()) return &found->second;
            if (text != drawing_ && (wanted_.empty() || wanted_.front() != text)) {
                wanted_.push_front(text);
                start();
            }
            return nullptr;
        }
        void prepare(int translation) {
            const std::lock_guard<std::mutex> lock(mutex_);
            bool& before = asked_[translation];
            if (before) return;
            before = true;
            wanted_.push_back(kGyroTitle);
            if (translation != 0) {
                const auto& titles = kTitles[translation - 1];
                for (int i = 0; i < 16; i++) {
                    if (titles[i] == nullptr) continue;
                    if (i != kControllerTitle) wanted_.push_back(titles[i]);
                    else for (int player = 1; player <= 4; player++) wanted_.push_back(std::string(titles[i]) + " " + std::to_string(player));
                }
                for (const char* const title : kPortTitles[translation - 1]) wanted_.push_back(title);
            }
            start();
        }

    private:
        void start() {      // with the lock
            if (running_) return;
            if (thread_.joinable()) thread_.join();         // it has left its loop
            running_ = true;
            thread_ = std::thread([this] { work(); });
        }
        void work() {
            for (;;) {
                {
                    const std::lock_guard<std::mutex> lock(mutex_);
                    while (!wanted_.empty() && made_.count(wanted_.front()) != 0) wanted_.pop_front();
                    if (wanted_.empty()) {
                        running_ = false;
                        return;
                    }
                    drawing_ = wanted_.front();
                    wanted_.pop_front();
                }
                Title title = make_title(drawing_);
                const std::lock_guard<std::mutex> lock(mutex_);
                made_.emplace(drawing_, std::move(title));
                drawing_.clear();
            }
        }

        std::mutex mutex_;
        std::unordered_map<std::string, Title> made_;
        std::deque<std::string> wanted_;
        std::string drawing_;
        std::thread thread_;
        bool running_ = false, asked_[kTranslations + 1] = {};
    };
    Titles g_titles;

    // The one in the game's memory.
    struct Shown { std::string text; int width = 0; uint32_t sum = 0; };
    Shown g_title;

    uint32_t title_sum(uint8_t* rdram) {        // a few of its pixels: whether they are still there
        uint32_t h = 2166136261u;
        for (int i = 0; i < 64; i++) h = (h ^ (uint32_t)MEM_W(((g_title.width * kFine * kTitleHeight * kFine * 2 / 64) * i) & ~3, at(kTitlePixels))) * 16777619u;
        return h;
    }

    // False while it is not there to be shown.
    bool put_title(uint8_t* rdram, const std::string& text) {
        const Title* const title = g_titles.find(text);
        if (title == nullptr || title->width == 0) return false;
        for (size_t i = 0; i < title->pixels.size(); i++) MEM_W((int)(i * 4), at(kTitlePixels)) = (int32_t)title->pixels[i];
        g_title.text = text;
        g_title.width = title->width;
        g_title.sum = title_sum(rdram);
        return true;
    }

    void draw_title(uint8_t* rdram, recomp_context* ctx, const std::string& text) {
        if ((g_title.text != text || title_sum(rdram) != g_title.sum) && !put_title(rdram, text)) return;
        constexpr int kLeft = 0x2B, kBottom = 0xCE;         // where the game has them; y from the bottom of the screen
        const uint32_t w = (uint32_t)(g_title.width * kFine), h = kTitleHeight * kFine;
        const uint32_t left = kLeft, top = 240 - (kBottom + kTitleHeight - 1);
        static uint32_t turn = 0;                           // three lists in turn: the graphics may still be reading the last
        constexpr uint32_t kListSize = kTitleListSize;
        const uint32_t list = (uint32_t)kTitleEnd - (1 + ++turn % 3) * kListSize;
        gpr to = at(list);
        const auto put = [&](uint32_t a, uint32_t b) {
            MEM_W(0, to) = (int32_t)a;
            MEM_W(4, to) = (int32_t)b;
            to = ADD32(to, 8);
        };
        put(0xE7000000, 0);
        put(0xE3000A01, 0x00000000);                        // one cycle
        put(0xE2001E01, 0x00000000);                        // no alpha compare
        put(0xE200001C, 0x00504240);                        // G_RM_XLU_SURF
        put(0xE3000C00, 0x00000000);                        // no perspective
        put(0xE3001001, 0x00000000);                        // no palette
        put(0xE3000F00, 0x00000000);
        put(0xE3000D01, 0x00000000);
        put(0xE3001201, 0x00002000);                        // bilinear
        put(0xD7000002, 0xFFFFFFFF);                        // tile 0
        put(0xFCFFFFFF, 0xFFFCF279);                        // the texture as it is
        const uint32_t line = w * 2 / 8;
        for (uint32_t row = 0; row < h; row += kFine) {
            const uint32_t last = std::min(row + kFine, h - 1), y0 = top + row / kFine;
            put(0xFD100000 | (w - 1), kTitlePixels & 0x7FFFFF);
            put(0xF5100000 | line << 9, 0x07080200);
            put(0xE6000000, 0);
            put(0xF4000000 | row << 2, 0x07000000 | (w - 1) << 14 | last << 2);
            put(0xE7000000, 0);
            put(0xF5100000 | line << 9, 0x00080200);
            put(0xF2000000 | row << 2, (w - 1) << 14 | last << 2);
            put(0xE4000000 | (left + (uint32_t)g_title.width) << 14 | (y0 + 1) << 2, left << 14 | y0 << 2);
            put(0xE1000000, row << 5);
            put(0xF1000000, (uint32_t)kFine << 26 | (uint32_t)kFine << 10);
        }
        put(0xE7000000, 0);
        put(0xDF000000, 0);
        static_assert((13 + 10 * kTitleHeight) * 8 <= kListSize);
        const auto exported = [&](uint32_t pointer, int offset, auto... args) {
            call(rdram, ctx, LOOKUP_FUNC(MEM_W(offset, (gpr)MEM_W(0, at(pointer)))), args...);
        };
        exported(kGfxState, 0x50);
        exported(kGfxState, 0xC, 0x800000);
        exported(kGfxState, 0x10, (int32_t)0xBE7C0000u);
        exported(kGfxMgr, 0xC, (int32_t)(list & 0x7FFFFF));
        exported(kGfxState, 0x58);
        exported(kGfxState, 0x54);
    }

    // ---- The help before a Beetle Battle ----------------------------------------------------------
    using bar::pad_picture::BattleParts;
    constexpr int kBattleW = bar::pad_picture::kBattleWidth, kBattleH = bar::pad_picture::kBattleHeight;
    struct Box { int x, y, w, h; };

    // Takes away what is in the boxes: from their edges inwards. The picture is a blurred photograph there.
    void take_away(std::vector<Colour>& img, const std::vector<Box>& boxes) {
        for (const Box& b : boxes) {
            const int x0 = std::max(b.x, 1), x1 = std::min(b.x + b.w, kBattleW - 1), y0 = std::max(b.y, 0), y1 = std::min(b.y + b.h, kBattleH - 1);
            for (int y = y0; y < y1; y++) {
                for (int x = x0; x < x1; x++) {
                    img[(size_t)(y * kBattleW + x)] = mixed(img[(size_t)(y * kBattleW + x0 - 1)], img[(size_t)(y * kBattleW + x1)], (float)(x - x0 + 1) / (float)(x1 - x0 + 1));
                }
            }
            for (int pass = 0; pass < 250; pass++) {
                bar_breathe();
                for (int y = y0; y < y1; y++) {
                    for (int x = x0; x < x1; x++) {
                        const size_t i = (size_t)(y * kBattleW + x);
                        const Colour &l = img[i - 1], &r = img[i + 1], &u = y > 0 ? img[i - kBattleW] : img[i + kBattleW], &d = img[i + kBattleW];
                        img[i] = {(l.r + r.r + u.r + d.r) / 4, (l.g + r.g + u.g + d.g) / 4, (l.b + r.b + u.b + d.b) / 4};
                    }
                }
            }
        }
    }
}

// bar_controller.cpp, for the words that go with the buttons: "reverse", "gas", "brake" and "weapon", in the middle of the places
// the picture has them.
void bar::portuguese::battle_words(std::vector<float>& white, const BattleParts::Word* words) {
    const char* const kText[4] = {text_of("r\xE9", "atr\xE1s"), "acelerar", text_of("frear", "frenar"), "arma"};
    Plane cover(kBattleW, kBattleH);
    for (int i = 0; i < 4; i++) {
        Line line = fitted(0, kText[i], 8.0f, 60.0f);
        const float wide = text_width(0, kText[i]) * line.sx, middle = (float)words[i].to_x + (float)words[i].w / 2;
        line.x = std::min(middle - wide / 2, (float)kBattleW - 3.0f - wide);
        line.y = (float)words[i].to_y + 0.5f;
        put_text(cover, 0, kText[i], line);
    }
    white = cover.v;
}

void bar::portuguese::battle(std::vector<uint16_t>& pixels, bool own_buttons) {
    std::vector<Colour> img(pixels.size());
    for (size_t i = 0; i < img.size(); i++) img[i] = unpacked(pixels[i]);
    std::vector<Box> boxes = {{95, 0, 137, 36},                                             // Beetle Battle
                              {98, 36, 128, 13}, {98, 49, 19, 15}, {133, 49, 75, 16}};      // The goal is ...
    constexpr int kLabelY[7] = {10, 32, 54, 77, 99, 120, 143};
    for (const int y : kLabelY) boxes.push_back({39, y, 68, 15});
    constexpr BattleParts::Word kGameWordsAt[4] = {{118, 147, 37, 9, 118, 146}, {217, 97, 21, 12, 214, 97}, {106, 74, 30, 11, 106, 74}, {192, 70, 45, 10, 192, 70}};
    if (!own_buttons) {
        for (const auto& w : kGameWordsAt) boxes.push_back({w.x, w.y, w.w, w.h});
    }
    take_away(img, boxes);

    const auto shadow = [&](const Plane& cover, float strength) {
        const Plane dark = blurred(cover, 1.1f);
        for (int y = 1; y < kBattleH; y++) {
            for (int x = 1; x < kBattleW; x++) {
                Colour& p = img[(size_t)(y * kBattleW + x)];
                p = mixed(p, {0, 0, 0}, std::min(dark(x - 1, y - 1) * strength, 0.85f));
            }
        }
    };
    const auto lay = [&](const Plane& cover, const Plane* down, Paint paint, bool bevel) {
        for (int y = 0; y < kBattleH; y++) {
            for (int x = 0; x < kBattleW; x++) {
                const float a = cover(x, y);
                if (a <= 0.0f) continue;
                const float edge = bevel ? cover.get(x + 1, y + 1) - cover.get(x - 1, y - 1) : 0.0f;
                const Colour c = down != nullptr ? painted(paint, (*down)(x, y), edge) : Colour{1, 1, 1};
                img[(size_t)(y * kBattleW + x)] = mixed(img[(size_t)(y * kBattleW + x)], c, a);
            }
        }
    };

    Plane title(kBattleW, kBattleH), title_down(kBattleW, kBattleH);
    const char *const one = text_of("Batalha", "Batalla"), *const two = text_of("de Fuscas", "Beetle");
    Line first = fitted(0, one, 15.5f, 90.0f), second = fitted(0, two, 15.5f, 106.0f);
    first.x = 100.0f;
    first.y = 0.5f;
    second.x = 124.0f;
    second.y = 17.0f;
    first.sway = second.sway = 0.04f;
    put_text(title, 0, one, first, &title_down);
    put_text(title, 0, two, second, &title_down);
    shadow(title, 1.5f);
    lay(title, &title_down, kFire, true);

    const char* const kLabels[7] = {"minas", text_of("surpresa", "sorpresa"), text_of("foguetes", "cohetes"), text_of("ladr\xE3o", "ladr\xF3n"),
                                    text_of("reparo", "salud"), "veneno", text_of("invencibilidade", "invencibilidad")};
    Plane labels(kBattleW, kBattleH), labels_down(kBattleW, kBattleH);
    for (int i = 0; i < 7; i++) {
        Line line = fitted(0, kLabels[i], 9.0f, 63.0f);
        line.x = 41.0f;
        line.y = (float)kLabelY[i] + 1.8f;
        put_text(labels, 0, kLabels[i], line, &labels_down);
    }
    shadow(labels, 1.5f);
    lay(labels, &labels_down, kFire, false);

    Plane goal(kBattleW, kBattleH);
    const auto say = [&](const char* s, float x, float y, float width) {
        Line line = fitted(0, s, 9.0f, width);
        line.x = x;
        line.y = y;
        put_text(goal, 0, s, line);
    };
    say(text_of("Pegue todas as", "Recoge las"), 101.0f, 38.0f, 122.0f);
    say("seis", 101.0f, 52.5f, 18.0f);
    say(text_of("e v\xE1 at\xE9 a", "y ve a la"), 136.0f, 52.5f, 69.0f);
    if (!own_buttons) {
        std::vector<float> words;
        battle_words(words, kGameWordsAt);
        for (size_t i = 0; i < words.size(); i++) goal.v[i] = std::max(goal.v[i], words[i]);
    }
    shadow(goal, 1.8f);
    lay(goal, nullptr, kFire, false);

    // The sign, as it is over the arena's exit.
    for (int y = 52; y < 65; y++) {
        for (int x = 211; x < 232; x++) img[(size_t)(y * kBattleW + x)] = {0, 0, 0};
    }
    Plane sign(kBattleW, kBattleH);
    Line line = fitted(0, text_of("SA\xCD""DA", "SALIDA"), 12.0f, 20.5f);
    line.x = 211.3f;
    line.y = 52.3f;
    put_text(sign, 0, text_of("SA\xCD""DA", "SALIDA"), line);
    lay(sign, nullptr, kFire, false);

    for (size_t i = 0; i < pixels.size(); i++) {
        const uint16_t v = packed(img[i], pixels[i] & 1);
        if (v != pixels[i]) pixels[i] = v;
    }
}

// bar_text.cpp, to compare them: the words one after the other. 0 after the last.
extern "C" int bar_translated(int index, const char** english, const char** portuguese, const char** spanish) {
    constexpr int kGame = (int)(sizeof(kGameWords) / sizeof(kGameWords[0])), kPort = (int)(sizeof(kPortWords) / sizeof(kPortWords[0]));
    if (index >= kGame + kPort) return 0;
    const Words& w = index < kGame ? kGameWords[index] : kPortWords[index - kGame];
    *english = w.english;
    *portuguese = w.portuguese;
    *spanish = w.spanish;
    return 1;
}

bool bar::portuguese::chosen(uint8_t* rdram) { return on(rdram); }
bool bar::portuguese::spanish(uint8_t* rdram) { return translation(rdram) == 2; }

// The game keeps German and French nowhere and starts in English: settings.ini has the last language that was chosen (bar_menus.cpp).
// It gets it before its first frame, and again whenever its menus are loaded, because a save state brings the language it was made in.
void bar::portuguese::put_language(uint8_t* rdram) {
    MEM_W(0, at(kLanguage)) = std::clamp(bar_nx_option(kGameLanguageOption), 0, 2);
}

// Between two of the game's frames.
extern "C" void bar_menus_frame(uint8_t* rdram);         // bar_menus.cpp
extern "C" void bar_language_frame(uint8_t* rdram) {
    static bool started = false;
    if (!started) {
        started = true;
        bar::portuguese::put_language(rdram);
        if (MEM_W(0, at(kLanguage)) != 0 || on(rdram)) MEM_B(0x179, at(kLanguage - 0x174)) = 0;     // kilometres, as after choosing it
    }
    bar_menus_frame(rdram);
}

// The title of a page of the menus.
bool bar::portuguese::title(uint8_t* rdram, recomp_context* ctx, PortTitle port) {
    const int t = translation(rdram);
    if (t == 0) return false;
    g_titles.prepare(t);
    std::string name = port != kNoPortTitle ? kPortTitles[t - 1][port] : "";
    if (port == kNoPortTitle) {
        const int page = MEM_W(0, at(sel(kPageTitle)));
        if (page < 0 || page >= 16 || kTitles[t - 1][page] == nullptr) return false;
        name = kTitles[t - 1][page];
        if (page == kControllerTitle) name += " " + std::to_string(MEM_H(0, at(sel(0x20DF0))) + 1);      // the player whose controller it is
    }
    return bar::portuguese::draw_title(rdram, ctx, name.c_str());
}

bool bar::portuguese::draw_title(uint8_t* rdram, recomp_context* ctx, const char* text) {
    if (text_width(6, text) <= 0.0f || character(6, 'A').width <= 0) return false;
    ::draw_title(rdram, ctx, std::string(text));
    return true;
}

// _uvFontStrWidth(font, string) and uvFontPrintStr(x, y, string), first thing: the string to use instead.
extern "C" uint32_t bar_font_text(uint8_t* rdram, uint32_t text, uint32_t font) {
    if (text < 0x80000000u || font < 0x80000000u) return text;
    const std::string english = read_string(rdram, text);
    std::string out;
    bool changed = false;
    if (on(rdram)) {
        const uint32_t cars = (uint32_t)section_addresses[kCarAnim];
        const From from = text >= kPortStrings && text < kPortStringsEnd ? From::Port : text >= cars && text < cars + 0x7330 ? From::Colours : From::Game;
        if (english == "English" && text == (uint32_t)MEM_W(0, at(sel(kLanguageNames)))) {
            out = text_of("Portugu\xEAs", "Espa\xF1ol");       // the value in Options
            changed = true;
        } else {
            // The drivers in a race's results are colours, put together in the same buffers as the names in the records, where
            // a player may be called so: the heading tells them apart.
            static bool drivers = false;
            if (english == "Race Results" || english == "Circuit Standings" || english == "Player Results" || english == "Driver") drivers = true;
            else if (english == "New Record" || english == "Enter Your Name" || english == "Track") drivers = false;
            changed = translate(english, from, out) || (drivers && from == From::Game && translate(english, From::Colours, out));
        }
    }
    if (!changed) out = english;
    // A font of an old save state does not have the accents.
    const uint32_t characters = (uint32_t)MEM_W(0, at(font));
    for (size_t i = 0; i < out.size();) {
        char& c = out[i++];
        if ((unsigned char)c < 0x80 || has_code(rdram, characters, (unsigned char)c)) continue;
        changed = true;
        if ((unsigned char)c == 0xBF || (unsigned char)c == 0xA1) out.erase(--i, 1);        // better none than one that is not upside down
        else c = bar::accents::plain((unsigned char)c);
    }
    if (!changed) return text;
    if (out.size() > kPrinted) out.resize(kPrinted);
    for (size_t i = 0; i <= out.size(); i++) MEM_B((int)i, at(kScratch)) = i < out.size() ? out[i] : '\0';
    return kScratch;
}

// func_uvfontld_rom_00400050 as it returns, with the font it has just read: { characters, s32 images, u8 format, size, glyphs,
// images[] }. The texts' fonts get the letters with accents, in pages like their own, from the game's memory, where
// func_uvfontld_rom_00400324 frees them with the rest.
//
// Every page of the menus loads its fonts again, and the letters are 3.5 ms of work on a PC: they are kept.
extern "C" void bar_font_loaded(uint8_t* rdram, recomp_context* ctx) {
    g_titles.prepare(std::clamp(bar_nx_option(kTranslationOption), 0, kTranslations));
    const uint32_t font = (uint32_t)ctx->r2;
    enum { kCharacters = 0, kImages = 4, kSize = 9, kGlyphs = 0xC, kImage = 0x10, kMostImages = 40, kEntry = 16 };
    constexpr int kRow = 152, kPageBytes = 4096, kPageRows = kPageBytes / kRow;     // texture memory's size
    if (font == 0 || MEM_BU(kSize, at(font)) != 1) return;
    const std::string characters = read_string(rdram, (uint32_t)MEM_W(kCharacters, at(font)));
    const bool capitals_only = characters.find('x') == std::string::npos;
    if (characters.compare(0, 3, "ABC") != 0 && characters.compare(0, 1, "!") != 0) return;
    if (capitals_only && characters.size() != 61) return;       // of those, only the one of the small headings writes words

    struct GameFont : bar::accents::Font {
        uint8_t* rdram;
        const std::string& characters;
        uint32_t glyphs;
        GameFont(uint8_t* r, const std::string& c, uint32_t g) : rdram(r), characters(c), glyphs(g) {}
        bar::accents::Glyph glyph(unsigned char code) const override {
            const size_t i = characters.find((char)code);
            if (i == std::string::npos) return {};
            const gpr e = at(glyphs + (uint32_t)i * kEntry);
            const int row = MEM_H(2, e), s = MEM_H(4, e), t = MEM_H(6, e);
            const uint32_t image = (uint32_t)MEM_W(8, e);
            bar::accents::Glyph g{MEM_H(0, e), MEM_H(12, e), {}};
            for (int y = 0; y < g.height; y++) {
                for (int x = 0; x < g.width; x++) g.cover.push_back((float)(MEM_BU((t + y) * row + s + x, at(image)) & 15) / 15.0f);
            }
            return g;
        }
    };
    const uint32_t old_glyphs = (uint32_t)MEM_W(kGlyphs, at(font)), old_characters = (uint32_t)MEM_W(kCharacters, at(font));
    const bool shadows = characters.size() == 82;       // font 2: font 0, blurred
    struct Kept { std::string characters, glyphs; std::vector<bar::accents::Letter> letters; };
    static std::vector<Kept> kept;
    const GameFont game(rdram, characters, old_glyphs);
    std::string glyphs;                                 // what they are made from
    for (const char c : std::string("HxACEIOUaceiouNn?!")) {
        const bar::accents::Glyph g = game.glyph((unsigned char)c);
        glyphs += (char)g.width;
        glyphs += (char)g.height;
        for (const float cover : g.cover) glyphs += (char)(cover * 15.0f + 0.5f);
    }
    auto known = std::find_if(kept.begin(), kept.end(), [&](const Kept& k) { return k.characters == characters && k.glyphs == glyphs; });
    if (known == kept.end()) {
        kept.push_back({characters, glyphs, bar::accents::letters(game, shadows, bar_breathe)});
        known = kept.end() - 1;
    }
    const std::vector<bar::accents::Letter>& letters = known->letters;
    if (letters.empty() || characters.size() + letters.size() > 0x7E) return;

    // Where each goes: shelves, left to right.
    struct Place { int page, x, y; };
    std::vector<Place> places;
    int page = 0, x = 0, y = 0, shelf = 0;
    bool spanish = false;
    for (const auto& l : letters) {
        if (l.spanish && !spanish) {        // pages of their own (bar_accents.cpp)
            spanish = true;
            page++;
            x = y = shelf = 0;
        }
        if (x + l.glyph.width > kRow) {
            x = 0;
            y += shelf + 1;
            shelf = 0;
        }
        if (y + l.glyph.height > kPageRows) {
            page++;
            x = y = shelf = 0;
        }
        places.push_back({page, x, y});
        x += l.glyph.width + 1;
        shelf = std::max(shelf, l.glyph.height);
    }
    const int images = MEM_W(kImages, at(font)), pages = page + 1, count = (int)characters.size(), all = count + (int)letters.size();
    if (images + pages > kMostImages) return;

    const uint32_t new_characters = (uint32_t)call(rdram, ctx, _uvMemAllocAlign8, all + 1);
    const uint32_t new_glyphs = (uint32_t)call(rdram, ctx, _uvMemAllocAlign8, all * kEntry);
    std::vector<uint32_t> made;
    for (int i = 0; i < pages; i++) made.push_back((uint32_t)call(rdram, ctx, _uvMemAllocAlign8, kPageBytes));
    if (new_characters == 0 || new_glyphs == 0 || std::find(made.begin(), made.end(), 0u) != made.end()) {
        std::fprintf(stderr, "[bar] portuguese: no memory for the letters with accents\n");
        made.push_back(new_characters);
        made.push_back(new_glyphs);
        for (const uint32_t block : made) {
            if (block != 0) call(rdram, ctx, _uvMemFree, block);
        }
        return;
    }
    for (int i = 0; i < pages; i++) {
        for (int b = 0; b < kPageBytes; b += 4) MEM_W(b, at(made[(size_t)i])) = 0;
        MEM_W(kImage + (images + i) * 4, at(font)) = (int32_t)made[(size_t)i];
    }
    for (int i = 0; i < count; i++) {
        MEM_B(i, at(new_characters)) = characters[(size_t)i];
        for (int b = 0; b < kEntry; b += 4) MEM_W(i * kEntry + b, at(new_glyphs)) = MEM_W(i * kEntry + b, at(old_glyphs));
    }
    std::string layout = std::to_string(kRow) + " " + std::to_string(kPageRows) + "\n";
    for (size_t i = 0; i < letters.size(); i++) {
        const auto& g = letters[i].glyph;
        const Place& p = places[i];
        MEM_B(count + (int)i, at(new_characters)) = (int8_t)letters[i].code;
        const gpr e = at(new_glyphs + (uint32_t)(count + (int)i) * kEntry);
        MEM_H(0, e) = (int16_t)g.width;
        MEM_H(2, e) = kRow;
        MEM_H(4, e) = (int16_t)p.x;
        MEM_H(6, e) = (int16_t)p.y;
        MEM_W(8, e) = (int32_t)made[(size_t)p.page];
        MEM_H(12, e) = (int16_t)g.height;
        MEM_H(14, e) = MEM_H(14, at(old_glyphs));
        for (int gy = 0; gy < g.height; gy++) {
            for (int gx = 0; gx < g.width; gx++) {
                const int a = std::clamp((int)(g.at(gx, gy) * 15.0f + 0.5f), 0, 15);
                MEM_B((p.y + gy) * kRow + p.x + gx, at(made[(size_t)p.page])) = (int8_t)(uint8_t)(a != 0 ? 0xF0 | a : 0);
            }
        }
        layout += std::to_string(letters[i].code) + " " + std::to_string(p.page) + " " + std::to_string(p.x) + " " + std::to_string(p.y) + " " +
                  std::to_string(g.width) + " " + std::to_string(g.height) + "\n";
    }
    MEM_B(all, at(new_characters)) = 0;
    MEM_W(kCharacters, at(font)) = (int32_t)new_characters;
    MEM_W(kGlyphs, at(font)) = (int32_t)new_glyphs;
    MEM_W(kImages, at(font)) = images + pages;
    call(rdram, ctx, _uvMemFree, old_characters);
    call(rdram, ctx, _uvMemFree, old_glyphs);

    if (std::getenv("BAR_DUMP_PICTURES") != nullptr) {
        const std::string name = "accents_" + std::to_string(count) + "_" + std::to_string((unsigned char)characters[0]) + "_" + std::to_string(MEM_H(12, at(new_glyphs)));
        for (int i = 0; i < pages; i++) {
            std::vector<uint8_t> raw(kPageBytes);
            for (int b = 0; b < kPageBytes; b++) raw[(size_t)b] = (uint8_t)MEM_BU(b, at(made[(size_t)i]));
            dump(name + "_" + std::to_string(i) + ".ia8", raw);
        }
        dump(name + ".txt", std::vector<uint8_t>(layout.begin(), layout.end()));
    }
}

// bar_controller.cpp has these two hooks: a UVTX and a UVBT, just loaded.
void bar::portuguese::texture_loaded(uint8_t* rdram, uint32_t texture) {
    if (texture == 0 || !on(rdram)) return;
    const gpr t = at(texture);
    for (int i = 0; i < kTextures; i++) {
        const Texture& w = kTexture[i];
        if (MEM_H(0x1C, t) != w.width || MEM_H(0x1E, t) != w.height) continue;
        const uint32_t pixels = (uint32_t)MEM_W(0xC, t);
        if (bytes_sum(rdram, pixels, w.row * w.height) == w.sum) paint_texture(rdram, i, pixels);
    }
}

void bar::portuguese::picture_loaded(uint8_t* rdram, uint32_t picture) {
    if (picture == 0 || !on(rdram)) return;
    const gpr p = at(picture);
    for (int i = 0; i < kPictures; i++) {
        const Picture& w = kPicture[i];
        if (MEM_H(0x4, p) != w.bits || MEM_H(0x8, p) != w.height || MEM_H(0xA, p) != w.tile_w) continue;
        const uint32_t pixels = (uint32_t)MEM_W(0x10, p);
        if (bytes_sum(rdram, pixels, w.row * w.height * w.bits / 8) == w.sum) {
            paint_picture(rdram, i, pixels);
            return;
        }
    }
}

#else

extern "C" uint32_t bar_font_text(uint8_t*, uint32_t text, uint32_t) { return text; }
extern "C" void bar_font_loaded(uint8_t*, recomp_context*) {}
extern "C" void bar_language_frame(uint8_t*) {}

#endif
