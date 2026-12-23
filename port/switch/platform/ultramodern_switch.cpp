// platform/ultramodern_switch.cpp - ultramodern's per-platform thread hooks for Horizon.
//
// lib/N64ModernRuntime/ultramodern/src/threads.cpp only implements set_native_thread_name and
// set_native_thread_priority for Windows, Linux and macOS. On the Switch the name decides the CPU
// core and the priority maps to a Horizon priority (platform/threads_switch.c).
#include <string>

#include "ultramodern/ultramodern.hpp"

extern "C" void bar_nx_place_thread(const char* name);
extern "C" void bar_nx_set_thread_priority(int level);

void ultramodern::set_native_thread_name(const std::string& name) {
    bar_nx_place_thread(name.c_str());
}

void ultramodern::set_native_thread_priority(ThreadPriority pri) {
    bar_nx_set_thread_priority(static_cast<int>(pri));
}
