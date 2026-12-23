// hosttest/rom_textures.cpp - draws every texture of the ROM once, so that BAR_DUMP_TEX has them all without
// driving along every track. For scripts/make-hd-textures.py.
//
// BAR_HOSTTEST_ROM_TEXTURES=<seconds>: that long into the run, between two frames of the game. Each UVTX file of
// the ROM holds texels and the display list that loads them (uvtextureld in the decompilation): the list is put
// into memory the game does not use, called from a small list that draws one square, and given to GLideN64 with
// the game's own microcode. With portuguese=1 the pictures with words are the ones bar_portuguese.cpp paints, and nothing else is drawn.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "main/bar_portuguese.h"

extern "C" void ProcessDList(void);
extern int g_barDumpTag;        // platform/hd_pack.cpp

namespace {
    using Bytes = std::vector<uint8_t>;

    uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
    uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

    Bytes unpack(const uint8_t* b) {        // MIO0
        const uint32_t size = be32(b + 4);
        const uint8_t *copies = b + be32(b + 8), *raw = b + be32(b + 12), *flags = b + 16;
        Bytes out;
        out.reserve(size);
        for (uint32_t bits = 0, left = 0; out.size() < size; bits <<= 1, left--) {
            if (left == 0) {
                bits = *flags++;
                left = 8;
            }
            if ((bits & 0x80) != 0) {
                out.push_back(*raw++);
            } else {
                const uint32_t v = be16(copies);
                copies += 2;
                for (uint32_t i = 0; i < (v >> 12) + 3 && out.size() < size; i++) {
                    out.push_back(out[out.size() - (v & 0xFFF) - 1]);
                }
            }
        }
        return out;
    }

    std::vector<Bytes> files(const Bytes& rom, const char* kind) {
        std::vector<Bytes> found;
        for (size_t i = 0; i + 12 < rom.size();) {
            const uint32_t size = be32(&rom[i + 4]);
            if (std::memcmp(&rom[i], "FORM", 4) != 0 || size > 0x400000 || i + 8 + size > rom.size()) {
                i += 2;
                continue;
            }
            if (std::memcmp(&rom[i + 8], kind, 4) == 0) {
                for (size_t p = i + 12; p + 8 <= i + 8 + size; p += 8 + be32(&rom[p + 4])) {
                    const uint8_t* block = &rom[p + 8];
                    if (std::memcmp(&rom[p], "GZIP", 4) == 0) {         // tag, size, MIO0
                        found.push_back(unpack(block + 8));
                    } else if (std::memcmp(&rom[p], "COMM", 4) == 0) {
                        found.emplace_back(block, block + be32(&rom[p + 4]));
                    }
                }
            }
            i += 8 + size;
        }
        return found;
    }

    uint8_t* g_rdram = nullptr;
    void put(uint32_t address, const uint8_t* data, size_t size) {
        for (size_t i = 0; i < size; i++) g_rdram[(address + i) ^ 3] = data[i];
    }
    void put_words(uint32_t address, const std::vector<uint32_t>& words) {
        std::memcpy(g_rdram + address, words.data(), words.size() * 4);
    }
}

