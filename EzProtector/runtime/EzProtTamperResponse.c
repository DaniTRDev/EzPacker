#include "EzProtectorRuntime.h"
#include "EzProtectorPlatform.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* REQ-INT-04: Covert split-encoded taint state & delayed/probabilistic tamper response. */
static volatile uint64_t g_taint_a = 0x5A3C96F012345678ULL;
static volatile uint64_t g_taint_b = 0x5A3C96F012345678ULL;
static volatile uint32_t g_taint_ticks = 0U;

void __ezprot_taint_accumulate(uint32_t signal_id, uint32_t severity_weight)
{
    const uint64_t mix = ((uint64_t)signal_id * 0x9E3779B97F4A7C15ULL) ^ ((uint64_t)severity_weight << 17);
    g_taint_a ^= mix;
    g_taint_b += severity_weight;
}

int __ezprot_taint_is_compromised(void)
{
    return (g_taint_a != g_taint_b) ? 1 : 0;
}

uint64_t __ezprot_taint_corrupt_value(uint64_t input)
{
    ++g_taint_ticks;
    if (g_taint_a != g_taint_b && (g_taint_ticks & 3U) == 0U)
    {
        return input ^ ((g_taint_a ^ g_taint_b) & 0xFFULL);
    }
    return input;
}

void __ezprot_hard_abort(void)
{
    const EzProtPlatformOps *ops = __ezprot_get_platform_ops();
    if (ops && ops->hard_abort)
    {
        ops->hard_abort();
    }
    __ezprot_tamper_trap(0xDEAD0001U);
}

#ifdef __cplusplus
}
#endif
