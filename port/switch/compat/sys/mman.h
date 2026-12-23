// compat/sys/mman.h - <sys/mman.h> for Horizon (Nintendo Switch homebrew).
//
// newlib on Horizon has no virtual-memory API. Anonymous mappings become zeroed, page-aligned heap
// blocks (platform/mman_switch.c); PROT_* flags are accepted and ignored (no guard pages, no W^X).
// That is all the vendored code needs: sljit's allocator (only reached when a mod is JIT-compiled,
// which this port never does) and nothing else at run time. RDRAM itself is allocated directly in
// librecomp's recomp::start().
//
// Adapted from DK64Recomp-NX (https://github.com/Trinalord777/DK64Recomp-NX, GPL-3.0).
#ifndef BAR_SWITCH_SYS_MMAN_H
#define BAR_SWITCH_SYS_MMAN_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROT_NONE     0x0
#define PROT_READ     0x1
#define PROT_WRITE    0x2
#define PROT_EXEC     0x4
#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_ANON      0x20
#define MAP_ANONYMOUS MAP_ANON
#define MAP_FAILED    ((void*)-1)

void* mmap(void* addr, size_t length, int prot, int flags, int fd, off_t offset);
int munmap(void* addr, size_t length);
int mprotect(void* addr, size_t length, int prot);

#ifdef __cplusplus
}
#endif

#endif
