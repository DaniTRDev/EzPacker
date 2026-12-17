#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <emmintrin.h>
#include <psapi.h>
#include <stddef.h>
#include <stdint.h>
#include "../EzProtectorPlatform.h"

#ifdef __cplusplus
extern "C" {
#endif

extern void ezprot_win_hard_abort(void);

static const EzProtPlatformOps *g_test_ops = NULL;

/* REQ-MEM-04: PEB-derived per-process runtime entropy key (bit-rotated & byteswapped). */
uint64_t __ezprot_get_runtime_entropy_key(void)
{
    uint64_t peb = (uint64_t)__readgsqword(0x60);
    peb = (peb << 19) | (peb >> (64U - 19U));
    peb = ((peb & 0x00FF00FF00FF00FFULL) << 8) | ((peb & 0xFF00FF00FF00FF00ULL) >> 8);
    return peb ^ 0xA5A55A5A3C3CC3C3ULL;
}

/* REQ-MEM-01: SSE2 64-byte block decryption using _mm_sub_epi8. */
void __ezprot_win_sse2_decrypt_page(uint8_t *dst_scratch, const uint8_t *enc_page, size_t len, uint8_t page_key)
{
    const __m128i kvec = _mm_set1_epi8((char)page_key);
    size_t i = 0U;
    for (; i + 64U <= len; i += 64U)
    {
        __m128i b0 = _mm_loadu_si128((const __m128i *)(enc_page + i));
        __m128i b1 = _mm_loadu_si128((const __m128i *)(enc_page + i + 16U));
        __m128i b2 = _mm_loadu_si128((const __m128i *)(enc_page + i + 32U));
        __m128i b3 = _mm_loadu_si128((const __m128i *)(enc_page + i + 48U));
        _mm_storeu_si128((__m128i *)(dst_scratch + i), _mm_sub_epi8(b0, kvec));
        _mm_storeu_si128((__m128i *)(dst_scratch + i + 16U), _mm_sub_epi8(b1, kvec));
        _mm_storeu_si128((__m128i *)(dst_scratch + i + 32U), _mm_sub_epi8(b2, kvec));
        _mm_storeu_si128((__m128i *)(dst_scratch + i + 48U), _mm_sub_epi8(b3, kvec));
    }
    for (; i < len; ++i)
    {
        dst_scratch[i] = (uint8_t)(enc_page[i] - page_key);
    }
}

/* Opt-in VEH page crypto state (REQ-MEM-01). */
typedef struct EzProtVehVault
{
    uint8_t *exec_space;   /* Allocation 1: initialized PAGE_NOACCESS */
    uint8_t *scratch_buf;  /* Allocation 2: R/W scratch filled with 0xCC */
    uint8_t *enc_store;    /* Allocation 3: encrypted page store */
    size_t size;
    uint8_t page_key;
    PVOID veh_handle;
    volatile LONG lock;
} EzProtVehVault;

static EzProtVehVault g_veh_vault = { 0 };

static LONG CALLBACK ezprot_veh_page_handler(PEXCEPTION_POINTERS info)
{
    if (!info || !info->ExceptionRecord ||
        info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    /* Ignore read/write attempts (0 or 1); handle ONLY execution faults (8). */
    if (info->ExceptionRecord->NumberParameters < 2 ||
        info->ExceptionRecord->ExceptionInformation[0] != 8ULL)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const uintptr_t fault_addr = (uintptr_t)info->ExceptionRecord->ExceptionInformation[1];
    const uintptr_t base = (uintptr_t)g_veh_vault.exec_space;
    if (!base || fault_addr < base || fault_addr >= base + g_veh_vault.size)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const size_t page_offset = (fault_addr - base) & ~((size_t)0xFFFU);
    const size_t page_len = (page_offset + 4096U <= g_veh_vault.size) ? 4096U : (g_veh_vault.size - page_offset);

    while (InterlockedCompareExchange(&g_veh_vault.lock, 1, 0) != 0) {}
    __ezprot_win_sse2_decrypt_page(
        g_veh_vault.scratch_buf, g_veh_vault.enc_store + page_offset, page_len, g_veh_vault.page_key);

    DWORD old_prot = 0;
    if (VirtualProtect(g_veh_vault.exec_space + page_offset, page_len, PAGE_EXECUTE_READWRITE, &old_prot))
    {
        memcpy(g_veh_vault.exec_space + page_offset, g_veh_vault.scratch_buf, page_len);
        VirtualProtect(g_veh_vault.exec_space + page_offset, page_len, PAGE_EXECUTE_READ, &old_prot);
    }
    memset(g_veh_vault.scratch_buf, 0xCC, page_len);
    InterlockedExchange(&g_veh_vault.lock, 0);
    return EXCEPTION_CONTINUE_EXECUTION;
}

int __ezprot_win_init_veh_vault(const uint8_t *enc_pages, size_t size, uint8_t page_key)
{
    if (!enc_pages || size == 0U)
    {
        return -1;
    }
    g_veh_vault.exec_space = (uint8_t *)VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
    g_veh_vault.scratch_buf = (uint8_t *)VirtualAlloc(NULL, 4096U, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_veh_vault.enc_store = (uint8_t *)VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_veh_vault.exec_space || !g_veh_vault.scratch_buf || !g_veh_vault.enc_store)
    {
        return -1;
    }
    memset(g_veh_vault.scratch_buf, 0xCC, 4096U);
    memcpy(g_veh_vault.enc_store, enc_pages, size);
    g_veh_vault.size = size;
    g_veh_vault.page_key = page_key;
    g_veh_vault.veh_handle = AddVectoredExceptionHandler(1U, ezprot_veh_page_handler);
    return g_veh_vault.veh_handle ? 0 : -1;
}

/* REQ-MEM-03: Zero-resident trap pages checked via QueryWorkingSetEx. */
void *__ezprot_win_alloc_trap_page(size_t size)
{
    return VirtualAlloc(NULL, size ? size : 4096U, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

int __ezprot_win_check_trap_page_scanned(void *trap_page)
{
    if (!trap_page)
    {
        return 0;
    }
    PSAPI_WORKING_SET_EX_INFORMATION info;
    memset(&info, 0, sizeof(info));
    info.VirtualAddress = trap_page;
    if (!QueryWorkingSetEx(GetCurrentProcess(), &info, sizeof(info)))
    {
        return 0;
    }
    return info.VirtualAttributes.Valid ? 1 : 0;
}

/* REQ-MEM-01 macro-bounded stubs */
int __ezprot_decrypt_on_execute_enter(uintptr_t region_addr, size_t region_size)
{
    DWORD old_prot = 0;
    return VirtualProtect((LPVOID)region_addr, region_size, PAGE_EXECUTE_READ, &old_prot) ? 0 : -1;
}

int __ezprot_decrypt_on_execute_leave(uintptr_t region_addr, size_t region_size)
{
    DWORD old_prot = 0;
    return VirtualProtect((LPVOID)region_addr, region_size, PAGE_NOACCESS, &old_prot) ? 0 : -1;
}

/* Default Windows PlatformOps implementation */
static int win_query_vmem(uintptr_t addr, EzProtMemRegionInfo *out_info)
{
    if (!out_info)
    {
        return -1;
    }
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi)) == 0)
    {
        out_info->is_valid = 0;
        return -1;
    }
    out_info->base_addr = (uintptr_t)mbi.BaseAddress;
    out_info->region_size = mbi.RegionSize;
    out_info->state = mbi.State;
    out_info->protect = mbi.Protect;
    out_info->type = mbi.Type;
    out_info->is_valid = 1;
    return 0;
}

static int win_protect_mem(uintptr_t addr, size_t size, uint32_t new_protect, uint32_t *old_protect)
{
    DWORD old_p = 0;
    BOOL ok = VirtualProtect((LPVOID)addr, size, (DWORD)new_protect, &old_p);
    if (old_protect)
    {
        *old_protect = (uint32_t)old_p;
    }
    return ok ? 0 : -1;
}

static uint64_t win_read_timing(void)
{
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return (uint64_t)li.QuadPart;
}

static int win_is_debugger(void)
{
    return IsDebuggerPresent() ? 1 : 0;
}

static int win_read_tracer(void)
{
    return 0;
}

static const EzProtPlatformOps g_win_default_ops = {
    win_query_vmem,
    win_protect_mem,
    win_read_timing,
    __ezprot_get_runtime_entropy_key,
    win_is_debugger,
    win_read_tracer,
    ezprot_win_hard_abort
};

const EzProtPlatformOps *__ezprot_get_platform_ops(void)
{
    return g_test_ops ? g_test_ops : &g_win_default_ops;
}

void __ezprot_set_test_platform_ops(const EzProtPlatformOps *ops)
{
    g_test_ops = ops;
}

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
