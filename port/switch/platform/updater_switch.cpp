// platform/updater_switch.cpp - looks for a newer version on GitHub, and puts it in place when the player says so.
//
// A release has two files: the .nro and update.txt, which says what the .nro has to be:
//
//     adventure-run-nx 1
//     version=1.1.9
//     size=16666624
//     sha256=<64 hex digits>
//
// Looking is one request for the latest update.txt, once a start, on a thread of its own that ends by itself. Whatever goes
// wrong is a line in bar.log and nothing else. The .nro is only asked for once the player has said yes (src/main/bar_menus.cpp has the page).
//
// Three files are ever touched, all beside each other: <program>.nro, <program>.nro.new and <program>.nro.bak. The new one is written
// beside the old one, read back from the card and compared; only then the last backup goes, the program becomes the backup and the new
// one the program. Saves, save states and settings are never opened, moved or deleted here.
#include "updater.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <strings.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <switch.h>

#include "https_switch.h"
#include "platform.h"

extern "C" void bar_nx_place_thread(const char* name);

namespace {
    const std::string kReleases = "https://github.com/solidTensionExperiment/Adventure-Run-NX/releases/";
    const std::string kFile = "BeetleAdventureRacing.nro";
    constexpr int64_t kLeast = 1 << 20, kMost = 128 << 20;      // what can be a program of ours
    constexpr int64_t kSpare = 8 << 20;                         // left free on the card

    // src/main/bar_menus.cpp has the same numbers.
    enum State { kNothing, kThere, kLoading, kPlacing, kPlaced, kFailed, kNoSpace };
    std::atomic<int> g_state{kNothing};
    std::atomic<int> g_percent{0};
    std::atomic<bool> g_stop{false};        // the player has cancelled
    std::atomic<bool> g_working{false};     // the thread has not ended yet
    std::atomic<bool> g_said{false};        // the page has said that the game starts again
    std::timed_mutex g_moving;              // while the files change places

    struct Offer { std::string version; int64_t size = 0; std::string sha256; };
    std::mutex g_mutex;
    Offer g_offer;
    std::string g_program;

    void say(const std::string& line) { std::printf("[bar-nx] update: %s\n", line.c_str()); }

    std::string releases() {
#if defined(BAR_HOSTTEST)
        if (const char* const url = std::getenv("BAR_HOSTTEST_UPDATE_URL")) return url;
#endif
        return kReleases;
    }

    // "1.1.9" as three numbers. Nothing else than digits and two points: the version becomes part of an address.
    bool read_version(const std::string& text, int (&v)[3]) {
        size_t at = 0;
        for (int i = 0; i < 3; i++) {
            size_t digits = 0;
            v[i] = 0;
            while (at < text.size() && text[at] >= '0' && text[at] <= '9' && digits < 4) {
                v[i] = v[i] * 10 + (text[at++] - '0');
                digits++;
            }
            if (digits == 0 || (i < 2 && (at >= text.size() || text[at++] != '.'))) return false;
        }
        return at == text.size();
    }

    bool newer(const std::string& a, const std::string& b) {
        int x[3], y[3];
        return read_version(a, x) && read_version(b, y) && std::lexicographical_compare(y, y + 3, x, x + 3);
    }

    bool read_offer(const std::string& text, Offer& offer) {
        size_t line = 0, number = 0;
        while (line < text.size()) {
            size_t end = text.find('\n', line);
            if (end == std::string::npos) end = text.size();
            std::string s = text.substr(line, end - line);
            while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
            line = end + 1;
            if (number++ == 0) {
                if (s != "adventure-run-nx 1") return false;
                continue;
            }
            const size_t eq = s.find('=');
            if (eq == std::string::npos) continue;
            const std::string name = s.substr(0, eq), value = s.substr(eq + 1);
            if (name == "version") offer.version = value;
            if (name == "size") offer.size = std::atoll(value.c_str());
            if (name == "sha256") offer.sha256 = value;
        }
        int v[3];
        return read_version(offer.version, v) && offer.size >= kLeast && offer.size <= kMost && offer.sha256.size() == 64 &&
               offer.sha256.find_first_not_of("0123456789abcdef") == std::string::npos;
    }

