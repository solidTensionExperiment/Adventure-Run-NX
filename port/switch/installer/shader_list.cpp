// installer/shader_list.cpp - GLideN64's list of shaders for the game, made from the player's own ROM.
//
// GLideN64 compiles one shader for each way of combining colours that it meets (a "combiner"), the first time something is
// drawn with it: that is the stutter of a first race. It keeps a list of what it has compiled, 64 bits for each, and compiles
// the whole list while the game loads. So a complete list, made before the first start, takes the stutters away.
//
// 56 of the 64 bits are the operands of the N64's G_SETCOMBINE command, and they are in the ROM: each of its 1,432 textures
// (UVTX files) comes with the display list that loads it, and each of those has one G_SETCOMBINE. Here is only which textures
// to look at: those with the combiners that a console met in play (93 shaders, version 1.1.10), one texture for each. The ROM has
// 21 more combiners that no run of the game has drawn with; every shader costs about 0.19 s at each start, so they are left out.
// One that is met after all is compiled then and kept, as before.
#include "shader_list.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

namespace {
    using setup::Bytes;

    // The high byte, GLideN64's own flags (CombinerKey.cpp): two cycles, bilinear filter, lighting done here; drawn as
    // triangles or as a rectangle.
    constexpr uint64_t kTriangles = 0x3A, kRectangle = 0x3B;
    constexpr size_t kTextures = 1432;

    constexpr uint16_t kOnTriangles[] = {
        0, 4, 8, 12, 13, 14, 37, 47, 68, 86, 97, 114, 116, 117, 118, 121, 125, 151, 167, 177,
        178, 190, 191, 192, 194, 207, 219, 249, 255, 271, 298, 301, 305, 309, 311, 316, 343, 358, 419, 424,
        435, 440, 521, 556, 558, 570, 671, 681, 751, 791, 821, 823, 825, 827, 915, 1013, 1026, 1029, 1033, 1052,
        1068, 1145, 1157, 1168, 1195, 1217, 1229, 1230, 1234, 1250, 1251, 1255, 1257, 1352, 1364};
    constexpr uint16_t kOnRectangles[] = {
        4, 21, 34, 37, 54, 55, 67, 68};
    // Not from a texture: the game's program sets these itself (text, fades, boxes), and the last two are GLideN64's own for
    // the N64's copy and fill modes.
    constexpr uint64_t kFromProgram[] = {
        0x39119623FF2FFFFF, 0x3911FE23FFFFF3F9, 0x3911FE23FFFFF7FB, 0x39FFFFFFFFFCF279, 0x39FFFFFFFFFDF6FB,
        0x3AFFFFFFFFFE7838, 0x3BFFFFFFFFFDF638, 0x3BFFFFFFFFFFF238, 0x3DFFFFFFFFFCF279, 0x3FFFFFFFFFFE793C};

    uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

    // MIO0, the N64's usual compression. Empty when the data does not fit together.
    Bytes unpack(const uint8_t* b, size_t have) {
        if (have < 16 || std::memcmp(b, "MIO0", 4) != 0) return {};
        const size_t size = be32(b + 4);
        size_t copies = be32(b + 8), raw = be32(b + 12), flags = 16;
        if (size > 0x100000) return {};
        Bytes out;
        out.reserve(size);
        uint32_t bits = 0;
        for (int left = 0; out.size() < size; bits <<= 1, left--) {
            if (left == 0) {
                if (flags >= have) return {};
                bits = b[flags++];
                left = 8;
            }
            if ((bits & 0x80) != 0) {
                if (raw >= have) return {};
                out.push_back(b[raw++]);
            } else {
                if (copies + 2 > have) return {};
                const uint32_t v = be16(b + copies);
                const size_t back = (v & 0xFFF) + 1;
                copies += 2;
                if (back > out.size()) return {};
                for (uint32_t i = 0; i < (v >> 12) + 3 && out.size() < size; i++) out.push_back(out[out.size() - back]);
            }
        }
        return out;
    }

    // The operands of the texture's G_SETCOMBINE; 0 when there is none. The file: bytes of texels (up to 0x1000 are kept),
    // number of commands, 24 bytes more, texels, commands (docs/technical/01-game-and-rom.md).
    uint64_t combiner(const uint8_t* b, size_t size) {
        if (size < 28) return 0;
        const size_t list = 28 + std::min<size_t>(be16(b), 0x1000), commands = be16(b + 2);
        if (list + commands * 8 > size) return 0;
        for (size_t i = 0; i < commands; i++) {
            const uint8_t* const c = b + list + i * 8;
            if (c[0] == 0xFC) return uint64_t(be32(c) & 0xFFFFFF) << 32 | be32(c + 4);
        }
        return 0;
    }

