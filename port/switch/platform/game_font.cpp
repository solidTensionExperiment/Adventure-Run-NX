// platform/game_font.cpp - the game's menu font for the port's own start-up screens.
//
// The notice at the start and "Loading" are drawn before the game runs, so the font is taken from the
// ROM directly: UVFT file 0, the one of the menu titles (docs/technical/01-game-and-rom.md, "Fonts").
//     FORM size "UVFT", then blocks { tag, size, data }; "GZIP" holds { tag, size, MIO0 data }
//     STRG  the character of each glyph
//     BITM  16 bytes for each: s16 width, stride, s, t; u32 image; s16 height, -
//     FRMT  u32 format, u32 size (1 = 8 bits: 4 of intensity, 4 of alpha)
//     IMAG  one image for each number in BITM
// Accented letters have codes of their own; Portuguese's are made here, as in the game's fonts (src/main/bar_portuguese.cpp).
// German's and French's are the font's, under their Latin-1 codes too. It has no parentheses: their codes are e grave and
// e acute. They are drawn here.
//
// A capital is 19 pixels high in the ROM. It is enlarged with a cubic filter and the edge is made
// sharp again at the size of the screen, so it keeps its round shape without steps.
#include "game_font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "main/bar_accents.h"
#include "platform.h"

namespace {
    constexpr uint32_t kMenuFont = 0x980B7A;     // UVFT file 0 in the USA ROM
    constexpr uint32_t kTitleFont = 0x989CEA;    // file 6, whose letters are those of the titles in pictures
    constexpr uint32_t kFontRoom = 0x8000;       // more than the file has

    constexpr float kGap = 1.0f;                 // between letters, in the font's pixels

    using Bytes = std::vector<uint8_t>;

    uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
    int be16(const uint8_t* p) { return (int16_t)(p[0] << 8 | p[1]); }

    // The part of the ROM with the font, in the cartridge's byte order; empty if it is not there.
    Bytes read_rom(const std::filesystem::path& path, uint32_t offset) {
        Bytes data;
        std::FILE* file = std::fopen(path.string().c_str(), "rb");
        if (file == nullptr) {
            return data;
        }
        uint8_t magic[4] = {};
        const uint32_t start = offset & ~3u;
        if (std::fread(magic, 1, 4, file) == 4 && std::fseek(file, (long)start, SEEK_SET) == 0) {
            data.resize(kFontRoom);
            data.resize(std::fread(data.data(), 1, data.size(), file) & ~(size_t)3);
        }
        std::fclose(file);
        const int swap = magic[0] == 0x80 ? 0 : magic[1] == 0x80 ? 1 : magic[3] == 0x80 ? 3 : -1;
        if (swap < 0 || data.size() < 64) {
            return {};
        }
        Bytes out(data.size());
        for (size_t i = 0; i < data.size(); i++) {
            out[i] = data[i ^ (size_t)swap];
        }
        out.erase(out.begin(), out.begin() + (offset - start));
        if (std::memcmp(out.data(), "FORM", 4) != 0 || std::memcmp(out.data() + 8, "UVFT", 4) != 0) {
            return {};
        }
        return out;
    }

    bool mio0(const uint8_t* in, size_t size, Bytes& out) {
        if (size < 16 || std::memcmp(in, "MIO0", 4) != 0) {
            return false;
        }
        const size_t length = be32(in + 4);
        size_t bits = 16, pairs = be32(in + 8), plain = be32(in + 12);
        if (length > 0x40000) {
            return false;
        }
        out.clear();
        out.reserve(length);
        uint32_t mask = 0, layout = 0;
        while (out.size() < length) {
            if (mask == 0) {
                if (bits + 4 > size) return false;
                layout = be32(in + bits);
                bits += 4;
                mask = 0x80000000u;
            }
            if ((layout & mask) != 0) {
                if (plain >= size) return false;
                out.push_back(in[plain++]);
            } else {
                if (pairs + 2 > size) return false;
                const uint32_t pair = (uint32_t)in[pairs] << 8 | in[pairs + 1];
                pairs += 2;
                const size_t back = (pair & 0xFFF) + 1;
                if (back > out.size()) return false;
                for (uint32_t i = 0; i < (pair >> 12) + 3 && out.size() < length; i++) {
                    out.push_back(out[out.size() - back]);
                }
            }
            mask >>= 1;
        }
        return true;
    }

    struct Block {
        char tag[4];
        Bytes data;
    };