    // The console says whether it is connected; it may still be connecting when the game starts.
    bool connected() {
        const Result rc = nifmInitialize(NifmServiceType_User);
        if (R_FAILED(rc)) {
            say("no network service");
            return false;
        }
        bool there = false;
        for (int i = 0; i < 30 && !there; i++) {
            if (i > 0) std::this_thread::sleep_for(std::chrono::seconds(1));
            NifmInternetConnectionType type{};
            u32 strength = 0;
            NifmInternetConnectionStatus status{};
            there = R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &status)) && status == NifmInternetConnectionStatus_Connected;
        }
        nifmExit();
        if (!there) say("no internet, not looking");
        return there;
    }

    // ---- The files --------------------------------------------------------------------------------
    int64_t size_of(const std::string& path) {
        struct stat s{};
        return stat(path.c_str(), &s) == 0 && S_ISREG(s.st_mode) ? (int64_t)s.st_size : -1;
    }

    struct Closer { void operator()(std::FILE* f) const { std::fclose(f); } };
    using File = std::unique_ptr<std::FILE, Closer>;

    // What is really on the card.
    std::string problem_of(const std::string& path, const Offer& offer) {
        const File f(std::fopen(path.c_str(), "rb"));
        if (!f) return "cannot be read back";
        std::setvbuf(f.get(), nullptr, _IONBF, 0);
        Sha256Context hash;
        sha256ContextCreate(&hash);
        std::vector<uint8_t> buffer(64 * 1024);
        int64_t total = 0;
        for (size_t n; (n = std::fread(buffer.data(), 1, buffer.size(), f.get())) > 0; total += (int64_t)n) {
            if (total == 0 && (n < 0x20 || std::memcmp(buffer.data() + 0x10, "NRO0", 4) != 0)) return "is not a program";
            sha256ContextUpdate(&hash, buffer.data(), n);
        }
        if (total != offer.size) return "has " + std::to_string(total) + " bytes, not " + std::to_string(offer.size);
        uint8_t sum[SHA256_HASH_SIZE];
        sha256ContextGetHash(&hash, sum);
        std::string text;
        for (const uint8_t b : sum) {
            constexpr char kHex[] = "0123456789abcdef";
            text += kHex[b >> 4];
            text += kHex[b & 15];
        }
        return text == offer.sha256 ? "" : "is not what was published";
    }

    // The old backup goes only when everything else is ready. When the last step fails, the program goes back where it was.
    bool put_in_place(const std::string& program, const std::string& fresh) {
        const std::lock_guard lock{g_moving};
        const std::string backup = program + ".bak";
        std::remove(backup.c_str());
        if (std::rename(program.c_str(), backup.c_str()) != 0) {
            say("the program cannot be moved; it stays as it is");
            return false;
        }
        if (std::rename(fresh.c_str(), program.c_str()) == 0) return true;
        const bool back = std::rename(backup.c_str(), program.c_str()) == 0;
        say(back ? "the new program cannot be moved; the old one is back" : "the new program cannot be moved, and the old one is at " + backup);
        return false;
    }

    // ---- The thread's two jobs --------------------------------------------------------------------
    void look() {
        const std::string fresh = g_program + ".new";
        if (size_of(fresh) >= 0) {      // of a download that was never finished
            std::remove(fresh.c_str());
            say("an unfinished download has been removed");
        }
        if (!connected()) return;
        std::string text;
        bar::nx::Https https;
        const std::string problem = https.get(releases() + "latest/download/update.txt",
            {[](int64_t length) { return length <= 4096; },
             [&](const uint8_t* data, size_t size) {
                 text.append(reinterpret_cast<const char*>(data), size);
                 return text.size() <= 4096;
             }}, g_stop, 40);
        if (!problem.empty()) return say("not found out: " + problem);
        Offer offer;
        if (!read_offer(text, offer)) return say("update.txt is not understood");
        if (!newer(offer.version, bar::nx::kPortVersion)) return say("this is the newest version (" + offer.version + " is published)");
        if (offer.version == bar::nx::update_refused()) return say(offer.version + " is there, and the player does not want to hear of it");
        say(offer.version + " is there");
        {
            const std::lock_guard lock{g_mutex};
            g_offer = offer;
        }
        g_state.store(kThere);
    }

    // The state it ends in.
    int fetch() {
        Offer offer;
        {
            const std::lock_guard lock{g_mutex};
            offer = g_offer;
        }
        const std::string fresh = g_program + ".new";
        struct statvfs card{};
        if (statvfs(g_program.c_str(), &card) == 0 && (int64_t)card.f_bavail * (int64_t)card.f_frsize < offer.size + kSpare) {
            say("not enough room on the card");
            return kNoSpace;
        }
        std::string problem;
        bool written = true;
        for (int attempt = 0; attempt < 2 && !g_stop.load(); attempt++) {
            if (attempt > 0) say("once more: " + problem);
            g_percent.store(0);
            written = true;
            File f(std::fopen(fresh.c_str(), "wb"));
            if (!f) {
                say(fresh + " cannot be written");
                return kFailed;
            }
            int64_t done = 0;
            bar::nx::Https https;
            problem = https.get(releases() + "download/v" + offer.version + "/" + kFile,
                {[&](int64_t length) { return length < 0 || length == offer.size; },
                 [&](const uint8_t* data, size_t size) {
                     if (g_stop.load() || done + (int64_t)size > offer.size) return false;
                     written = std::fwrite(data, 1, size, f.get()) == size;
                     done += (int64_t)size;
                     g_percent.store((int)(done * 100 / offer.size));
                     return written;
                 }}, g_stop, 30 * 60);
            written = std::fflush(f.get()) == 0 && fsync(fileno(f.get())) == 0 && written;
            written = std::fclose(f.release()) == 0 && written;
            if (problem.empty() && written) break;
            if (!written) break;        // the card, not the network
        }
        if (problem.empty() && written && !g_stop.load()) {
            g_state.store(kPlacing);
            problem = problem_of(fresh, offer);
            if (problem.empty()) {
                if (put_in_place(g_program, fresh)) {
                    say(offer.version + " is in place, the version before is " + g_program + ".bak");
                    return kPlaced;
                }
                problem = "not put in place";
            } else {
                problem = "the download " + problem;
            }
        }
        std::remove(fresh.c_str());
        if (g_stop.load()) {
            say("cancelled");
            return kNothing;
        }
        say(written ? problem : "the card cannot be written");
        return written ? kFailed : kNoSpace;
    }

    void work(void (*job)()) {
        g_working.store(true);
        std::thread([job] {
            bar_nx_place_thread("BAR Update");
            try {
                job();
            } catch (const std::exception& e) {
                say(std::string("given up: ") + e.what());
                if (g_state.load() != kNothing) g_state.store(kFailed);
            }
            g_working.store(false);
        }).detach();
    }
}

