#if defined(__linux__)

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <stddef.h>
#include <stdint.h>
#include "../EzProtectorPlatform.h"

#ifdef __cplusplus
extern "C" {
#endif

extern void ezprot_linux_hard_abort(void);

static const EzProtPlatformOps *g_linux_test_ops = NULL;

uint64_t __ezprot_get_runtime_entropy_key(void)
{
    const unsigned long rand_ptr = getauxval(AT_RANDOM);
    uint64_t key = 0xA5A55A5A3C3CC3C3ULL;
    if (rand_ptr != 0UL)
    {
        const uint64_t *p = (const uint64_t *)(uintptr_t)rand_ptr;
        key ^= *p;
    }
    key = (key << 19) | (key >> (64U - 19U));
    return key;
}

int __ezprot_linux_harden_antidump(void)
{
    int r1 = prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    struct rlimit rl;
    rl.rlim_cur = 0;
    rl.rlim_max = 0;
    int r2 = setrlimit(RLIMIT_CORE, &rl);
    return (r1 == 0 && r2 == 0) ? 0 : -1;
}

void *__ezprot_linux_alloc_trap_page(size_t size)
{
    void *p = mmap(NULL, size ? size : 4096U, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
}

int __ezprot_linux_check_trap_page_scanned(void *trap_page)
{
    if (!trap_page)
    {
        return 0;
    }
    unsigned char vec[1] = { 0 };
    if (mincore(trap_page, 4096U, vec) != 0)
    {
        return 0;
    }
    return (vec[0] & 1U) ? 1 : 0;
}

int __ezprot_decrypt_on_execute_enter(uintptr_t region_addr, size_t region_size)
{
    return mprotect((void *)region_addr, region_size, PROT_READ | PROT_EXEC);
}

int __ezprot_decrypt_on_execute_leave(uintptr_t region_addr, size_t region_size)
{
    return mprotect((void *)region_addr, region_size, PROT_NONE);
}

static int linux_query_vmem(uintptr_t addr, EzProtMemRegionInfo *out_info)
{
    if (!out_info)
    {
        return -1;
    }
    out_info->base_addr = addr & ~((uintptr_t)0xFFFU);
    out_info->region_size = 4096U;
    out_info->state = 0x1000U;
    out_info->protect = 0x20U;
    out_info->type = 0x1000000U;
    out_info->is_valid = 1;
    return 0;
}

static int linux_protect_mem(uintptr_t addr, size_t size, uint32_t new_protect, uint32_t *old_protect)
{
    if (old_protect)
    {
        *old_protect = 0x20U;
    }
    int prot = PROT_NONE;
    if (new_protect == 0x20U) prot = PROT_READ | PROT_EXEC;
    else if (new_protect == 0x04U) prot = PROT_READ | PROT_WRITE;
    else if (new_protect == 0x40U) prot = PROT_READ | PROT_WRITE | PROT_EXEC;
    return mprotect((void *)(addr & ~((uintptr_t)0xFFFU)), size, prot);
}

static uint64_t linux_read_timing(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int linux_is_debugger(void)
{
    return 0;
}

static int linux_read_tracer(void)
{
    return 0;
}

static const EzProtPlatformOps g_linux_default_ops = {
    linux_query_vmem,
    linux_protect_mem,
    linux_read_timing,
    __ezprot_get_runtime_entropy_key,
    linux_is_debugger,
    linux_read_tracer,
    ezprot_linux_hard_abort
};

const EzProtPlatformOps *__ezprot_get_platform_ops(void)
{
    return g_linux_test_ops ? g_linux_test_ops : &g_linux_default_ops;
}

void __ezprot_set_test_platform_ops(const EzProtPlatformOps *ops)
{
    g_linux_test_ops = ops;
}

#ifdef __cplusplus
}
#endif

#endif /* __linux__ */
