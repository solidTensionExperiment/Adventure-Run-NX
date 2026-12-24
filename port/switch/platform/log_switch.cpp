// platform/log_switch.cpp - bar.log, written to the SD card by the main thread only.
//
// stdout and stderr are unbuffered, and each write went to the card from the thread that logged: the graphics
// thread every 5 s (perf: and gl:), and the game's own thread. A write to the card takes milliseconds when it is
// quick. Two streams over descriptors of one file also overwrote each other's lines on the console (bar.log of
// 2026-12-22 still had them after dup2; the file position is per descriptor there: inferred, from the lines).
// Both streams now go to a device of this file, "barlog:", which copies into a ring. The main thread moves the
// ring to the card (update_gfx, every 250 ms), and so do the end of the process and a crash. A writer that finds
// the ring full moves it itself, so no line is lost.
#include <cstdio>
#include <cstring>
#include <mutex>

#include <fcntl.h>
#include <unistd.h>

#include "platform.h"

namespace {
    constexpr size_t kRing = 64 * 1024;
    char g_ring[kRing];
    size_t g_head = 0, g_tail = 0;      // written and moved so far; the ring holds the difference
    std::mutex g_ring_lock;
    std::mutex g_file_lock;             // taken before g_ring_lock
    int g_file = -1;
    bool g_wait = false;                // false: every write goes to the card at once (before the game runs)

    size_t put(const char* data, size_t size) {
        std::lock_guard<std::mutex> lock(g_ring_lock);
        const size_t room = kRing - (g_head - g_tail), n = size < room ? size : room;
        for (size_t i = 0; i < n; i++) {
            g_ring[(g_head + i) % kRing] = data[i];
        }
        g_head += n;
        return n;
    }

    // g_file_lock held (or everything stopped, after a crash).
    void move_to_file(bool crashed) {
        char block[1024];
        for (;;) {
            size_t n = 0;
            if (!crashed) g_ring_lock.lock();
            while (n < sizeof(block) && g_tail != g_head) {
                block[n++] = g_ring[g_tail++ % kRing];
            }
            if (!crashed) g_ring_lock.unlock();
            if (n == 0) {
                return;
            }
            if (g_file >= 0 && write(g_file, block, n) < 0) {
                return;
            }
        }
    }
}

// What the device's write does.
long bar::nx::log_write(const char* data, size_t size) {
    size_t done = 0;
    while (done < size) {
        const size_t n = put(data + done, size - done);
        done += n;
        if (n == 0 || !g_wait) {
            std::lock_guard<std::mutex> lock(g_file_lock);
            move_to_file(false);
        }
    }
    return static_cast<long>(size);
}

void bar::nx::log_open(int file) { g_file = file; }

void bar::nx::log_from_main_thread() { g_wait = true; }

void bar::nx::log_flush() {
    std::lock_guard<std::mutex> lock(g_file_lock);
    move_to_file(false);
}

// The last lines, and then the file: the next start of the program renames it.
void bar::nx::log_close() {
    std::fflush(nullptr);
    std::lock_guard<std::mutex> lock(g_file_lock);
    move_to_file(true);
    if (g_file >= 0) {
        fsync(g_file);
        close(g_file);
    }
    g_file = -1;
}

// platform/crash_switch.c: the thread that crashed may hold either lock.
extern "C" void bar_nx_log_crash(void) {
    g_wait = true;
    move_to_file(true);
    if (g_file >= 0) {
        fsync(g_file);
    }
}

#if defined(__SWITCH__) && !defined(BAR_HOSTTEST)
#include <sys/iosupport.h>

namespace {
    int device_open(struct _reent*, void*, const char*, int, int) { return 0; }
    int device_close(struct _reent*, void*) { return 0; }
    ssize_t device_write(struct _reent*, void*, const char* data, size_t size) { return bar::nx::log_write(data, size); }
    devoptab_t g_device = {};
}

bool bar::nx::log_take_streams() {
    g_device.name = "barlog";
    g_device.structSize = 0;
    g_device.open_r = device_open;
    g_device.close_r = device_close;
    g_device.write_r = device_write;
    if (AddDevice(&g_device) < 0) {
        return false;
    }
    const int fd = open("barlog:log", O_WRONLY);
    if (fd < 0) {
        return false;
    }
    const bool taken = dup2(fd, STDOUT_FILENO) >= 0 && dup2(fd, STDERR_FILENO) >= 0;
    if (fd != STDOUT_FILENO && fd != STDERR_FILENO) {
        close(fd);
    }
    return taken;
}
#else
bool bar::nx::log_take_streams() { return false; }
#endif