    std::vector<Block> read_blocks(const Bytes& file) {
        std::vector<Block> blocks;
        const size_t end = std::min<size_t>(file.size(), 8 + (size_t)be32(file.data() + 4));
        size_t at = 12;
        while (at + 8 <= end) {
            const size_t size = be32(file.data() + at + 4);
            if (size > end - at - 8) {
                return {};
            }
            const uint8_t* body = file.data() + at + 8;
            Block block;
            if (std::memcmp(file.data() + at, "GZIP", 4) == 0) {
                if (size < 8 || !mio0(body + 8, size - 8, block.data)) {
                    return {};
                }
                std::memcpy(block.tag, body, 4);
            } else {
                std::memcpy(block.tag, file.data() + at, 4);
                block.data.assign(body, body + size);
            }
            blocks.push_back(std::move(block));
            at += 8 + size + (size & 1);
        }
        return blocks;
    }

    // Catmull-Rom up to about the font's own size. Much larger, a B-spline: the steps of the original
    // would show as a wavy outline.
    float cubic(float a, float b, float c, float d, float t, bool smooth) {
        if (smooth) {
            const float u = 1.0f - t;
            return (u * u * u * a + (3.0f * t * t * t - 6.0f * t * t + 4.0f) * b +
                    (3.0f * u * u * u - 6.0f * u * u + 4.0f) * c + t * t * t * d) / 6.0f;
        }
        return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
    }
}

