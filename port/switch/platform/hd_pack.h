// platform/hd_pack.h - the HD textures, for GLideN64 (Textures.cpp, patch) and the port.
#pragma once
#include <cstdint>
#include <string>

struct BarHdTexture {
    const uint8_t* data = nullptr;      // every level after the other, the largest first
    uint32_t width = 0, height = 0, levels = 0;
    uint32_t internal_format = 0;       // OpenGL's
    uint32_t index = 0;                 // in the pack
};
// Edges, for the sampler and for the tool that makes the pack.
enum BarHdWrap { kBarHdRepeat = 0, kBarHdClamp = 1, kBarHdMirror = 2 };

// Whether the pack has a texture for these texels (as GLideN64 decoded them, RGBA8). BAR_DUMP_TEX=<folder> writes every
// new one there.
bool barHdTextureFind(const uint32_t* texels, uint32_t width, uint32_t height, uint32_t wrap_s, uint32_t wrap_t,
                      BarHdTexture& found);
// The OpenGL texture for it, made at the first call and kept for good.
uint32_t barHdTextureName(const BarHdTexture& texture, uint32_t wrap_s, uint32_t wrap_t);
// gl_batch.cpp: makes one; the bindings stay as they are.
uint32_t barHdTextureMake(const BarHdTexture& texture, uint32_t wrap_s, uint32_t wrap_t);

namespace bar::nx {
// Starts reading the pack on a thread of its own.
void hd_pack_open(const std::string& path);
// Graphics thread, before the first texture: waits for it, and checks that OpenGL takes its format.
void hd_pack_ready();
// Graphics thread, between two frames: whether the pack is used from now on; reads it if that has not been done.
// True when the textures made until now are the wrong ones.
bool hd_pack_use(bool on, const std::string& path);
// Graphics thread, with time to spare: makes textures nobody has asked for yet, for about so many milliseconds.
void hd_pack_prefetch(double ms);
// Textures found and looked for since the last call.
void hd_pack_counts(uint32_t* found, uint32_t* asked);
}
