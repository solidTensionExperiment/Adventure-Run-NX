// platform/hd_pack.cpp - the HD textures: sdmc:/switch/BeetleAdventureRacing/hd_textures.bin, made by
// scripts/make-hd-textures.py from your own ROM.
//
// GLideN64 has its own texture packs (GLideNHQ), and this replaces them: those are uncompressed, have no
// smaller versions for the distance (the picture shimmers), and hash the N64's texture memory the way the first
// plugins did. Here a texture is known by the texels GLideN64 decoded, and the pack holds BC7 blocks with every
// level, which go to the GPU as they are: a quarter of the memory and of the upload.
//
// The file, little-endian: "BARHD01\0", u32 count, u32 0, then per texture, sorted by key:
//   u64 key, u32 offset in the file, u32 bytes, u16 width, u16 height, u8 levels, u8 partial, u16 edges
// Edges: 1 + horizontal + 3 * vertical (BarHdWrap), how the game's own display list uses it; 0 = not known.
// Partial: fewer rows than the game declares for it, a line of letters or the end of a picture. What texture memory has
// after them changes all the time, so such a texture is looked up by its own rows only. The pack is 4x.
#include "hd_pack.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Graphics/OpenGLContext/GLFunctions.h"
#ifndef __SWITCH__
#include "../hosttest/bc7_host.h"
#endif

int g_barDumpTag = -1;      // hosttest/rom_textures.cpp: the number in the ROM, for the name of a dump

namespace {
    struct Entry {
        uint64_t key;
        uint32_t offset, bytes;
        uint16_t width, height;
        uint8_t levels, partial;
        uint16_t edges;
    };
    static_assert(sizeof(Entry) == 24);
    constexpr size_t kHeader = 16;

    std::thread g_reader;
    std::unique_ptr<uint8_t[]> g_file;
    size_t g_size = 0;
    const Entry* g_entries = nullptr;
    uint32_t g_count = 0;
    bool g_ready = false;
    bool g_use = false;
    std::atomic<bool> g_read{false};    // the reader has finished
    double g_read_ms = 0;
    // Each texture's OpenGL names by its edges. Until 0.5.7 GLideN64's cache owned them and dropped and made about 90 of them
    // again every second of a race, 2.3 ms each on the console (bar.log of 2026-12-22): its 1,500 entries fill with
    // copies of the same texture, one for each content of the texture memory around it.
    std::vector<std::array<uint32_t, 9>> g_names;
    uint32_t g_made = 0, g_next = 0;
    double g_prefetch_ms = 0;
    uint32_t g_found = 0, g_asked = 0;
    std::vector<std::pair<uint32_t, uint32_t>> g_partial;       // width and rows of the partial ones, the N64's
    constexpr uint32_t kScale = 4;

