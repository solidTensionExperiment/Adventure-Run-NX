// installer/setup.cpp - the installer's work on the SD card. Everything it writes is written beside its place first and
// moved there when it is whole. Saves, settings and save states are never touched.
#include "setup.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>

#include <strings.h>

#define XXH_INLINE_ALL
#include "xxh3.h"

#include "shader_list.h"

#ifndef SETUP_CARD
#define SETUP_CARD "sdmc:"      // the host test's is a folder
#endif

namespace fs = std::filesystem;

namespace {
    const std::string kFolder = SETUP_CARD "/switch/adventurerunnx", kOldFolder = SETUP_CARD "/switch/BeetleAdventureRacing";
    const std::string kGame = kFolder + "/BeetleAdventureRacing.nro", kRom = kFolder + "/bar.n64.us.z64";
    constexpr uint64_t kRomXxh3 = 0x56cfec69d7951f9full;        // of the USA .z64, as in main_switch.cpp
    constexpr size_t kPiece = 0x100000;

    struct Close { void operator()(std::FILE* f) const { std::fclose(f); } };
    using File = std::unique_ptr<std::FILE, Close>;
    File open(const std::string& path, const char* mode) { return File(std::fopen(path.c_str(), mode)); }

    bool is_rom(const std::string& name) {
        const size_t dot = name.rfind('.');
        const char* const e = dot == std::string::npos ? "" : name.c_str() + dot;
        return strcasecmp(e, ".z64") == 0 || strcasecmp(e, ".n64") == 0 || strcasecmp(e, ".v64") == 0;
    }

    // The three numbers of an .nro's version, as one; 0 without one. Its name and version are behind the program (libnx's nro.h).
    long version_of(const std::string& path) {
        const File f = open(path, "rb");
        uint8_t head[0x20], assets[0x28];
        char text[17] = {};
        if (!f || std::fread(head, sizeof(head), 1, f.get()) != 1 || std::memcmp(head + 0x10, "NRO0", 4) != 0) return 0;
        uint32_t size;
        std::memcpy(&size, head + 0x18, 4);
        if (std::fseek(f.get(), (long)size, SEEK_SET) != 0 || std::fread(assets, sizeof(assets), 1, f.get()) != 1 ||
            std::memcmp(assets, "ASET", 4) != 0) return 0;
        uint64_t nacp;
        std::memcpy(&nacp, assets + 0x18, 8);
        if (std::fseek(f.get(), (long)(size + nacp + 0x3060), SEEK_SET) != 0 || std::fread(text, 16, 1, f.get()) != 1) return 0;
        int a = 0, b = 0, c = 0;
        return std::sscanf(text, "%d.%d.%d", &a, &b, &c) >= 2 ? a * 1000000L + b * 1000L + c : 0;
    }

    bool finish(File f, bool good, const std::string& part, const std::string& to) {
        good = good && std::fflush(f.get()) == 0;
        good = std::fclose(f.release()) == 0 && good;
        std::error_code ec;
        if (good) {
            fs::remove(to, ec);         // the card's file system does not rename over a file
            fs::rename(part, to, ec);
            good = !ec;
        }
        if (!good) fs::remove(part, ec);
        return good;
    }
}

std::vector<setup::Entry> setup::list_folder(const std::string& folder) {
    std::vector<Entry> found;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code type;
        const std::string name = it->path().filename().string();
        const bool is_folder = it->is_directory(type);
        if (name.empty() || name[0] == '.' || (!is_folder && !is_rom(name))) continue;
        found.push_back({name, is_folder});
    }
    std::sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
        return a.folder != b.folder ? a.folder : strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return found;
}

setup::Bytes setup::read_file(const std::string& path) {
    Bytes data;
    const File f = open(path, "rb");
    if (!f || std::fseek(f.get(), 0, SEEK_END) != 0) return data;
    const long size = std::ftell(f.get());
    if (size <= 0) return data;
    std::rewind(f.get());
    data.resize((size_t)size);
    if (std::fread(data.data(), 1, data.size(), f.get()) != data.size()) data.clear();
    return data;
}

setup::Rom setup::read_rom(const std::string& path, Bytes& rom) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    if (ec) return Rom::Unreadable;
    if (size != 0x1000000) return size >= 0x100000 && size <= 0x4000000 ? Rom::OtherGame : Rom::NotARom;
    rom = read_file(path);
    if (rom.empty()) return Rom::Unreadable;
    if (!normalise_rom(rom)) return Rom::NotARom;
    return XXH3_64bits(rom.data(), rom.size()) == kRomXxh3 ? Rom::Good : Rom::OtherGame;
}

void setup::adopt_old_folder() {
    std::error_code ec;
    if (fs::is_directory(kOldFolder, ec) && !fs::exists(kFolder, ec)) fs::rename(kOldFolder, kFolder, ec);
    fs::create_directories(kFolder, ec);
}

bool setup::enough_space() {
    std::error_code ec;
    const fs::space_info space = fs::space(SETUP_CARD "/", ec);
    return ec || space.available >= 48u << 20;      // the ROM, the game and a little
}

setup::Copied setup::copy_game(const std::string& from, const Progress& progress) {
    const long ours = version_of(from);
    if (ours == 0) return Copied::Failed;
    if (version_of(kGame) >= ours) return Copied::Kept;
    std::error_code ec;
    const uintmax_t size = fs::file_size(from, ec);
    const File in = open(from, "rb");
    File out = open(kGame + ".part", "wb");
    if (ec || !in || !out) return Copied::Failed;
    std::vector<uint8_t> piece(kPiece);
    uintmax_t done = 0;
    bool good = true;
    while (good && done < size) {
        const size_t n = std::fread(piece.data(), 1, piece.size(), in.get());
        good = n > 0 && std::fwrite(piece.data(), 1, n, out.get()) == n;
        done += n;
        progress((int)(done * 100 / size));
    }
    return finish(std::move(out), good, kGame + ".part", kGame) ? Copied::Yes : Copied::Failed;
}

setup::Copied setup::copy_rom(const Bytes& rom, const Progress& progress) {
    // Under the name and in the byte order that the game keeps its own copy in, so it does not make a second one.
    if (read_file(kRom) == rom) return Copied::Kept;
    File out = open(kRom + ".part", "wb");
    if (!out) return Copied::Failed;
    bool good = true;
    for (size_t at = 0; good && at < rom.size(); at += kPiece) {
        const size_t n = std::min(kPiece, rom.size() - at);
        good = std::fwrite(&rom[at], 1, n, out.get()) == n;
        progress((int)((at + n) * 100 / rom.size()));
    }
    return finish(std::move(out), good, kRom + ".part", kRom) ? Copied::Yes : Copied::Failed;
}

bool setup::make_shaders(const Bytes& rom, int& count) {
    const std::vector<uint64_t> keys = shader_keys(rom);
    count = (int)keys.size();
    if (keys.empty()) return false;
    std::error_code ec;
    fs::create_directories(kFolder + "/shaders", ec);
    return write_shader_list(kFolder + "/shaders/" + shader_list_name(rom), keys);
}
