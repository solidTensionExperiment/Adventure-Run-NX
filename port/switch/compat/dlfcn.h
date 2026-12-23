// compat/dlfcn.h - <dlfcn.h> for Horizon (Nintendo Switch homebrew).
//
// Homebrew is linked statically and Horizon has no dynamic loader, so dlopen() always fails: the
// librecomp mod loader then rejects native mod libraries cleanly (BAR ships none).
//
// dlsym() is real, though. GLideN64 is built with its mupen64plus plugin API, which looks up the
// "core" functions (config store, video extension) by name at PluginStartup. platform/core_switch.cpp
// answers those lookups from a static table.
//
// Adapted from DK64Recomp-NX (https://github.com/Trinalord777/DK64Recomp-NX, GPL-3.0).
#ifndef BAR_SWITCH_DLFCN_H
#define BAR_SWITCH_DLFCN_H

#include <stddef.h>

#define RTLD_LAZY   0x00001
#define RTLD_NOW    0x00002
#define RTLD_LOCAL  0x00000
#define RTLD_GLOBAL 0x00100

#ifdef __cplusplus
extern "C" {
#endif

void* dlsym(void* handle, const char* name);

#ifdef __cplusplus
}
#endif

static inline void* dlopen(const char* path, int mode) { (void)path; (void)mode; return NULL; }
static inline int dlclose(void* handle) { (void)handle; return 0; }
static inline char* dlerror(void) { return (char*)"dynamic libraries are not supported on the Switch"; }

#endif
