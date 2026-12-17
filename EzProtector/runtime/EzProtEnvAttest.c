#include "EzProtectorPlatform.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* REQ-ENV-01 & REQ-ENV-02: Weighted consensus environment attestation with enterprise tolerance. */
uint32_t __ezprot_evaluate_environment_risk(int enterprise_tolerance)
{
    const EzProtPlatformOps *ops = __ezprot_get_platform_ops();
    uint32_t score = 0U;

    if (ops && ops->is_debugger_present && ops->is_debugger_present())
    {
        score += 80U;
    }
    if (ops && ops->read_proc_tracer_pid && ops->read_proc_tracer_pid() > 0)
    {
        score += 80U;
    }
    /* Single timing spike is advisory only in enterprise mode. */
    if (!enterprise_tolerance && ops && ops->read_timing_counter)
    {
        const uint64_t t0 = ops->read_timing_counter();
        const uint64_t t1 = ops->read_timing_counter();
        if (t1 > t0 && (t1 - t0) > 1000000ULL)
        {
            score += 20U;
        }
    }
    return score;
}

#ifdef __cplusplus
}
#endif
