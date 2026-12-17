#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum EzProtSyscallVerdict
{
    EZPROT_SYSCALL_CLEAN = 0,
    EZPROT_SYSCALL_RAW_DIRECT = 1,
    EZPROT_SYSCALL_RETURN_MISMATCH = 2,
    EZPROT_SYSCALL_UNKNOWN = 3
} EzProtSyscallVerdict;

typedef struct EzProtSyscallStubEntry
{
    uintptr_t stub_addr;
    uintptr_t ret_addr;
    uint32_t ssn;
} EzProtSyscallStubEntry;

#define EZPROT_MAX_SYSCALL_STUBS 1024U
static EzProtSyscallStubEntry g_syscall_catalog[EZPROT_MAX_SYSCALL_STUBS];
static size_t g_syscall_catalog_count = 0U;
static uintptr_t g_ntdll_base = 0U;
static size_t g_ntdll_size = 0U;
static uintptr_t g_win32u_base = 0U;
static size_t g_win32u_size = 0U;
static const void *g_indirect_syscall_gadget = NULL;
static volatile uint32_t g_verdict_counts[4] = { 0 };

/* Static atomic per-TID anti-recursion table (not trusting TEB->InstrumentationCallbackDisabled). */
#define EZPROT_TID_SLOTS 256U
static volatile LONG g_active_tids[EZPROT_TID_SLOTS] = { 0 };

extern uint64_t ezprot_win_indirect_syscall(
    uint32_t ssn, const void *gadget, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4);
extern void ezprot_win_instrumentation_thunk(void);

static int ezprot_try_enter_tid_guard(DWORD tid)
{
    const size_t start = (size_t)(tid ^ (tid >> 8)) & (EZPROT_TID_SLOTS - 1U);
    for (size_t i = 0U; i < EZPROT_TID_SLOTS; ++i)
    {
        const size_t idx = (start + i) & (EZPROT_TID_SLOTS - 1U);
        const LONG cur = g_active_tids[idx];
        if (cur == (LONG)tid)
        {
            return 0; /* Already inside callback on this thread. */
        }
        if (cur == 0 && InterlockedCompareExchange(&g_active_tids[idx], (LONG)tid, 0) == 0)
        {
            return 1;
        }
    }
    return 0;
}

static void ezprot_leave_tid_guard(DWORD tid)
{
    const size_t start = (size_t)(tid ^ (tid >> 8)) & (EZPROT_TID_SLOTS - 1U);
    for (size_t i = 0U; i < EZPROT_TID_SLOTS; ++i)
    {
        const size_t idx = (start + i) & (EZPROT_TID_SLOTS - 1U);
        if (g_active_tids[idx] == (LONG)tid)
        {
            InterlockedExchange(&g_active_tids[idx], 0);
            return;
        }
    }
}

static void ezprot_scan_module_syscalls(HMODULE mod, uintptr_t *out_base, size_t *out_size)
{
    if (!mod)
    {
        return;
    }
    const uint8_t *base = (const uint8_t *)mod;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return;
    }
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
    {
        return;
    }
    *out_base = (uintptr_t)base;
    *out_size = nt->OptionalHeader.SizeOfImage;

    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s)
    {
        if (!(sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE))
        {
            continue;
        }
        const uint8_t *code = base + sec[s].VirtualAddress;
        const size_t len = sec[s].Misc.VirtualSize;
        for (size_t i = 0U; i + 16U <= len; ++i)
        {
            /* Match `mov r10, rcx; mov eax, imm32` (4C 8B D1 B8 xx xx xx xx) */
            if (code[i] == 0x4CU && code[i + 1] == 0x8BU && code[i + 2] == 0xD1U && code[i + 3] == 0xB8U)
            {
                const uint32_t ssn = *(const uint32_t *)(code + i + 4U);
                for (size_t j = i + 8U; j + 3U <= i + 24U && j + 3U <= len; ++j)
                {
                    if (code[j] == 0x0FU && code[j + 1] == 0x05U && code[j + 2] == 0xC3U) /* syscall; ret */
                    {
                        if (!g_indirect_syscall_gadget)
                        {
                            g_indirect_syscall_gadget = (const void *)(code + j);
                        }
                        if (g_syscall_catalog_count < EZPROT_MAX_SYSCALL_STUBS)
                        {
                            EzProtSyscallStubEntry *e = &g_syscall_catalog[g_syscall_catalog_count++];
                            e->stub_addr = (uintptr_t)(code + i);
                            e->ret_addr = (uintptr_t)(code + j + 2U);
                            e->ssn = ssn;
                        }
                        break;
                    }
                }
            }
        }
    }
}

