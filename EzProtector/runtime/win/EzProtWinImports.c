#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern uint64_t __ezprot_fnv1a64(const uint8_t *data, size_t len);

/* REQ-IMP-01: Resolve export by FNV-1a-64 hash over PEB.Ldr (InMemoryOrderModuleList). */
void *__ezprot_win_resolve_api_by_hash(uint64_t module_hash, uint64_t proc_hash)
{
    const PEB *peb = (const PEB *)__readgsqword(0x60);
    if (!peb || !peb->Ldr)
    {
        return NULL;
    }
    const LIST_ENTRY *head = &peb->Ldr->InMemoryOrderModuleList;
    for (const LIST_ENTRY *cur = head->Flink; cur && cur != head; cur = cur->Flink)
    {
        const LDR_DATA_TABLE_ENTRY *entry = CONTAINING_RECORD(cur, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks);
        if (!entry->DllBase || !entry->FullDllName.Buffer)
        {
            continue;
        }
        /* Extract basename in lowercase ASCII for FNV-1a-64 comparison. */
        const WCHAR *wname = entry->FullDllName.Buffer;
        const size_t wlen = entry->FullDllName.Length / sizeof(WCHAR);
        size_t start = 0U;
        for (size_t i = 0U; i < wlen; ++i)
        {
            if (wname[i] == L'\\' || wname[i] == L'/')
            {
                start = i + 1U;
            }
        }
        char ascii_name[128];
        size_t n = 0U;
        for (size_t i = start; i < wlen && n + 1U < sizeof(ascii_name); ++i)
        {
            WCHAR c = wname[i];
            if (c >= L'A' && c <= L'Z')
            {
                c = (WCHAR)(c - L'A' + L'a');
            }
            ascii_name[n++] = (char)(c & 0x7FU);
        }
        if (module_hash != 0ULL && __ezprot_fnv1a64((const uint8_t *)ascii_name, n) != module_hash)
        {
            continue;
        }

        const uint8_t *base = (const uint8_t *)entry->DllBase;
        const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        {
            continue;
        }
        const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
        {
            continue;
        }
        const IMAGE_DATA_DIRECTORY *exp_dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (exp_dir->VirtualAddress == 0U || exp_dir->Size == 0U)
        {
            continue;
        }
        const IMAGE_EXPORT_DIRECTORY *exp = (const IMAGE_EXPORT_DIRECTORY *)(base + exp_dir->VirtualAddress);
        const uint32_t *names = (const uint32_t *)(base + exp->AddressOfNames);
        const uint16_t *ordinals = (const uint16_t *)(base + exp->AddressOfNameOrdinals);
        const uint32_t *funcs = (const uint32_t *)(base + exp->AddressOfFunctions);

        for (DWORD i = 0U; i < exp->NumberOfNames; ++i)
        {
            const char *fn_name = (const char *)(base + names[i]);
            size_t fn_len = 0U;
            while (fn_name[fn_len] != '\0')
            {
                ++fn_len;
            }
            if (__ezprot_fnv1a64((const uint8_t *)fn_name, fn_len) == proc_hash)
            {
                const uint32_t rva = funcs[ordinals[i]];
                return (void *)(base + rva);
            }
        }
    }
    return NULL;
}

/* REQ-IMP-02: 7-pattern prologue detour scanner. Returns 1 if hooked, 0 if clean. */
int __ezprot_scan_prologue_detour(const uint8_t *code, size_t len)
{
    if (!code || len < 6U)
    {
        return 0;
    }
    /* 1. 0xE9 rel32 jmp */
    if (code[0] == 0xE9U)
    {
        return 1;
    }
    /* 2. FF 25 xx xx xx xx (jmp [rip+disp32]) */
    if (code[0] == 0xFFU && code[1] == 0x25U)
    {
        return 1;
    }
    /* 3. 50 48 B8 .. C3 (push rax; movabs rax, imm64; ret) */
    if (len >= 12U && code[0] == 0x50U && code[1] == 0x48U && code[2] == 0xB8U && code[11] == 0xC3U)
    {
        return 1;
    }
    /* 4. 48 B8 .. FF E0 (movabs rax, imm64; jmp rax) */
    if (len >= 12U && code[0] == 0x48U && code[1] == 0xB8U && code[10] == 0xFFU && code[11] == 0xE0U)
    {
        return 1;
    }
    /* 5. 68 imm32 C3 (push imm32; ret) */
    if (code[0] == 0x68U && code[5] == 0xC3U)
    {
        return 1;
    }
    /* 6. E8 00 00 00 00 (call +0) */
    if (code[0] == 0xE8U && code[1] == 0x00U && code[2] == 0x00U && code[3] == 0x00U && code[4] == 0x00U)
    {
        return 1;
    }
    /* 7. EB rel8 (short trampoline) */
    if (code[0] == 0xEBU)
    {
        return 1;
    }
    return 0;
}

int __ezprot_win_verify_module_range(uintptr_t addr, const char *module_name)
{
    HMODULE mod = GetModuleHandleA(module_name);
    if (!mod)
    {
        return 0;
    }
    const uint8_t *base = (const uint8_t *)mod;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return 0;
    }
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    const uintptr_t start = (uintptr_t)base;
    const uintptr_t end = start + (uintptr_t)nt->OptionalHeader.SizeOfImage;
    return (addr >= start && addr < end) ? 1 : 0;
}

int __ezprot_win_audit_critical_apis(void)
{
    static const char *const k_ntdll_apis[] = {
        "NtOpenFile", "NtGetContextThread", "NtQuerySystemInformation", "NtClose"
    };
    static const char *const k_k32_apis[] = { "LoadLibraryExW", "IsDebuggerPresent" };

    int hooked = 0;
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    for (size_t i = 0U; i < sizeof(k_ntdll_apis) / sizeof(k_ntdll_apis[0]); ++i)
    {
        const uint8_t *p = ntdll ? (const uint8_t *)GetProcAddress(ntdll, k_ntdll_apis[i]) : NULL;
        if (p && __ezprot_scan_prologue_detour(p, 16U))
        {
            ++hooked;
        }
    }
    for (size_t i = 0U; i < sizeof(k_k32_apis) / sizeof(k_k32_apis[0]); ++i)
    {
        const uint8_t *p = k32 ? (const uint8_t *)GetProcAddress(k32, k_k32_apis[i]) : NULL;
        if (p && __ezprot_scan_prologue_detour(p, 16U))
        {
            ++hooked;
        }
    }
    return hooked;
}

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
