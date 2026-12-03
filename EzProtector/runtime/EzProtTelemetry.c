#include "EzProtectorRuntime.h"
#include "EzProtectorPlatform.h"
#include "EzProtectorSdk.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

static EzProtTelemetryCallback g_telemetry_cb = NULL;
static void *g_telemetry_user_ctx = NULL;
static volatile uint64_t g_seq_num = 0ULL;

void __ezprot_register_telemetry_hook(EzProtTelemetryCallback cb, void *user_ctx)
{
    g_telemetry_cb = cb;
    g_telemetry_user_ctx = user_ctx;
}

int __ezprot_collect_attestation(const uint8_t *nonce, size_t nonce_len, EzProtAttestationReport *out_report)
{
    if (!out_report)
    {
        return -1;
    }
    const EzProtPlatformOps *ops = __ezprot_get_platform_ops();
    const uint64_t t0 = (ops && ops->read_timing_counter) ? ops->read_timing_counter() : 0ULL;
    volatile uint64_t sink = 0ULL;
    for (int i = 0; i < 16; ++i)
    {
        sink += (uint64_t)i;
    }
    (void)sink;
    const uint64_t t1 = (ops && ops->read_timing_counter) ? ops->read_timing_counter() : 0ULL;

    out_report->sequence_number = ++g_seq_num;
    out_report->rdtsc_nop_delta = (t1 >= t0) ? (t1 - t0) : 0ULL;
    out_report->rdtsc_cpuid_delta = out_report->rdtsc_nop_delta;
    out_report->rolling_integrity_digest = __ezprot_fnv1a64((const uint8_t *)&out_report->sequence_number, sizeof(uint64_t));
    out_report->anomaly_flags = 0U;

    if (nonce && nonce_len > 0U)
    {
        __ezprot_sha256(nonce, nonce_len, out_report->nonce_hmac_sha256);
    }
    else
    {
        for (size_t i = 0U; i < 32U; ++i)
        {
            out_report->nonce_hmac_sha256[i] = 0U;
        }
    }

    if (g_telemetry_cb)
    {
        g_telemetry_cb(out_report, g_telemetry_user_ctx);
    }
    return 0;
}

#ifdef __cplusplus
}
#endif