extern "C" void bar_hosttest_rom_textures(uint8_t* rdram, uint8_t* dmem) {
    static const char* const env = std::getenv("BAR_HOSTTEST_ROM_TEXTURES");
    static const auto start = std::chrono::steady_clock::now();
    static bool done = false;
    if (env == nullptr || done || std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < std::atof(env)) {
        return;
    }
    done = true;
    g_rdram = rdram;
    Bytes rom;
    if (std::FILE* f = std::fopen("sdmc:/switch/BeetleAdventureRacing/bar.n64.us.z64", "rb")) {
        std::fseek(f, 0, SEEK_END);
        rom.resize(std::ftell(f));
        std::fseek(f, 0, SEEK_SET);
        rom.resize(std::fread(rom.data(), 1, rom.size(), f));
        std::fclose(f);
    }
    const std::vector<Bytes> all = files(rom, "UVTX");
    std::fprintf(stderr, "[hosttest] %zu textures in the ROM\n", all.size());
    constexpr uint32_t kBase = 0x500000, kFrame = kBase, kList = 0x540000, kVertices = kList + 0x400, kMatrix = kList + 0x500,
                       kViewport = kList + 0x600, kCalled = kList + 0x1000, kTexels = kList + 0x4000, kOther = kList + 0x8000,
                       kPalettes = kList + 0xC000, kLoad = kList + 0xD000, kHeader = kList + 0xF000;
    const std::vector<uint8_t> saved(rdram + kBase, rdram + kBase + 0x60000);
    uint32_t* const task = reinterpret_cast<uint32_t*>(dmem + 0xFC0);
    const uint32_t saved_ptr = task[12];
    // x and y of -100..100 to -0.5..0.5: 0.005 is 0x0147 in the fraction half.
    std::vector<uint32_t> matrix(16, 0);
    matrix[7] = 0x00000001;                 // w = 1
    matrix[8] = 0x01470000;
    matrix[10] = 0x00000147;
    put_words(kMatrix, matrix);
    put_words(kViewport, {0x028001E0, 0x01FF0000, 0x028001E0, 0x01FF0000});
    int drawn = 0;
    for (size_t n = 0; n < all.size(); n++) {
        const Bytes& b = all[n];
        const uint32_t size = be16(&b[0]), commands = be16(&b[2]), texels = 28, list = texels + (size > 0x1000 ? 0x1000 : size);
        if (b.size() < list + commands * 8 + 15) {
            std::fprintf(stderr, "[hosttest] texture %zu: %zu bytes, %u of texels, %u commands?\n", n, b.size(), size, commands);
            continue;
        }
        const uint8_t* const after = &b[list + commands * 8];
        const uint32_t width = be16(after), height = be16(after + 2), second = be16(after + 11);
        put(kTexels, &b[texels], list - texels);
        // As the game has a texture in memory: where its texels are, width and height.
        put_words(kHeader, std::vector<uint32_t>{0, 0, 0, 0x80000000u + kTexels, 0, 0, 0, width << 16 | height});
        const std::vector<uint8_t> before(rdram + kTexels, rdram + kTexels + 0x1000);
        bar::portuguese::texture_loaded(rdram, 0x80000000u + kHeader);
        const bool painted = std::memcmp(before.data(), rdram + kTexels, before.size()) != 0;
        if (!painted && bar::portuguese::chosen(rdram)) continue;       // as in a run without portuguese=1
        std::vector<uint32_t> called;
        int images = 0;
        for (uint32_t i = 0; i < commands; i++) {
            const uint32_t w0 = be32(&b[list + i * 8]);
            uint32_t w1 = be32(&b[list + i * 8 + 4]);
            if (w0 >> 24 == 0xFD) {
                if (images++ == 0 || second >= all.size()) {
                    w1 += kTexels;
                } else {
                    const Bytes& o = all[second];
                    const uint32_t bytes = be16(&o[0]) > 0x1000 ? 0x1000 : be16(&o[0]);
                    put(kOther, &o[28], bytes);
                    w1 += kOther;
                }
            }
            called.push_back(w0);
            called.push_back(w1);
        }
        put_words(kCalled, called);
        // What uvtexture does around the list: no palette, or 16 colours for each level at palette 1 and up.
        std::vector<uint32_t> palettes;
        if (after[15] != 0) {
            palettes = {0xE3001001, 0};
        } else if (b.size() >= list + commands * 8 + 26 + after[25] * 32u) {
            put(kPalettes, after + 26, after[25] * 32);
            for (uint32_t i = 0; i < after[25]; i++) {
                palettes.insert(palettes.end(), {0xFD100000, kPalettes + i * 32, 0xE8000000, 0, 0xF5000100 + (i + 1) * 16,
                                                 0x07000000, 0xE6000000, 0, 0xF0000000, 0x0703C000, 0xE7000000, 0});
            }
        }
        palettes.push_back(0xDF000000);
        palettes.push_back(0);
        put_words(kLoad, palettes);
        const uint32_t s = width << 5, t = height << 5;
        put_words(kVertices, {0xFF9C0064u, 0, 0, 0xFFFFFFFF, 0x00640064u, 0, s << 16, 0xFFFFFFFF,
                              0x0064FF9Cu, 0, s << 16 | t, 0xFFFFFFFF, 0xFF9CFF9Cu, 0, t, 0xFFFFFFFF});
        put_words(kList, {0xE7000000, 0, 0xFF10013F, kFrame, 0xED000000, 320 << 14 | 60 << 2, 0xDC080008, kViewport,
                          0xDA380007, kMatrix, 0xDA380003, kMatrix, 0xD9000000, 0, 0xE3000A01, 0x00100000,
                          0xE200001C, 0x0F0A4000, 0xDE000000, kLoad, 0xDE000000, kCalled, 0x01004008, kVertices, 0x06000204, 0x00000406,
                          0xE7000000, 0, 0xE9000000, 0, 0xDF000000, 0});
        task[12] = kList;
        g_barDumpTag = painted ? -1 : static_cast<int>(n);
        ProcessDList();
        drawn++;
    }
    g_barDumpTag = -1;
    // Full pictures: these write themselves (BAR_DUMP_PICTURES).
    for (const Bytes& b : files(rom, "UVBT")) {
        if (b.size() - 14 > 0x30000) continue;
        put(kBase, &b[14], b.size() - 14);
        put_words(kHeader, {be16(&b[0]), uint32_t(be16(&b[2])) << 16, uint32_t(be16(&b[8])) << 16 | be16(&b[10]), 0, 0x80000000u + kBase});
        bar::portuguese::picture_loaded(rdram, 0x80000000u + kHeader);
    }
    task[12] = saved_ptr;
    std::memcpy(rdram + kBase, saved.data(), saved.size());
    std::fprintf(stderr, "[hosttest] %d textures of the ROM drawn\n", drawn);
}
