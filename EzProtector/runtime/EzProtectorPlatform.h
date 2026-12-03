#ifndef EZPROTECTOR_PLATFORM_H
#define EZPROTECTOR_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EzProtMemRegionInfo
{
    uintptr_t base_addr;
    size_t region_size;
    uint32_t state;   /* 0x1000 = MEM_COMMIT */
    uint32_t protect; /* 0x01=NOACCESS, 0x02=R, 0x04=RW, 0x10=X, 0x20=RX, 0x40=RWX */
    uint32_t type;    /* 0x1000000 = MEM_IMAGE, 0x20000 = MEM_PRIVATE */
    int is_valid;
} EzProtMemRegionInfo;

/**
 * Injectable OS abstraction vtable so runtime integrity, memory hardening,
 * and anti-DBI modules can be unit-tested deterministically in CI.
 */
typedef struct EzProtPlatformOps
{
    int (*query_virtual_memory)(uintptr_t addr, EzProtMemRegionInfo *out_info);
    int (*protect_memory)(uintptr_t addr, size_t size, uint32_t new_protect, uint32_t *old_protect);
    uint64_t (*read_timing_counter)(void);
    uint64_t (*get_process_entropy)(void);
    int (*is_debugger_present)(void);
    int (*read_proc_tracer_pid)(void);
    void (*hard_abort)(void);
} EzProtPlatformOps;

const EzProtPlatformOps *__ezprot_get_platform_ops(void);
void __ezprot_set_test_platform_ops(const EzProtPlatformOps *ops);

#ifdef __cplusplus
}
#endif

#endif /* EZPROTECTOR_PLATFORM_H */