    // Nothing here may fail loudly: without the pack the game has its own textures.
    void read_file(const std::string& path) {
        const auto start = std::chrono::steady_clock::now();
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (f == nullptr) {
            std::printf("[bar-nx] HD textures: no %s\n", path.c_str());
            return;
        }
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        std::unique_ptr<uint8_t[]> data(size > 0 ? new (std::nothrow) uint8_t[size] : nullptr);
        std::setvbuf(f, nullptr, _IONBF, 0);
        size_t have = 0;
        while (data != nullptr && have < static_cast<size_t>(size)) {
            const size_t n = std::fread(data.get() + have, 1, std::min<size_t>(size - have, 4 << 20), f);
            if (n == 0) {
                break;
            }
            have += n;
        }
        std::fclose(f);
        uint32_t count = 0;
        if (have >= kHeader) {
            std::memcpy(&count, data.get() + 8, 4);
        }
        if (data == nullptr || have != static_cast<size_t>(size) || have < kHeader ||
            std::memcmp(data.get(), "BARHD01", 8) != 0 || count > (have - kHeader) / sizeof(Entry)) {
            std::printf("[bar-nx] HD textures: %s cannot be used (%ld bytes, %zu read)\n", path.c_str(), size, have);
            return;
        }
        const Entry* entries = reinterpret_cast<const Entry*>(data.get() + kHeader);
        for (uint32_t i = 0; i < count; i++) {
            size_t bytes = 0;
            for (uint32_t l = 0; l < entries[i].levels; l++) {
                bytes += static_cast<size_t>(std::max(1, ((entries[i].width >> l) + 3) / 4)) *
                         std::max(1, ((entries[i].height >> l) + 3) / 4) * 16;
            }
            if (bytes == 0 || bytes != entries[i].bytes || entries[i].offset > have || have - entries[i].offset < bytes ||
                (i > 0 && entries[i - 1].key >= entries[i].key)) {
                std::printf("[bar-nx] HD textures: %s is damaged (texture %u)\n", path.c_str(), i);
                return;
            }
            const std::pair<uint32_t, uint32_t> size(entries[i].width / kScale, entries[i].height / kScale);
            if (entries[i].partial != 0 && std::find(g_partial.begin(), g_partial.end(), size) == g_partial.end()) {
                g_partial.push_back(size);
            }
        }
        g_file = std::move(data);
        g_size = have;
        g_entries = entries;
        g_count = count;
        g_names.assign(count, {});
        g_read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    uint64_t key_of(const uint32_t* texels, uint32_t width, uint32_t height) {
        constexpr uint64_t kMul = 0x9E3779B97F4A7C15ull;
        uint64_t h = (static_cast<uint64_t>(width) << 32 | height) * kMul;
        const size_t n = static_cast<size_t>(width) * height;
        size_t i = 0;
        for (; i + 2 <= n; i += 2) {
            uint64_t v;
            std::memcpy(&v, texels + i, 8);
            h = (h ^ v) * kMul;
            h ^= h >> 32;
        }
        if (i < n) {
            h = (h ^ texels[i]) * kMul;
            h ^= h >> 32;
        }
        return h;
    }

    const Entry* find(uint64_t key) {
        const Entry* end = g_entries + g_count;
        const Entry* e = std::lower_bound(g_entries, end, key, [](const Entry& a, uint64_t k) { return a.key < k; });
        return e != end && e->key == key ? e : nullptr;
    }

    void describe(const Entry* e, BarHdTexture& found) {
        found.data = g_file.get() + e->offset;
        found.width = e->width;
        found.height = e->height;
        found.levels = e->levels;
        found.index = static_cast<uint32_t>(e - g_entries);
        found.internal_format = 0x8E8C;     // GL_COMPRESSED_RGBA_BPTC_UNORM
#ifndef __SWITCH__
        if (bc7_host_decode_wanted()) {
            found.internal_format = GL_RGBA8;
        }
#endif
    }

    void dump(const char* folder, uint64_t key, const uint32_t* texels, uint32_t width, uint32_t height, uint32_t wrap_s,
              uint32_t wrap_t) {
        static std::unordered_set<uint64_t> done;
        if (!done.insert(key).second) {
            return;
        }
        char name[512];
        std::snprintf(name, sizeof(name), "%s/%016llX_%ux%u_%c%c_%d.rgba", folder, static_cast<unsigned long long>(key), width,
                      height, "RCM"[wrap_s], "RCM"[wrap_t], g_barDumpTag);
        if (std::FILE* f = std::fopen(name, "wb")) {
            std::fwrite(texels, 4, static_cast<size_t>(width) * height, f);
            std::fclose(f);
        }
    }
}

void bar::nx::hd_pack_open(const std::string& path) {
    g_use = true;
    g_reader = std::thread([path] {
        read_file(path);
        g_read.store(true, std::memory_order_release);
    });
}

bool bar::nx::hd_pack_use(bool on, const std::string& path) {
    static bool asked = false;      // for a pack that was off when the game started
    if (on && !g_ready && !asked && !g_reader.joinable() && !g_read.load(std::memory_order_acquire)) {
        asked = true;
        hd_pack_open(path);
    }
    if (g_reader.joinable() && g_read.load(std::memory_order_acquire)) {
        hd_pack_ready();
        g_use = on;
        return on && g_ready;
    }
    if (on == g_use) {
        return false;
    }
    g_use = on;
    return g_ready;
}

void bar::nx::hd_pack_ready() {
    if (!g_reader.joinable()) {
        return;
    }
    g_reader.join();
    if (g_count == 0) {
        return;
    }
    bool bc7 = false;
    GLint formats = 0;
    ptrGetIntegerv(GL_NUM_EXTENSIONS, &formats);
    for (GLint i = 0; i < formats && !bc7; i++) {
        const char* name = reinterpret_cast<const char*>(ptrGetStringi(GL_EXTENSIONS, i));
        bc7 = name != nullptr && std::strcmp(name, "GL_ARB_texture_compression_bptc") == 0;
    }
    g_ready = bc7;
    std::printf("[bar-nx] HD textures: %u, %.1f MB, read in %.0f ms%s\n", g_count, g_size / 1048576.0, g_read_ms,
                bc7 ? "" : "; not used, no BC7 here");
}

void bar::nx::hd_pack_counts(uint32_t* found, uint32_t* asked) {
    *found = g_found;
    *asked = g_asked;
    g_found = g_asked = 0;
}

bool barHdTextureFind(const uint32_t* texels, uint32_t width, uint32_t height, uint32_t wrap_s, uint32_t wrap_t,
                      BarHdTexture& found) {
    static const char* const folder = std::getenv("BAR_DUMP_TEX");
    if (!(g_ready && g_use) && folder == nullptr) {
        return false;
    }
    const uint64_t key = key_of(texels, width, height);
    const Entry* e = nullptr;
    if (g_ready && g_use) {
        g_asked++;
        e = find(key);
        for (size_t i = 0; e == nullptr && i < g_partial.size(); i++) {
            if (g_partial[i].first == width && g_partial[i].second < height) {
                e = find(key_of(texels, width, g_partial[i].second));
            }
        }
    }
    if (e == nullptr) {
        if (folder != nullptr) {
            dump(folder, key, texels, width, height, wrap_s, wrap_t);
        }
        return false;
    }
    g_found++;
    describe(e, found);
    return true;
}

uint32_t barHdTextureName(const BarHdTexture& texture, uint32_t wrap_s, uint32_t wrap_t) {
    uint32_t& name = g_names[texture.index][wrap_s + wrap_t * 3];
    if (name == 0) {
        name = barHdTextureMake(texture, wrap_s, wrap_t);
        g_made++;
    }
    return name;
}

void bar::nx::hd_pack_prefetch(double ms) {
    if (!g_ready || !g_use || g_next >= g_count) {
        return;
    }
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    double spent = 0;
    while (g_next < g_count && spent < ms) {
        const Entry& e = g_entries[g_next++];
        if (e.edges != 0 && e.edges <= 9) {
            BarHdTexture texture;
            describe(&e, texture);
            barHdTextureName(texture, (e.edges - 1) % 3, (e.edges - 1) / 3);
        }
        spent = std::chrono::duration<double, std::milli>(clock::now() - start).count();
    }
    g_prefetch_ms += spent;
    if (g_next == g_count) {
        std::printf("[bar-nx] HD textures: all in video memory, %u made, %.0f ms in idle moments\n", g_made, g_prefetch_ms);
    }
}
