// bar_accents.cpp - the letters with accents that Portuguese and Spanish need, made from the game's own fonts.
//
// The fonts have some of them, for German and French, under codes of their own and not the same ones in every font. Here
// every font gets the same set under its Latin-1 codes. A letter is the font's own; the accent over it is drawn with a
// pen as thick as the font's strokes ask for. The glyphs of a font all hang from the same line, and only in two of them
// is there room above the capitals: in the others a capital with an accent is made less tall, as in many signs.
#include "bar_accents.h"

#include <algorithm>
#include <cmath>

namespace {
    using bar::accents::Font;
    using bar::accents::Glyph;

    enum Mark { kAcute, kGrave, kCircumflex, kTilde, kCedilla, kSmall, kTurned };
    struct Recipe { unsigned char code; char base; Mark mark; };
    constexpr Recipe kRecipes[] = {
        {0xC1, 'A', kAcute}, {0xC0, 'A', kGrave}, {0xC2, 'A', kCircumflex}, {0xC3, 'A', kTilde}, {0xC7, 'C', kCedilla},
        {0xC9, 'E', kAcute}, {0xCA, 'E', kCircumflex}, {0xCD, 'I', kAcute}, {0xD3, 'O', kAcute}, {0xD4, 'O', kCircumflex},
        {0xD5, 'O', kTilde}, {0xDA, 'U', kAcute},
        {0xE1, 'a', kAcute}, {0xE0, 'a', kGrave}, {0xE2, 'a', kCircumflex}, {0xE3, 'a', kTilde}, {0xE7, 'c', kCedilla},
        {0xE9, 'e', kAcute}, {0xEA, 'e', kCircumflex}, {0xED, 'i', kAcute}, {0xF3, 'o', kAcute}, {0xF4, 'o', kCircumflex},
        {0xF5, 'o', kTilde}, {0xFA, 'u', kAcute}, {0xBA, 'o', kSmall}, {0xAA, 'a', kSmall},
        // Spanish has the rest from Portuguese. These come last: the pages of the others stay as they are, and with them their HD textures.
        {0xD1, 'N', kTilde}, {0xF1, 'n', kTilde}, {0xBF, '?', kTurned}, {0xA1, '!', kTurned}};
    constexpr unsigned char kFirstSpanish = 0xD1;

    // The first and last row with ink; false for none.
    bool rows(const Glyph& g, float ink, int& top, int& bottom) {
        top = -1;
        for (int y = 0; y < g.height; y++) {
            for (int x = 0; x < g.width; x++) {
                if (g.at(x, y) < ink) continue;
                if (top < 0) top = y;
                bottom = y;
            }
        }
        return top >= 0;
    }