bool bar::nx::GameFont::load(uint32_t offset) {
    Bytes file = read_rom(data_dir() / "bar.n64.us.z64", offset);
    if (file.empty()) {
        std::error_code error;
        for (std::filesystem::directory_iterator it(data_dir(), error), end; !error && it != end; it.increment(error)) {
            std::string extension = it->path().extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](char c) { return (char)(c >= 'A' && c <= 'Z' ? c + 32 : c); });
            if (extension == ".z64" || extension == ".n64" || extension == ".v64") {
                file = read_rom(it->path(), offset);
                if (!file.empty()) break;
            }
        }
    }
    if (file.empty()) {
        return false;
    }
    const std::vector<Block> blocks = read_blocks(file);
    const Bytes *characters = nullptr, *table = nullptr, *format = nullptr;
    std::vector<const Bytes*> images;
    for (const Block& block : blocks) {
        if (std::memcmp(block.tag, "STRG", 4) == 0) characters = &block.data;
        if (std::memcmp(block.tag, "BITM", 4) == 0) table = &block.data;
        if (std::memcmp(block.tag, "FRMT", 4) == 0) format = &block.data;
        if (std::memcmp(block.tag, "IMAG", 4) == 0) images.push_back(&block.data);
    }
    if (characters == nullptr || table == nullptr || format == nullptr || format->size() < 8 ||
        be32(format->data() + 4) != 1) {
        return false;
    }
    std::vector<Glyph> glyphs;
    for (size_t i = 0; i < table->size() / 16 && i < characters->size(); i++) {
        const uint8_t* entry = table->data() + i * 16;
        const int width = be16(entry), stride = be16(entry + 2), s = be16(entry + 4), t = be16(entry + 6);
        const uint32_t image = be32(entry + 8);
        const int height = be16(entry + 12);
        if (width <= 0 || height <= 0 || width > 64 || height > 64 || stride <= 0 || s < 0 || t < 0 || image >= images.size() ||
            (size_t)(t + height - 1) * stride + s + width > images[image]->size()) {
            continue;
        }
        Glyph glyph;
        glyph.character = (char)(*characters)[i];
        glyph.width = width;
        glyph.height = height;
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                glyph.alpha.push_back((uint8_t)(((*images[image])[(size_t)(t + y) * stride + s + x] & 15) * 17));
            }
        }
        glyphs.push_back(std::move(glyph));
    }
    glyphs_ = std::move(glyphs);
    const Glyph* capital = find('A');
    const Glyph* semicolon = find(';');
    if (capital == nullptr || find('e') == nullptr) {
        glyphs_.clear();
        return false;
    }
    // The height of the letter itself, not of its cell.
    int first = capital->height, last = -1;
    for (int y = 0; y < capital->height; y++) {
        for (int x = 0; x < capital->width; x++) {
            if (capital->alpha[y * capital->width + x] > 127) {
                first = std::min(first, y);
                last = y;
            }
        }
    }
    capital_ = std::max(1, last - first + 1);
    space_ = capital->width * 0.45f;
    // This font has no comma: it is the lower half of its semicolon.
    if (semicolon != nullptr && find(',') == nullptr) {
        Glyph comma = *semicolon;
        comma.character = ',';
        std::fill(comma.alpha.begin(), comma.alpha.begin() + comma.width * (comma.height / 2), (uint8_t)0);
        glyphs_.push_back(std::move(comma));
    }

    struct Source : bar::accents::Font {
        const GameFont& font;
        explicit Source(const GameFont& f) : font(f) {}
        bar::accents::Glyph glyph(unsigned char code) const override {
            const Glyph* g = font.find((char)code);
            if (g == nullptr) return {};
            bar::accents::Glyph out{g->width, g->height, {}};
            for (const uint8_t a : g->alpha) out.cover.push_back((float)a / 255.0f);
            return out;
        }
    };
    const std::vector<bar::accents::Letter> letters = bar::accents::letters(Source(*this), false);
    for (const bar::accents::Letter& letter : letters) {
        Glyph glyph;
        glyph.character = (char)letter.code;
        glyph.width = letter.glyph.width;
        glyph.height = letter.glyph.height;
        for (const float a : letter.glyph.cover) glyph.alpha.push_back((uint8_t)(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
        glyphs_.push_back(std::move(glyph));
    }
    if (offset == kMenuFont) add_german_and_french(first, last);
    return true;
}

// `top` and `bottom` are a capital's first and last row.
void bar::nx::GameFont::add_german_and_french(int top, int bottom) {
    constexpr struct { char from; unsigned char to; } kOwn[] = {{'(', 0xE8}, {'@', 0xE4}, {'$', 0xFC}, {']', 0xDF}, {'^', 0xEE}};
    for (const auto& own : kOwn) {
        if (const Glyph* const from = find(own.from)) {
            Glyph glyph = *from;
            glyph.character = (char)own.to;
            glyphs_.push_back(std::move(glyph));
        }
    }
    // The font's o umlaut is an e grave, a mistake in the ROM: an o with the dots of the u.
    const Glyph *const o = find('o'), *const u = find((char)0xFC), *const x = find('x');
    if (o != nullptr && u != nullptr && x != nullptr) {
        int small = 0;                                      // the first row of a small letter
        const auto ink = [&](int row) { return std::any_of(x->alpha.begin() + row * x->width, x->alpha.begin() + (row + 1) * x->width, [](uint8_t a) { return a > 60; }); };
        while (small < x->height - 1 && !ink(small)) small++;
        Glyph glyph;
        glyph.character = (char)0xF6;
        glyph.width = std::max(o->width, u->width);
        glyph.height = std::max(o->height, u->height);
        glyph.alpha.assign((size_t)glyph.width * glyph.height, 0);
        const auto put = [&](const Glyph& from, int first, int end) {
            const int shift = (glyph.width - from.width) / 2;
            for (int row = first; row < std::min(end, from.height); row++) {
                for (int column = 0; column < from.width; column++) glyph.alpha[(size_t)row * glyph.width + shift + column] = from.alpha[(size_t)row * from.width + column];
            }
        };
        put(*u, 0, small - 1);
        put(*o, small - 1, o->height);
        glyphs_.push_back(std::move(glyph));
    }
    // An arc as high as a capital and a little more, as thick as the letters.
    const float half = (float)(bottom - top) * 0.5f + 1.5f, middle = (float)(top + bottom + 1) * 0.5f, bulge = half * 0.42f, pen = half * 0.32f;
    const float radius = (half * half + bulge * bulge) / (2.0f * bulge);
    for (const char character : {'(', ')'}) {
        Glyph glyph;
        glyph.character = character;
        glyph.width = (int)std::ceil(bulge + pen) + 1;
        glyph.height = bottom + 4;
        for (int row = 0; row < glyph.height; row++) {
            for (int column = 0; column < glyph.width; column++) {
                const float across = (float)(character == '(' ? column : glyph.width - 1 - column) + 0.5f, down = (float)row + 0.5f - middle;
                const float side = std::clamp(pen * 0.5f + 0.5f - std::abs(std::hypot(across - pen * 0.5f - 0.5f - radius, down) - radius), 0.0f, 1.0f);
                glyph.alpha.push_back((uint8_t)(side * std::clamp(half + 0.5f - std::abs(down), 0.0f, 1.0f) * 255.0f + 0.5f));
            }
        }
        glyphs_.erase(std::remove_if(glyphs_.begin(), glyphs_.end(), [&](const Glyph& g) { return g.character == character; }), glyphs_.end());
        glyphs_.push_back(std::move(glyph));
    }
}

const bar::nx::GameFont::Glyph* bar::nx::GameFont::find(char c) const {
    for (const Glyph& glyph : glyphs_) {
        if (glyph.character == c) return &glyph;
    }
    return nullptr;
}

float bar::nx::GameFont::width(const std::string& text, float size) const {
    float total = 0.0f;
    for (char c : text) {
        const Glyph* glyph = find(c);
        total += glyph != nullptr ? (float)glyph->width + kGap : space_;
    }
    return capital_ > 0 ? total * size / (float)capital_ : 0.0f;
}

void bar::nx::GameFont::draw_glyph(uint32_t* pixels, int width, int height, int stride, float x, float y, float scale,
                                   uint32_t colour, float softness, float opacity, const Glyph& glyph) const {
    const auto sample = [&](int gx, int gy) {
        return gx < 0 || gy < 0 || gx >= glyph.width || gy >= glyph.height ? 0.0f : (float)glyph.alpha[gy * glyph.width + gx] / 255.0f;
    };
    const bool smooth = scale > 1.5f;
    const float slope = std::max(1.0f, scale * softness);   // nothing where the glyph has nothing
    const int x0 = std::max(0, (int)std::floor(x - scale)), x1 = std::min(width, (int)std::ceil(x + (glyph.width + 1) * scale));
    const int y0 = std::max(0, (int)std::floor(y - scale)), y1 = std::min(height, (int)std::ceil(y + (glyph.height + 1) * scale));
    for (int py = y0; py < y1; py++) {
        const float v = ((float)py + 0.5f - y) / scale - 0.5f, vy = std::floor(v);
        for (int px = x0; px < x1; px++) {
            const float u = ((float)px + 0.5f - x) / scale - 0.5f, ux = std::floor(u);
            float rows[4];
            for (int r = 0; r < 4; r++) {
                const int gx = (int)ux, gy = (int)vy - 1 + r;
                rows[r] = cubic(sample(gx - 1, gy), sample(gx, gy), sample(gx + 1, gy), sample(gx + 2, gy), u - ux, smooth);
            }
            const float value = cubic(rows[0], rows[1], rows[2], rows[3], v - vy, smooth);
            const float edge = std::clamp((value - 0.5f) * slope + 0.5f, 0.0f, 1.0f) * opacity;
            if (edge <= 0.0f) {
                continue;
            }
            uint32_t& pixel = pixels[(size_t)py * stride + px];
            uint32_t mixed = 0xFF000000u;
            for (int shift = 0; shift < 24; shift += 8) {
                const float from = (float)((pixel >> shift) & 255), to = (float)((colour >> shift) & 255);
                mixed |= (uint32_t)(from + (to - from) * edge + 0.5f) << shift;
            }
            pixel = mixed;
        }
    }
}

void bar::nx::GameFont::draw(uint32_t* pixels, int width, int height, int stride, float x, float y, float size,
                             uint32_t colour, const std::string& text) const {
    if (glyphs_.empty()) {
        return;
    }
    const float scale = size / (float)capital_, shadow = std::max(1.5f, size * 0.09f);
    for (int pass = 0; pass < 2; pass++) {
        float at = x;
        for (char c : text) {
            const Glyph* glyph = find(c);
            if (glyph == nullptr) {
                at += space_ * scale;
                continue;
            }
            if (pass == 0) draw_glyph(pixels, width, height, stride, at + shadow, y + shadow, scale, 0xFF000000u, 0.5f, 0.8f, *glyph);
            else draw_glyph(pixels, width, height, stride, at, y, scale, colour, 1.2f, 1.0f, *glyph);
            at += ((float)glyph->width + kGap) * scale;
        }
    }
}

const bar::nx::GameFont& bar::nx::game_font() {
    static const GameFont font = [] {
        GameFont f;
        if (!f.load(kMenuFont)) {
            std::printf("[bar-nx] no ROM with the game's font yet\n");
        }
        return f;
    }();
    return font;
}

// src/main/bar_portuguese.cpp, on the game's thread: a character of UVFT file 0 or 6, one byte a pixel. Its width; 0 for none.
extern "C" int bar_nx_font_glyph(int font, unsigned char code, int* height, const uint8_t** alpha) {
    static const bar::nx::GameFont titles = [] {
        bar::nx::GameFont f;
        f.load(kTitleFont);
        return f;
    }();
    const bar::nx::GameFont::Glyph* const glyph = (font == 0 ? bar::nx::game_font() : titles).find((char)code);
    if (glyph == nullptr) return 0;
    *height = glyph->height;
    *alpha = glyph->alpha.data();
    return glyph->width;
}