void __ezprot_win_build_syscall_catalog(void)
{
    g_syscall_catalog_count = 0U;
    g_indirect_syscall_gadget = NULL;
    ezprot_scan_module_syscalls(GetModuleHandleA("ntdll.dll"), &g_ntdll_base, &g_ntdll_size);
    ezprot_scan_module_syscalls(GetModuleHandleA("win32u.dll"), &g_win32u_base, &g_win32u_size);
}

const void *__ezprot_win_get_syscall_gadget(void)
{
    if (!g_indirect_syscall_gadget)
    {
        __ezprot_win_build_syscall_catalog();
    }
    return g_indirect_syscall_gadget;
}

uint32_t __ezprot_win_find_ssn(const char *nt_name)
{
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (!ntdll || !nt_name)
    {
        return 0xFFFFFFFFU;
    }
    const uint8_t *fn = (const uint8_t *)GetProcAddress(ntdll, nt_name);
    if (!fn)
    {
        return 0xFFFFFFFFU;
    }
    if (fn[0] == 0x4CU && fn[1] == 0x8BU && fn[2] == 0xD1U && fn[3] == 0xB8U)
    {
        return *(const uint32_t *)(fn + 4U);
    }
    return 0xFFFFFFFFU;
}

int __ezprot_win_classify_syscall_return(uintptr_t r10_ret_addr, int has_known_ssn, uint32_t expected_ssn, uint32_t actual_ssn)
{
    const int in_ntdll = (g_ntdll_base != 0U && r10_ret_addr >= g_ntdll_base && r10_ret_addr < g_ntdll_base + g_ntdll_size);
    const int in_win32u = (g_win32u_base != 0U && r10_ret_addr >= g_win32u_base && r10_ret_addr < g_win32u_base + g_win32u_size);
    if (!in_ntdll && !in_win32u)
    {
        return EZPROT_SYSCALL_RAW_DIRECT;
    }
    if (has_known_ssn && expected_ssn != actual_ssn)
    {
        return EZPROT_SYSCALL_RETURN_MISMATCH;
    }
    for (size_t i = 0U; i < g_syscall_catalog_count; ++i)
    {
        if (g_syscall_catalog[i].ret_addr == r10_ret_addr)
        {
            return EZPROT_SYSCALL_CLEAN;
        }
    }
    return EZPROT_SYSCALL_UNKNOWN;
}

void ezprot_win_on_instrumentation_return(uintptr_t r10_ret_addr, uint64_t rax_val)
{
    (void)rax_val;
    const DWORD tid = GetCurrentThreadId();
    if (!ezprot_try_enter_tid_guard(tid))
    {
        return;
    }
    const int verdict = __ezprot_win_classify_syscall_return(r10_ret_addr, 0, 0U, 0U);
    if (verdict >= 0 && verdict < 4)
    {
        InterlockedIncrement((volatile LONG *)&g_verdict_counts[verdict]);
    }
    ezprot_leave_tid_guard(tid);
}

int __ezprot_win_enable_instrumentation_callback(int enable)
{
    if (!g_indirect_syscall_gadget)
    {
        __ezprot_win_build_syscall_catalog();
    }
    const uint32_t ssn = __ezprot_win_find_ssn("NtSetInformationProcess");
    const void *gadget = __ezprot_win_get_syscall_gadget();
    if (ssn == 0xFFFFFFFFU || !gadget)
    {
        return -1;
    }
    typedef struct PROCESS_INSTRUMENTATION_CALLBACK_INFO
    {
        ULONG Version;
        ULONG Reserved;
        PVOID Callback;
    } PROCESS_INSTRUMENTATION_CALLBACK_INFO;

    PROCESS_INSTRUMENTATION_CALLBACK_INFO info;
    info.Version = 0U;
    info.Reserved = 0U;
    info.Callback = enable ? (PVOID)&ezprot_win_instrumentation_thunk : NULL;

    const uint64_t status = ezprot_win_indirect_syscall(
        ssn,
        gadget,
        (uint64_t)(uintptr_t)GetCurrentProcess(),
        (uint64_t)0x28U, /* ProcessInstrumentationCallback */
        (uint64_t)(uintptr_t)&info,
        (uint64_t)sizeof(info));
    return (status == 0ULL) ? 0 : -1;
}

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
