#if defined(__linux__)

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <link.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

/* REQ-IMP-02: 7-pattern prologue detour scanner. Returns 1 if hooked, 0 if clean. */
int __ezprot_scan_prologue_detour(const uint8_t *code, size_t len)
{
    if (!code || len < 6U)
    {
        return 0;
    }
    if (code[0] == 0xE9U) return 1;
    if (code[0] == 0xFFU && code[1] == 0x25U) return 1;
    if (len >= 12U && code[0] == 0x50U && code[1] == 0x48U && code[2] == 0xB8U && code[11] == 0xC3U) return 1;
    if (len >= 12U && code[0] == 0x48U && code[1] == 0xB8U && code[10] == 0xFFU && code[11] == 0xE0U) return 1;
    if (code[0] == 0x68U && code[5] == 0xC3U) return 1;
    if (code[0] == 0xE8U && code[1] == 0x00U && code[2] == 0x00U && code[3] == 0x00U && code[4] == 0x00U) return 1;
    if (code[0] == 0xEBU) return 1;
    return 0;
}

int __ezprot_linux_has_ld_preload(void)
{
    const char *p = getenv("LD_PRELOAD");
    return (p && p[0] != '\0') ? 1 : 0;
}

#ifdef __cplusplus
}
#endif

#endif /* __linux__ */