    // The glyph's rows [top, bottom] on the rows [to, to + size) of a picture of `height` rows, and as wide as `width`.
    Glyph scaled(const Glyph& g, int top, int bottom, float to, float size, int height, int width) {
        Glyph out{width, height, std::vector<float>((size_t)(width * height), 0.0f)};
        constexpr int kSteps = 8;
        const float rows_per = (float)(bottom - top + 1) / size, columns_per = (float)g.width / (float)width;
        const auto sample = [&](float x, float y) {      // bilinear, between the texels' middles
            const int x0 = (int)std::floor(x - 0.5f), y0 = (int)std::floor(y - 0.5f);
            const float fx = x - 0.5f - (float)x0, fy = y - 0.5f - (float)y0;
            return (g.at(x0, y0) * (1 - fx) + g.at(x0 + 1, y0) * fx) * (1 - fy) + (g.at(x0, y0 + 1) * (1 - fx) + g.at(x0 + 1, y0 + 1) * fx) * fy;
        };
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                float sum = 0.0f;
                for (int s = 0; s < kSteps; s++) {
                    const float from = ((float)y + ((float)s + 0.5f) / kSteps - to) * rows_per;
                    if (from < 0.0f || from > (float)(bottom - top + 1)) continue;
                    sum += sample(((float)x + 0.5f) * columns_per, std::clamp((float)top + from, (float)top + 0.5f, (float)bottom + 0.5f));
                }
                out.cover[(size_t)(y * width + x)] = sum / kSteps;
            }
        }
        return out;
    }

    float to_segment(float px, float py, float x0, float y0, float x1, float y1) {
        const float dx = x1 - x0, dy = y1 - y0, length = dx * dx + dy * dy;
        const float t = length > 0 ? std::clamp(((px - x0) * dx + (py - y0) * dy) / length, 0.0f, 1.0f) : 0.0f;
        return std::hypot(px - x0 - t * dx, py - y0 - t * dy);
    }

    // Draws a mark between the rows `top` and `bottom`, its middle at `x`, with a pen `pen` thick.
    void draw(Glyph& g, Mark mark, float x, float top, float bottom, float pen, bool soft) {
        const float high = bottom - top, half = pen / 2;
        const float y0 = top + half, y1 = bottom - half;
        const auto distance = [&](float px, float py) {     // outside the stroke > 0
            switch (mark) {
                case kAcute: return to_segment(px, py, x - high * 0.22f, y1, x + high * 0.38f, y0) - half;
                case kGrave: return to_segment(px, py, x + high * 0.22f, y1, x - high * 0.38f, y0) - half;
                case kCircumflex: {
                    const float wide = std::max(high * 0.85f, pen * 1.3f);
                    return std::min(to_segment(px, py, x - wide, y1, x, y0), to_segment(px, py, x + wide, y1, x, y0)) - half * 0.9f;
                }
                case kTilde: {
                    const float wide = std::max(high * 1.25f, pen * 1.9f), wave = std::max((y1 - y0) / 2, 0.35f), middle = (y0 + y1) / 2;
                    float best = 1e9f, before_x = 0, before_y = 0;
                    for (int i = 0; i <= 12; i++) {
                        const float t = (float)i / 6.0f - 1.0f, qx = x + t * wide, qy = middle + std::sin(t * 3.14159f * 0.95f) * wave;
                        if (i > 0) best = std::min(best, to_segment(px, py, before_x, before_y, qx, qy));
                        before_x = qx;
                        before_y = qy;
                    }
                    return best - half * 0.9f;
                }
                default: {      // cedilla: down from the letter and round to the left
                    const float low = bottom - half, right = x + high * 0.35f;
                    return std::min({to_segment(px, py, x, top, x - high * 0.05f, top + high * 0.3f),
                                     to_segment(px, py, x, top + high * 0.3f, right, (top + low) / 2 + high * 0.1f),
                                     to_segment(px, py, right, (top + low) / 2 + high * 0.1f, x, low), to_segment(px, py, x, low, x - high * 0.45f, low - high * 0.05f)}) - half * 0.85f;
                }
            }
        };
        constexpr int kSteps = 6;
        for (int gy = 0; gy < g.height; gy++) {
            for (int gx = 0; gx < g.width; gx++) {
                float ink = 0.0f;
                if (soft) {     // the shadows: darkest inside, gone two and a half texels out
                    const float d = distance((float)gx + 0.5f, (float)gy + 0.5f);
                    ink = 0.85f * std::clamp(1.0f - (d + 0.7f) / 2.6f, 0.0f, 1.0f);
                } else {
                    for (int s = 0; s < kSteps * kSteps; s++) {
                        const float px = (float)gx + ((float)(s % kSteps) + 0.5f) / kSteps, py = (float)gy + ((float)(s / kSteps) + 0.5f) / kSteps;
                        if (distance(px, py) <= 0.0f) ink += 1.0f / (kSteps * kSteps);
                    }
                }
                float& cover = g.cover[(size_t)(gy * g.width + gx)];
                cover = std::max(cover, ink);
            }
        }
    }
}

