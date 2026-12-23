// platform/pak_switch.cpp - what BAR's SI/joybus stub (src/main/os_unimpl_stubs.cpp) asks the host:
// which controller ports are occupied, what accessory each holds, the live buttons, the Rumble Pak
// motor, and the Controller Pak (mempak) save store.
//
// BAR saves only to a Controller Pak (osPfs*); with no pak it opens on "No Controller Pak present"
// and never saves. Port 1 therefore always holds one, stored as
// sdmc:/switch/BeetleAdventureRacing/mempak_p0.pak - the same 32 KiB image format as the PC port's
// mempak_p0.pak, so saves can be copied between the two. The store below is the PC port's
// (src/main/bar_input.cpp) without the SDL controller code around it.
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "game/input_config.hpp"
#include "main/bar_input.hpp"

#include "platform.h"

namespace fs = std::filesystem;
using bar::input_config::PakType;

// ---- Ports, buttons, accessories -----------------------------------------------------------------

extern "C" uint16_t bar_poll_keyboard(int port, int8_t* stick_x, int8_t* stick_y) {
    bar::nx::input_stick(port, stick_x, stick_y);
    return bar::nx::input_buttons(port);
}

bool bar_port_connected(int port) {
    return bar::nx::input_port_connected(port);
}

// Port 1: Controller Pak (saves). The SI stub serves a Rumble Pak from the same slot as well.
// Ports 2-4: a Rumble Pak while a controller is connected, as on the PC port.
PakType bar_port_pak(int port) {
    if (port == 0) {
        return PakType::ControllerPak;
    }
    return bar::nx::input_port_connected(port) ? PakType::RumblePak : PakType::None;
}

// The PC port's RT64 fork takes this diagnostic hint from the game-state hook; GLideN64 has no use
// for it. The racing-state hints next to it are taken in render_gliden64.cpp.
extern "C" void bar_rt64_start_burst(const char*, int) {}

// ---- Controller Pak store ------------------------------------------------------------------------

namespace {
    constexpr int kMempakSize = 0x8000;   // 32 KiB
    std::mutex g_mempak_mutex;
    std::array<std::vector<uint8_t>, 4> g_mempak;
    std::array<bool, 4> g_mempak_loaded{};
    std::array<bool, 4> g_mempak_dirty{};

    // __osSumcalc, as in libultra 2.0I contpfs.c.
    uint16_t pfs_sumcalc(const uint8_t* p, int len) {
        uint32_t sum = 0;
        for (int i = 0; i < len; i++) {
            sum += p[i];
            sum &= 0xFFFF;
        }
        return static_cast<uint16_t>(sum);
    }

    // A formatted, empty 1-bank Controller Pak: four copies of a valid ID block, an inode table with
    // every data page free (and its backup), empty directory. Byte-for-byte what the PC port writes.
    void format_empty_mempak(std::vector<uint8_t>& m) {
        m.assign(kMempakSize, 0);

        uint8_t id[32] = {};
        id[0x19] = 0x01;   // deviceid = 1 (valid pak)
        id[0x1A] = 0x01;   // banks = 1
        uint16_t csum = 0, icsum = 0;
        for (int j = 0; j < 0x1C; j += 2) {
            const uint16_t d = static_cast<uint16_t>((id[j] << 8) | id[j + 1]);
            csum += d;
            icsum += static_cast<uint16_t>(~d);
        }
        id[0x1C] = static_cast<uint8_t>(csum >> 8);
        id[0x1D] = static_cast<uint8_t>(csum);
        id[0x1E] = static_cast<uint8_t>(icsum >> 8);
        id[0x1F] = static_cast<uint8_t>(icsum);
        for (int block : {1, 3, 4, 6}) {
            std::memcpy(&m[block * 32], id, 32);
        }

        uint8_t page[256] = {};
        for (int i = 5; i < 128; i++) {
            page[i * 2 + 1] = 0x03;   // free page
        }
        page[1] = static_cast<uint8_t>(pfs_sumcalc(&page[5 * 2], (128 - 5) * 2) & 0xFF);
        std::memcpy(&m[1 * 256], page, 256);
        std::memcpy(&m[2 * 256], page, 256);
    }

    fs::path mempak_path(int port) {
        return bar::nx::data_dir() / ("mempak_p" + std::to_string(port) + ".pak");
    }

    void mempak_ensure_loaded(int port) {   // caller holds g_mempak_mutex
        if (g_mempak_loaded[port]) {
            return;
        }
        g_mempak[port].assign(kMempakSize, 0);
        const fs::path path = mempak_path(port);
        auto read_image = [&](const fs::path& from) {
            std::ifstream in(from, std::ios::binary);
            if (!in) {
                return false;
            }
            in.read(reinterpret_cast<char*>(g_mempak[port].data()), kMempakSize);
            return in.gcount() == kMempakSize;
        };
        bool ok = read_image(path);
        if (!ok) {
            // Power lost between the two steps of mempak_flush_all's replace: the complete new
            // image is still in the temporary file.
            const fs::path temp = path.string() + ".tmp";
            ok = read_image(temp);
            std::error_code ec;
            if (ok) {
                fs::rename(temp, path, ec);
                std::printf("[bar-nx] recovered Controller Pak %s\n", path.string().c_str());
            }
        }
        if (!ok) {
            format_empty_mempak(g_mempak[port]);
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (out) {
                out.write(reinterpret_cast<const char*>(g_mempak[port].data()), kMempakSize);
            }
            std::printf("[bar-nx] created Controller Pak %s\n", path.string().c_str());
        }
        g_mempak_loaded[port] = true;
        g_mempak_dirty[port] = false;
    }
}

namespace bar::input {

bool mempak_read(int port, int block, uint8_t out[32]) {
    if (port < 0 || port >= 4 || block < 0 || block * 32 + 32 > kMempakSize) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mempak_mutex);
    mempak_ensure_loaded(port);
    std::memcpy(out, &g_mempak[port][block * 32], 32);
    return true;
}

bool mempak_write(int port, int block, const uint8_t in[32]) {
    if (port < 0 || port >= 4 || block < 0 || block * 32 + 32 > kMempakSize) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mempak_mutex);
    mempak_ensure_loaded(port);
    // Only a real change marks the pak dirty: the game's osPfsInitPak repair pass rewrites
    // identical bytes every time it runs.
    if (std::memcmp(&g_mempak[port][block * 32], in, 32) != 0) {
        std::memcpy(&g_mempak[port][block * 32], in, 32);
        g_mempak_dirty[port] = true;
    }
    return true;
}

// Called about once a second from the main thread, and once more at exit.
void mempak_flush_all() {
    std::lock_guard<std::mutex> lock(g_mempak_mutex);
    for (int port = 0; port < 4; port++) {
        if (!g_mempak_loaded[port] || !g_mempak_dirty[port]) {
            continue;
        }
        const fs::path path = mempak_path(port);
        const fs::path temp = path.string() + ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) {
                continue;
            }
            out.write(reinterpret_cast<const char*>(g_mempak[port].data()), kMempakSize);
            if (!out) {
                continue;
            }
        }
        // Replace the old file only once the new one is complete, so a power-off mid-write cannot
        // leave a truncated save.
        std::error_code ec;
        fs::rename(temp, path, ec);
        if (ec) {
            fs::remove(path, ec);
            fs::rename(temp, path, ec);
        }
        if (!ec) {
            g_mempak_dirty[port] = false;
        }
    }
}

} // namespace bar::input
