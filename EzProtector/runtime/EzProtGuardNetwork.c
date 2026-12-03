#include "EzProtectorRuntime.h"
#include "EzProtectorPlatform.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EzProtGuardNode
{
    const uint8_t *target;
    size_t size;
    uint32_t masked_crc32c;
    uint32_t mask_seed;
    const uint8_t *encrypted_repair_patch;
    int allow_repair;
} EzProtGuardNode;

typedef struct EzProtVtableRecord
{
    void *const *vtable_ptr;
    uint32_t slot_count;
    uint32_t masked_crc32c;
    uint32_t mask;
    uintptr_t module_base;
    size_t module_size;
} EzProtVtableRecord;

#define EZPROT_MAX_VTABLES 64U
static EzProtVtableRecord g_vtables[EZPROT_MAX_VTABLES];
static size_t g_vtable_count = 0U;

int __ezprot_eval_guard_node(const EzProtGuardNode *node)
{
    if (!node || !node->target || node->size == 0U)
    {
        return EZPROT_ERR_INVALID_ARG;
    }
    const uint32_t expected = node->masked_crc32c ^ node->mask_seed;
    const uint32_t actual = __ezprot_crc32c(node->target, node->size);
    if (actual == expected)
    {
        return EZPROT_OK;
    }
    if (node->allow_repair && node->encrypted_repair_patch)
    {
        const EzProtPlatformOps *ops = __ezprot_get_platform_ops();
        uint32_t old_prot = 0U;
        if (ops && ops->protect_memory &&
            ops->protect_memory((uintptr_t)node->target, node->size, 0x40U /* RWX */, &old_prot) == 0)
        {
            uint8_t *dst = (uint8_t *)(uintptr_t)node->target;
            for (size_t i = 0U; i < node->size; ++i)
            {
                dst[i] = (uint8_t)(node->encrypted_repair_patch[i] ^ (uint8_t)((node->mask_seed >> ((i & 3U) * 8U)) & 0xFFU));
            }
            ops->protect_memory((uintptr_t)node->target, node->size, old_prot ? old_prot : 0x20U, NULL);
            return EZPROT_OK;
        }
    }
    return EZPROT_ERR_TAMPER;
}

int __ezprot_register_vtable(
    void *const *vtable_ptr, uint32_t slot_count, uint32_t masked_crc32c, uint32_t mask, uintptr_t mod_base, size_t mod_size)
{
    if (!vtable_ptr || slot_count == 0U || g_vtable_count >= EZPROT_MAX_VTABLES)
    {
        return -1;
    }
    EzProtVtableRecord *rec = &g_vtables[g_vtable_count++];
    rec->vtable_ptr = vtable_ptr;
    rec->slot_count = slot_count;
    rec->masked_crc32c = masked_crc32c;
    rec->mask = mask;
    rec->module_base = mod_base;
    rec->module_size = mod_size;
    return 0;
}

int __ezprot_audit_vtables(void)
{
    int failures = 0;
    for (size_t i = 0U; i < g_vtable_count; ++i)
    {
        const EzProtVtableRecord *rec = &g_vtables[i];
        const uint32_t actual = __ezprot_crc32c((const uint8_t *)rec->vtable_ptr, (size_t)rec->slot_count * sizeof(void *));
        if ((actual ^ rec->mask) != rec->masked_crc32c)
        {
            ++failures;
            continue;
        }
        if (rec->module_base != 0U && rec->module_size != 0U)
        {
            for (uint32_t s = 0U; s < rec->slot_count; ++s)
            {
                const uintptr_t fn_addr = (uintptr_t)rec->vtable_ptr[s];
                if (fn_addr < rec->module_base || fn_addr >= rec->module_base + rec->module_size)
                {
                    ++failures;
                    break;
                }
            }
        }
    }
    return failures;
}

/* REQ-INT-01: 4 KB sliding-window PE/ELF normalizer with 8-byte relocation overlap tail. */
uint32_t __ezprot_normalize_and_crc32c(const uint8_t *image_bytes, size_t len, int64_t reloc_delta, const size_t *reloc_offsets, size_t reloc_count)
{
    uint8_t window[4096U + 8U];
    uint32_t crc = 0xFFFFFFFFU;
    size_t pos = 0U;
    size_t r_idx = 0U;

    while (pos < len)
    {
        const size_t chunk = (pos + 4096U <= len) ? 4096U : (len - pos);
        for (size_t i = 0U; i < chunk; ++i)
        {
            window[i] = image_bytes[pos + i];
        }
        while (r_idx < reloc_count && reloc_offsets[r_idx] < pos + chunk)
        {
            const size_t off = reloc_offsets[r_idx];
            if (off >= pos && off + 8U <= pos + chunk)
            {
                uint64_t val = 0ULL;
                for (size_t b = 0U; b < 8U; ++b)
                {
                    val |= ((uint64_t)window[off - pos + b]) << (b * 8U);
                }
                val = (uint64_t)((int64_t)val - reloc_delta);
                for (size_t b = 0U; b < 8U; ++b)
                {
                    window[off - pos + b] = (uint8_t)((val >> (b * 8U)) & 0xFFU);
                }
            }
            ++r_idx;
        }
        crc ^= __ezprot_crc32c(window, chunk);
        pos += chunk;
    }
    return crc;
}

#ifdef __cplusplus
}
#endif