std::vector<bar::accents::Letter> bar::accents::letters(const Font& font, bool soft, void (*between)()) {
    std::vector<Letter> out;
    const float ink = soft ? 0.45f : 0.3f;
    int cap_top = 0, cap_bottom = 0, x_top = 0, x_bottom = 0;
    if (!rows(font.glyph('H'), ink, cap_top, cap_bottom)) return out;
    const float cap = (float)(cap_bottom - cap_top + 1);
    const bool small_letters = rows(font.glyph('x'), ink, x_top, x_bottom) && x_top > cap_top;
    const float pen = std::max(cap * 0.125f, 1.0f);

    bool spanish = false;
    for (const Recipe& r : kRecipes) {
        spanish = spanish || r.code == kFirstSpanish;
        if (between != nullptr) between();
        const bool lower = r.base >= 'a';
        Glyph base = font.glyph((unsigned char)r.base);
        int top = 0, bottom = 0;
        if (lower && !small_letters) {
            // The two ordinals can come from the capitals.
            if (r.mark != kSmall) continue;
            base = font.glyph((unsigned char)(r.base - 'a' + 'A'));
        }
        if (base.width == 0 || !rows(base, ink, top, bottom)) continue;

        if (r.mark == kTurned) {        // upside down, between the same rows
            Glyph g{base.width, base.height, std::vector<float>(base.cover.size(), 0.0f)};
            for (int y = top; y <= bottom; y++) {
                for (int x = 0; x < g.width; x++) g.cover[(size_t)(y * g.width + x)] = base.at(g.width - 1 - x, top + bottom - y);
            }
            out.push_back({r.code, spanish, std::move(g)});
            continue;
        }
        if (r.mark == kSmall) {
            const float size = std::max(cap * 0.58f, 4.0f);
            const int width = std::max((int)std::lround((float)base.width * size / (float)(bottom - top + 1)), 4);
            out.push_back({r.code, spanish, scaled(base, top, bottom, (float)cap_top, size, base.height, width)});
            continue;
        }
        if (r.mark == kCedilla) {
            const float high = std::max(cap * 0.3f, 3.0f), from = (float)bottom + (soft ? 0.0f : 0.6f);
            Glyph g{base.width, std::max(base.height, (int)std::ceil(from + high)), {}};
            g.cover = base.cover;
            g.cover.resize((size_t)(g.width * g.height), 0.0f);
            draw(g, kCedilla, (float)g.width * 0.52f, from, from + high, pen, soft);
            out.push_back({r.code, spanish, std::move(g)});
            continue;
        }
        // The dot of the i goes. The game's letters hang from row 0: what is above them is the accent's.
        const int body_top = lower ? x_top : top;
        const float wanted = std::max(cap * 0.28f, 2.2f);
        const float room = (float)body_top;
        const bool narrow = r.base == 'i' || r.base == 'I';
        const int width = narrow ? std::max(base.width, (int)std::ceil(wanted * 1.1f + pen)) : base.width;
        Glyph g{width, base.height, std::vector<float>((size_t)(width * base.height), 0.0f)};
        const float new_top = lower || room >= wanted ? (float)body_top : std::round(wanted + 0.35f);
        const Glyph body = scaled(base, body_top, bottom, new_top, (float)(bottom + 1) - new_top, base.height, base.width);
        const int shift = (width - base.width) / 2;
        for (int y = 0; y < g.height; y++) {
            for (int x = 0; x < base.width; x++) g.cover[(size_t)(y * width + x + shift)] = body.at(x, y);
        }
        // Over the middle of the letter's ink.
        float sum = 0.0f, weight = 0.0f;
        for (int y = 0; y < g.height; y++) {
            for (int x = 0; x < g.width; x++) {
                sum += g.at(x, y) * ((float)x + 0.5f);
                weight += g.at(x, y);
            }
        }
        const float middle = weight > 0 ? sum / weight : (float)width / 2;
        const float low = new_top - (new_top - wanted > 0.6f ? 0.6f : 0.15f), high = std::max(low - wanted, 0.0f);
        draw(g, r.mark, middle, high, low, pen, soft);
        out.push_back({r.code, spanish, std::move(g)});
    }
    return out;
}

char bar::accents::plain(unsigned char latin1) {
    for (const Recipe& r : kRecipes) {
        if (r.code == latin1) return r.base;
    }
    return latin1 < 0x80 ? (char)latin1 : '?';
}
