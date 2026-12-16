/* Switch 2 (libounce): the dynrec's code cache in the process's JIT memory.
 * As on libnx (../switch/mman.h), code is written through jit_rw_addr and
 * runs at jit_rx_addr; switch2_jit_publish makes what was written there
 * runnable. */
#ifndef SWITCH2_MMAN_H
#define SWITCH2_MMAN_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <switch.h>
#include <kaihen.h>

#define PROT_READ 0b001
#define PROT_WRITE 0b010
#define PROT_EXEC 0b100
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20

extern Jit dynarec_jit;
extern void *jit_rx_addr;
extern u_char *jit_dynrec;
extern void *jit_rw_addr;
extern size_t jit_len;
extern bool jit_is_executable;

/* NULL where the process gets no JIT, or only the kind that unmaps the code
 * while it is written: blocks are written while others run. */
static inline void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset)
{
    Result rc;
    (void)addr; (void)prot; (void)flags; (void)fd; (void)offset;

    rc = jitCreate(&dynarec_jit, len);
    if (R_FAILED(rc))
    {
        printf("[JIT] jitCreate failed: %08X\n", (unsigned)rc);
        return NULL;
    }
    if (dynarec_jit.type != JitType_CodeMemory && dynarec_jit.rw_addr == dynarec_jit.src_addr)
    {
        printf("[JIT] no separate writable view of the code\n");
        jitClose(&dynarec_jit);
        return NULL;
    }
    jit_len = len;
    jit_rw_addr = dynarec_jit.rw_addr;
    jit_rx_addr = dynarec_jit.rx_addr;
    jit_dynrec = (u_char*)jit_rx_addr;
    jit_is_executable = true;
    return jit_rx_addr;
}

static inline int mprotect(void *addr, size_t len, int prot)
{
    (void)addr; (void)len; (void)prot;
    return 0;
}

static inline int munmap(void *addr, size_t len)
{
    (void)addr; (void)len;
    jitClose(&dynarec_jit);
    jit_is_executable = false;
    return 0;
}

/* mem is an address of the running view */
static inline void switch2_jit_publish(void *mem, size_t size)
{
    size_t offset;
    void *written;

    if (!size)
        return;
    offset = (uintptr_t)mem - (uintptr_t)jit_rx_addr;
    written = (uint8_t*)jit_rw_addr + offset;
    if (dynarec_jit.type == JitType_CodeMemory)
        armDCacheFlush(written, size);
    else
    {
        Result rc = kaihenPublishJitAlias(&dynarec_jit, offset, written, size);
        if (R_FAILED(rc))
        {
            /* what would run next is not the code that was translated */
            printf("[JIT] publishing code failed: %08X\n", (unsigned)rc);
            abort();
        }
    }
    armICacheInvalidate(mem, size);
}

#ifdef __cplusplus
};
#endif

#endif
