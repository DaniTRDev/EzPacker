#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include "../EzProtectorPlatform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* REQ-INT-03: Check for return-address spoofing gadgets (e.g., 0xFF 0x23 jmp qword ptr [rbx]). */
int __ezprot_has_spoof_gadget(const uint8_t *code, size_t len)
{
    if (!code || len < 2U)
    {
        return 0;
    }
    for (size_t i = 0U; i + 1U < len; ++i)
    {
        if (code[i] == 0xFFU && (code[i + 1U] == 0x23U || code[i + 1U] == 0x27U || code[i + 1U] == 0xE3U))
        {
            return 1;
        }
    }
    return 0;
}

/* REQ-INT-03: Full call-stack unwinding via RtlLookupFunctionEntry + RtlVirtualUnwind. */
int __ezprot_win_audit_call_stack(void)
{
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);

    CONTEXT ctx;
    RtlCaptureContext(&ctx);

    const EzProtPlatformOps *ops = __ezprot_get_platform_ops();
    int unbacked_frames = 0;

    for (int frame = 0; frame < 32; ++frame)
    {
        DWORD64 img_base = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(ctx.Rip, &img_base, NULL);
        if (!rf)
        {
            break;
        }
        if (ops && ops->query_virtual_memory)
        {
            EzProtMemRegionInfo info;
            if (ops->query_virtual_memory((uintptr_t)ctx.Rip, &info) != 0 ||
                info.state != 0x1000U || info.type != 0x1000000U /* MEM_IMAGE */)
            {
                ++unbacked_frames;
            }
        }
        PVOID handler_data = NULL;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, img_base, ctx.Rip, rf, &ctx, &handler_data, &establisher, NULL);
        if (ctx.Rsp < low || ctx.Rsp >= high || ctx.Rip == 0ULL)
        {
            break;
        }
    }
    return unbacked_frames;
}

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