void bar::nx::update_look(const char* program) {
#if defined(BAR_HOSTTEST)
    program = std::getenv("BAR_HOSTTEST_NRO");
#endif
    if (settings().update_check == 0) return say("switched off in settings.ini");
    g_program = program != nullptr ? program : "";
    // From a computer (nxlink) or from another loader there may be no file to replace.
    if (g_program.compare(0, 6, "sdmc:/") != 0 || g_program.size() < 11 || g_program.compare(g_program.size() - 4, 4, ".nro") != 0 || size_of(g_program) < 0) {
        return say("this program is no file on the card, not looking");
    }
    work(look);
}

bool bar::nx::update_wants_restart() { return g_state.load() == kPlaced && g_said.load() && !g_working.load(); }
void bar::nx::update_settle() {
    if (g_moving.try_lock_for(std::chrono::seconds(3))) g_moving.unlock();
}
const std::string& bar::nx::update_program() { return g_program; }

// ---- The folder of 1.1.9 and before -------------------------------------------------------------
const char* bar::nx::adopt_old_data_dir(const char* program, std::string& note) {
    namespace fs = std::filesystem;
    static const std::string kOld = "sdmc:/switch/BeetleAdventureRacing";
    static std::string moved;
#if defined(BAR_HOSTTEST)
    program = std::getenv("BAR_HOSTTEST_NRO");
#endif
    std::error_code ec;
    if (!fs::is_directory(kOld, ec)) return program;
    const fs::path now = data_dir();
    if (!fs::exists(now, ec)) {
        fs::rename(kOld, now, ec);
        if (ec) {      // everything stays usable where it is, and the next start tries again
            data_dir_ref() = kOld;
            note = kOld + " cannot be renamed (" + ec.message() + "), using it as it is";
            return program;
        }
        note = kOld + " is now " + now.string();
    } else {
        // Both are there: the new program was copied by hand. What the new folder does not have yet moves over.
        std::vector<fs::path> entries;
        for (const auto& entry : fs::directory_iterator(kOld, ec)) entries.push_back(entry.path());
        int count = 0;
        for (const fs::path& from : entries) {
            const fs::path to = now / from.filename();
            if (fs::exists(to, ec)) continue;
            fs::rename(from, to, ec);
            if (!ec) count++;
        }
        fs::remove(kOld, ec);       // only when nothing is left in it
        if (count > 0) note = std::to_string(count) + " files and folders moved from " + kOld + " to " + now.string();
    }
    // The program may have moved with the rest: the updater and the restart need to know where it is.
    if (program != nullptr && strncasecmp(program, (kOld + "/").c_str(), kOld.size() + 1) == 0 && !fs::exists(program, ec)) {
        const std::string there = now.string() + (program + kOld.size());
        if (fs::exists(there, ec)) {
            moved = there;
            program = moved.c_str();
#if defined(BAR_HOSTTEST)
            setenv("BAR_HOSTTEST_NRO", program, 1);
#else
            chdir(now.c_str());
#endif
        }
    }
    return program;
}

