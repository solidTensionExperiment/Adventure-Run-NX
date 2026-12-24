// platform/state_slots.cpp - sdmc:/switch/BeetleAdventureRacing/states/slot<1-4>.sav: a header with what the menu
// shows (where, when, a small picture), then the state itself (src/main/bar_savestate.cpp), packed with zlib.
#include "state_slots.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>

#include <zlib.h>

#include "platform.h"

namespace {
    using namespace bar::nx;

    struct Header {
        char magic[8] = {'B', 'A', 'R', 'S', 'T', 'A', 'T', '1'};
        int64_t when = 0;
        int32_t game_state = 0, track = 0, players = 0;
        uint32_t size = 0, packed = 0, crc = 0;     // of the state; the checksum is of the packed bytes
    };
    constexpr size_t kPictureBytes = (size_t)kThumbWidth * kThumbHeight * 3;

    struct Close { void operator()(std::FILE* f) const { std::fclose(f); } };
    using File = std::unique_ptr<std::FILE, Close>;

    std::filesystem::path path_of(int slot) {
        return data_dir() / "states" / ("slot" + std::to_string(slot + 1) + ".sav");
    }

    File open_slot(int slot, Header& header) {
        File file(std::fopen(path_of(slot).string().c_str(), "rb"));
        // Switched off between the two steps that replace a state (write_slot): the new one is complete.
        if (file == nullptr) file.reset(std::fopen((path_of(slot).string() + ".new").c_str(), "rb"));
        if (file != nullptr && (std::fread(&header, sizeof(header), 1, file.get()) != 1 ||
                                std::memcmp(header.magic, Header{}.magic, sizeof(header.magic)) != 0)) {
            file.reset();
        }
        return file;
    }

    std::string title_of(const Header& h) {
        // gGameSettings.currentTrack from 5 up, read in a race on each (host test, 2026-12-23).
        static const char* const kTracks[] = {"Coventry Cove", "Wicked Woods", "Mount Mayhem", "Sunset Sands", "Inferno Isle", "Metro Madness"};
        switch (h.game_state) {
            case 5: return h.track >= 5 && h.track <= 10 ? kTracks[h.track - 5] : in_language("Race", "Corrida", "Carrera");
            case 6: return in_language("Beetle Battle", "Batalha de Fuscas", "Batalla Beetle");
            case 14: return "Menu";
            default: return in_language("Intro", "Abertura", "Introducci\xF3n");
        }
    }

    std::string time_of(int64_t when) {
        static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        static const char* const kMeses[] = {"jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez"};
        static const char* const kMesesEs[] = {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"};
        const std::time_t seconds = (std::time_t)when;
        std::tm t{};
        localtime_r(&seconds, &t);
        char text[40];
        std::snprintf(text, sizeof(text), "%d %s %d  %02d:%02d", t.tm_mday, in_language(kMonths, kMeses, kMesesEs)[t.tm_mon % 12], t.tm_year + 1900, t.tm_hour, t.tm_min);
        return text;
    }
}

StateSlot bar::nx::read_slot(int slot) {
    StateSlot found;
    Header header;
    const File file = open_slot(slot, header);
    std::vector<uint8_t> picture(kPictureBytes);
    if (file == nullptr || std::fread(picture.data(), 1, picture.size(), file.get()) != picture.size()) {
        return found;
    }
    found.used = true;
    found.title = title_of(header);
    found.when = time_of(header.when);
    found.picture.resize((size_t)kThumbWidth * kThumbHeight);
    for (size_t i = 0; i < found.picture.size(); i++) {
        found.picture[i] = 0xFF000000u | (uint32_t)picture[i * 3 + 2] << 16 | (uint32_t)picture[i * 3 + 1] << 8 | picture[i * 3];
    }
    return found;
}

bool bar::nx::write_slot(int slot, const state::Info& info, const std::vector<uint32_t>& picture, const std::vector<uint8_t>& data) {
    const auto start = std::chrono::steady_clock::now();
    if (data.empty()) {
        return false;
    }
    uLongf packed_size = compressBound((uLong)data.size());
    std::vector<uint8_t> packed(packed_size);
    if (compress2(packed.data(), &packed_size, data.data(), (uLong)data.size(), 1) != Z_OK) {
        return false;
    }
    Header header;
    header.when = (int64_t)std::time(nullptr);
    header.game_state = info.game_state;
    header.track = info.track;
    header.players = info.players;
    header.size = (uint32_t)data.size();
    header.packed = (uint32_t)packed_size;
    header.crc = (uint32_t)crc32(0, packed.data(), (uInt)packed_size);
    std::vector<uint8_t> small(kPictureBytes);
    for (size_t i = 0; i < picture.size() && i * 3 + 2 < small.size(); i++) {
        for (int c = 0; c < 3; c++) small[i * 3 + c] = (uint8_t)(picture[i] >> (8 * c));
    }
    // The old state stays until the new one is complete on the card.
    const std::filesystem::path path = path_of(slot), fresh = path.string() + ".new";
    std::error_code error;
    std::filesystem::create_directory(path.parent_path(), error);
    bool ok = false;
    {
        const File file(std::fopen(fresh.string().c_str(), "wb"));
        ok = file != nullptr && std::fwrite(&header, sizeof(header), 1, file.get()) == 1 &&
             std::fwrite(small.data(), 1, small.size(), file.get()) == small.size() &&
             std::fwrite(packed.data(), 1, packed_size, file.get()) == packed_size && std::fflush(file.get()) == 0;
    }
    if (ok) {
        std::filesystem::remove(path, error);       // the card's file system does not rename over a file
        std::filesystem::rename(fresh, path, error);
        ok = !error;
    } else {
        std::filesystem::remove(fresh, error);
    }
    std::printf("[bar-nx] state: slot %d %s, %u KB, %lld ms\n", slot + 1, ok ? "written" : "NOT written", header.packed / 1024,
                (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    return ok;
}

std::vector<uint8_t> bar::nx::read_slot_data(int slot) {
    const auto start = std::chrono::steady_clock::now();
    Header header;
    const File file = open_slot(slot, header);
    if (file == nullptr || header.size > (32u << 20) || header.packed > (32u << 20) ||
        std::fseek(file.get(), (long)(sizeof(header) + kPictureBytes), SEEK_SET) != 0) {
        return {};
    }
    std::vector<uint8_t> packed(header.packed), data(header.size);
    uLongf size = header.size;
    if (std::fread(packed.data(), 1, packed.size(), file.get()) != packed.size() ||
        (uint32_t)crc32(0, packed.data(), (uInt)packed.size()) != header.crc ||
        uncompress(data.data(), &size, packed.data(), (uLong)packed.size()) != Z_OK || size != header.size) {
        std::printf("[bar-nx] state: slot %d is damaged\n", slot + 1);
        return {};
    }
    std::printf("[bar-nx] state: slot %d read, %lld ms\n", slot + 1,
                (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    return data;
}
