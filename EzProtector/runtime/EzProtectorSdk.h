#ifndef EZPROTECTOR_SDK_H
#define EZPROTECTOR_SDK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * REQ-MEM-04: Polymorphic Pointer and State Encryption SDK.
 * Keeps critical pointers and license flags encrypted in the heap and decrypts
 * them ephemerally on the stack/registers immediately before dereference,
 * dynamically selecting among 16 encryption variants keyed off per-process
 * runtime state (bit-rotated, byteswapped PEB on Windows; AT_RANDOM on Linux).
 */
typedef struct EzProtObfState
{
    uint64_t encoded_value;
    uint64_t salt;
    uint8_t variant; /* 0..15 */
} EzProtObfState;

uint64_t __ezprot_get_runtime_entropy_key(void);

static inline uint64_t __ezprot_rotl64(uint64_t v, unsigned r)
{
    r &= 63U;
    return r ? ((v << r) | (v >> (64U - r))) : v;
}

static inline uint64_t __ezprot_poly_transform(uint64_t val, uint64_t key, uint8_t variant, int encrypt)
{
    const uint8_t v = (uint8_t)(variant & 15U);
    const unsigned rot = (unsigned)((v * 7U + 5U) & 63U);
    if (encrypt)
    {
        uint64_t mixed = val ^ key;
        mixed = __ezprot_rotl64(mixed, rot);
        return (v & 1U) ? (mixed + (key | 1ULL)) : (mixed ^ (key * 0x9E3779B97F4A7C15ULL));
    }
    else
    {
        uint64_t unmixed = (v & 1U) ? (val - (key | 1ULL)) : (val ^ (key * 0x9E3779B97F4A7C15ULL));
        unmixed = __ezprot_rotl64(unmixed, (64U - rot) & 63U);
        return unmixed ^ key;
    }
}

static inline void __ezprot_obf_store(EzProtObfState *state, uint64_t plain_value, uint64_t salt)
{
    const uint64_t key = __ezprot_get_runtime_entropy_key() ^ salt;
    state->salt = salt;
    state->variant = (uint8_t)((key ^ (salt >> 8)) & 15U);
    state->encoded_value = __ezprot_poly_transform(plain_value, key, state->variant, 1);
}

static inline uint64_t __ezprot_obf_load(const EzProtObfState *state)
{
    const uint64_t key = __ezprot_get_runtime_entropy_key() ^ state->salt;
    return __ezprot_poly_transform(state->encoded_value, key, state->variant, 0);
}

/* REQ-MEM-01: Macro-bounded Decrypt_On_Execute markers (opt-in profile). */
int __ezprot_decrypt_on_execute_enter(uintptr_t region_addr, size_t region_size);
int __ezprot_decrypt_on_execute_leave(uintptr_t region_addr, size_t region_size);

#define EZPROT_DECRYPT_ON_EXECUTE_BEGIN(addr, sz) __ezprot_decrypt_on_execute_enter((uintptr_t)(addr), (size_t)(sz))
#define EZPROT_DECRYPT_ON_EXECUTE_END(addr, sz)   __ezprot_decrypt_on_execute_leave((uintptr_t)(addr), (size_t)(sz))

/* REQ-INT-05: External Defense Interface Against Hypervisors (Telemetry & Attestation). */
typedef struct EzProtAttestationReport
{
    uint64_t sequence_number;
    uint64_t rolling_integrity_digest;
    uint64_t rdtsc_nop_delta;
    uint64_t rdtsc_cpuid_delta;
    uint32_t anomaly_flags;
    uint8_t nonce_hmac_sha256[32];
} EzProtAttestationReport;

typedef void (*EzProtTelemetryCallback)(const EzProtAttestationReport *report, void *user_ctx);
void __ezprot_register_telemetry_hook(EzProtTelemetryCallback cb, void *user_ctx);
int __ezprot_collect_attestation(const uint8_t *nonce, size_t nonce_len, EzProtAttestationReport *out_report);

#ifdef __cplusplus
}
#endif

#endif /* EZPROTECTOR_SDK_H */