    std::vector<uint64_t> texture_combiners(const Bytes& rom) {
        std::vector<uint64_t> found;
        for (size_t i = 0; i + 12 <= rom.size();) {
            const size_t size = be32(&rom[i + 4]), end = i + 8 + size;
            if (std::memcmp(&rom[i], "FORM", 4) != 0 || size > 0x400000 || end > rom.size()) {
                i += 2;
                continue;
            }
            if (std::memcmp(&rom[i + 8], "UVTX", 4) == 0) {
                for (size_t p = i + 12; p + 8 <= end;) {
                    const size_t length = be32(&rom[p + 4]);
                    if (length > end - p - 8) break;
                    const uint8_t* const block = rom.data() + p + 8;
                    if (std::memcmp(&rom[p], "COMM", 4) == 0) {
                        found.push_back(combiner(block, length));
                    } else if (std::memcmp(&rom[p], "GZIP", 4) == 0 && length > 8) {        // a tag and a size, then MIO0
                        const Bytes file = unpack(block + 8, length - 8);
                        found.push_back(combiner(file.data(), file.size()));
                    }
                    p += 8 + length;
                }
            }
            i = std::max(end, i + 2);
        }
        return found;
    }
}

bool setup::normalise_rom(Bytes& rom) {
    if (rom.size() != 0x1000000) return false;
    const uint32_t first = be32(rom.data());
    if (first == 0x80371240) return true;
    if (first == 0x37804012) {                                      // .v64: pairs of bytes swapped
        for (size_t i = 0; i < rom.size(); i += 2) std::swap(rom[i], rom[i + 1]);
        return true;
    }
    if (first == 0x40123780) {                                      // .n64: little-endian words
        for (size_t i = 0; i < rom.size(); i += 4) {
            std::swap(rom[i], rom[i + 3]);
            std::swap(rom[i + 1], rom[i + 2]);
        }
        return true;
    }
    return false;
}

std::vector<uint64_t> setup::shader_keys(const Bytes& rom) {
    const std::vector<uint64_t> textures = texture_combiners(rom);
    if (textures.size() != kTextures) return {};
    std::vector<uint64_t> keys(std::begin(kFromProgram), std::end(kFromProgram));
    for (const uint16_t n : kOnTriangles) keys.push_back(kTriangles << 56 | textures[n]);
    for (const uint16_t n : kOnRectangles) keys.push_back(kRectangle << 56 | textures[n]);
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

bool setup::write_shader_list(const std::string& path, std::vector<uint64_t> keys) {
    constexpr unsigned kVersion = 5;        // ShaderStorage's format version
    if (std::FILE* const f = std::fopen(path.c_str(), "rb")) {
        unsigned version = 0, count = 0;
        unsigned long long key = 0;
        if (std::fscanf(f, "%x %x", &version, &count) == 2 && version == kVersion) {
            for (unsigned i = 0; i < count && i < 10000 && std::fscanf(f, "%llx", &key) == 1; i++) keys.push_back(key);
        }
        std::fclose(f);
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    const std::string part = path + ".new";
    std::FILE* const f = std::fopen(part.c_str(), "wb");
    if (f == nullptr) return false;
    bool good = std::fprintf(f, "0x%08x\n0x%08x\n", kVersion, (unsigned)keys.size()) > 0;
    for (const uint64_t key : keys) good = std::fprintf(f, "0x%016llx\n", (unsigned long long)key) > 0 && good;
    good = std::fclose(f) == 0 && good;
    if (good) {
        std::remove(path.c_str());          // the card's file system does not rename over a file
        good = std::rename(part.c_str(), path.c_str()) == 0;
    }
    return good;
}

std::string setup::shader_list_name(const Bytes& rom) {
    std::string name(rom.begin() + 0x20, rom.begin() + 0x34);
    name = name.c_str();                                            // as RSP.cpp: 20 characters, spaces at the end cut off
    while (!name.empty() && name.back() == ' ') name.pop_back();
    char text[48];
    std::snprintf(text, sizeof(text), "GLideN64.%x.OpenGL.keys", static_cast<uint32_t>(std::hash<std::string>()(name)));
    return text;
}
