// installer/shader_list.h - GLideN64's list of shaders for the game, made from the player's own ROM.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace setup {

using Bytes = std::vector<uint8_t>;

// The ROM's bytes in the cartridge's order (.z64), whatever dump it was. False when it is no N64 ROM of 16 MiB.
bool normalise_rom(Bytes& rom);

// The keys, sorted. Empty when the ROM's textures are not where the USA cartridge has them.
std::vector<uint64_t> shader_keys(const Bytes& rom);

// Together with the ones `path` has already, in GLideN64's format. False when it cannot be written.
bool write_shader_list(const std::string& path, std::vector<uint64_t> keys);

// GLideN64's name for the file: a hash of the ROM's internal name (glsl_ShaderStorage.cpp).
std::string shader_list_name(const Bytes& rom);

}