// src/main/bar_menus.cpp, on the game's thread.
extern "C" int bar_nx_update_state() { return g_state.load(); }
extern "C" int bar_nx_update_percent() { return g_percent.load(); }
extern "C" int bar_nx_update_megabytes() {
    const std::lock_guard lock{g_mutex};
    return (int)((g_offer.size + 500000) / 1000000);
}
extern "C" void bar_nx_update_version(char* text, int size) {
    const std::lock_guard lock{g_mutex};
    std::snprintf(text, (size_t)size, "%s", g_offer.version.c_str());
}
// 0 yes, 1 stop the download, 2 not now, 3 never this one, 4 the page has said that the game starts again.
extern "C" void bar_nx_update_answer(int answer) {
    const int state = g_state.load();
    if (answer == 0 && (state == kThere || state == kFailed || state == kNoSpace)) {
        if (g_working.load()) return g_state.store(kFailed);        // one that was cancelled has not noticed yet
        g_stop.store(false);
        g_percent.store(0);
        g_state.store(kLoading);
        work([] { g_state.store(fetch()); });
    } else if (answer == 4) {
        g_said.store(true);
    } else if (answer == 1 && state == kLoading) {
        g_stop.store(true);
    } else if ((answer == 2 || answer == 3) && (state == kThere || state == kFailed || state == kNoSpace)) {
        if (answer == 3) {
            const std::lock_guard lock{g_mutex};
            bar::nx::refuse_update(g_offer.version);
        }
        g_state.store(kNothing);
    }
}
