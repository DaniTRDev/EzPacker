#define _GNU_SOURCE
#include <errno.h>
#include <sched.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "futex.h"

#ifndef FUTEX_WAKE_BITSET
#define FUTEX_WAKE_BITSET 10
#endif

typedef void *EZ_HANDLE;
typedef void *EZ_HMODULE;
typedef struct { void *Ptr; } EZ_SRWLOCK;
typedef struct { void *Ptr; } EZ_CONDITION_VARIABLE;
typedef struct { unsigned long dwLowDateTime; unsigned long dwHighDateTime; } EZ_FILETIME;

typedef unsigned long (__stdcall *EZ_THREAD_START_ROUTINE)(void *lpThreadParameter);
typedef int (__stdcall *PFN_WaitOnAddress)(volatile void *Address, void *CompareAddress, size_t AddressSize, unsigned long dwMilliseconds);
typedef void (__stdcall *PFN_WakeByAddressSingle)(void *Address);
typedef void (__stdcall *PFN_WakeByAddressAll)(void *Address);

#define EZ_INFINITE            0xFFFFFFFFUL
#define EZ_WAIT_MAX_MS         0xFFFFFFFEUL
#define EZ_ERROR_TIMEOUT       1460UL
#define EZ_TLS_OUT_OF_INDEXES  0xFFFFFFFFUL
#define EZ_CREATE_SUSPENDED    0x00000004UL

__declspec(dllimport) EZ_HMODULE __stdcall GetModuleHandleA(const char *lpModuleName);
__declspec(dllimport) EZ_HMODULE __stdcall LoadLibraryA(const char *lpLibFileName);
__declspec(dllimport) void *__stdcall GetProcAddress(EZ_HMODULE hModule, const char *lpProcName);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
__declspec(dllimport) void __stdcall GetSystemTimeAsFileTime(EZ_FILETIME *lpSystemTimeAsFileTime);
__declspec(dllimport) int __stdcall QueryPerformanceCounter(long long *lpPerformanceCount);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(long long *lpFrequency);
__declspec(dllimport) void __stdcall AcquireSRWLockExclusive(EZ_SRWLOCK *SRWLock);
__declspec(dllimport) void __stdcall ReleaseSRWLockExclusive(EZ_SRWLOCK *SRWLock);
__declspec(dllimport) int __stdcall SleepConditionVariableSRW(EZ_CONDITION_VARIABLE *ConditionVariable, EZ_SRWLOCK *SRWLock, unsigned long dwMilliseconds, unsigned long Flags);
__declspec(dllimport) void __stdcall WakeAllConditionVariable(EZ_CONDITION_VARIABLE *ConditionVariable);
__declspec(dllimport) EZ_HANDLE __stdcall CreateThread(void *lpThreadAttributes, size_t dwStackSize, EZ_THREAD_START_ROUTINE lpStartAddress, void *lpParameter, unsigned long dwCreationFlags, unsigned long *lpThreadId);
__declspec(dllimport) unsigned long __stdcall ResumeThread(EZ_HANDLE hThread);
__declspec(dllimport) void __stdcall ExitThread(unsigned long dwExitCode);
__declspec(dllimport) int __stdcall CloseHandle(EZ_HANDLE hObject);
__declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);
__declspec(dllimport) unsigned long __stdcall TlsAlloc(void);
__declspec(dllimport) int __stdcall TlsFree(unsigned long dwTlsIndex);
__declspec(dllimport) void *__stdcall TlsGetValue(unsigned long dwTlsIndex);
__declspec(dllimport) int __stdcall TlsSetValue(unsigned long dwTlsIndex, void *lpTlsValue);
__declspec(dllimport) void *__stdcall GetProcessHeap(void);
__declspec(dllimport) void *__stdcall HeapAlloc(void *hHeap, unsigned long dwFlags, size_t dwBytes);
__declspec(dllimport) int __stdcall HeapFree(void *hHeap, unsigned long dwFlags, void *lpMem);

extern int __set_thread_area(void *p);

/* ---- WaitOnAddress dynamic resolution + SRWLOCK/CV fallback ---- */

static PFN_WaitOnAddress g_pfn_wait_on_addr = NULL;
static PFN_WakeByAddressSingle g_pfn_wake_single = NULL;
static PFN_WakeByAddressAll g_pfn_wake_all = NULL;
static int g_synch_init_state = 0; /* 0=uninit, 1=initing, 2=ready */

static void init_synch_api(void)
{
    int state = __atomic_load_n(&g_synch_init_state, __ATOMIC_ACQUIRE);
    if (state == 2) return;

    int expected = 0;
    if (!__atomic_compare_exchange_n(&g_synch_init_state, &expected, 1,
                                    0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&g_synch_init_state, __ATOMIC_ACQUIRE) != 2) {
            /* spin briefly while another thread resolves imports */
        }
        return;
    }

    EZ_HMODULE mod = GetModuleHandleA("api-ms-win-core-synch-l1-2-0.dll");
    if (!mod) {
        mod = LoadLibraryA("api-ms-win-core-synch-l1-2-0.dll");
    }
    if (mod) {
        PFN_WaitOnAddress w = (PFN_WaitOnAddress)GetProcAddress(mod, "WaitOnAddress");
        PFN_WakeByAddressSingle ws = (PFN_WakeByAddressSingle)GetProcAddress(mod, "WakeByAddressSingle");
        PFN_WakeByAddressAll wa = (PFN_WakeByAddressAll)GetProcAddress(mod, "WakeByAddressAll");
        if (w && ws && wa) {
            g_pfn_wait_on_addr = w;
            g_pfn_wake_single = ws;
            g_pfn_wake_all = wa;
        }
    }

    __atomic_store_n(&g_synch_init_state, 2, __ATOMIC_RELEASE);
}

#define EZ_FUTEX_BUCKETS 128

typedef struct {
    EZ_SRWLOCK lock;
    EZ_CONDITION_VARIABLE cv;
} ez_futex_bucket;

static ez_futex_bucket g_futex_buckets[EZ_FUTEX_BUCKETS];

static ez_futex_bucket *futex_bucket_for(const volatile void *uaddr)
{
    uintptr_t h = (uintptr_t)uaddr >> 2;
    h ^= h >> 16;
    return &g_futex_buckets[h & (EZ_FUTEX_BUCKETS - 1)];
}

static void get_realtime_now(long long *out_sec, long *out_nsec)
{
    EZ_FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    const unsigned long long EPOCH_DIFF = 116444736000000000ULL;
    if (t < EPOCH_DIFF) {
        *out_sec = 0;
        *out_nsec = 0;
        return;
    }
    unsigned long long adj = t - EPOCH_DIFF;
    *out_sec = (long long)(adj / 10000000ULL);
    *out_nsec = (long)((adj % 10000000ULL) * 100ULL);
}

static void get_monotonic_now(long long *out_sec, long *out_nsec)
{
    long long qpc = 0, freq = 1;
    QueryPerformanceCounter(&qpc);
    QueryPerformanceFrequency(&freq);
    if (freq <= 0) freq = 1;
    *out_sec = qpc / freq;
    *out_nsec = (long)(((qpc % freq) * 1000000000LL) / freq);
}

static int compute_timeout_ms(int op, int is_abs, const struct timespec *ts, unsigned long *out_ms)
{
    if (!ts) {
        *out_ms = EZ_INFINITE;
        return 0;
    }
    if (ts->tv_sec < 0 || ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000L) {
        return -EINVAL;
    }

    unsigned long long ms = 0;
    if (!is_abs) {
        ms = (unsigned long long)ts->tv_sec * 1000ULL +
             (unsigned long long)(ts->tv_nsec + 999999L) / 1000000ULL;
    } else {
        long long now_sec = 0;
        long now_nsec = 0;
        if (op & FUTEX_CLOCK_REALTIME) {
            get_realtime_now(&now_sec, &now_nsec);
        } else {
            get_monotonic_now(&now_sec, &now_nsec);
        }
        long long dsec = (long long)ts->tv_sec - now_sec;
        long long dnsec = (long long)ts->tv_nsec - (long long)now_nsec;
        if (dnsec < 0) {
            dsec -= 1;
            dnsec += 1000000000LL;
        }
        if (dsec < 0 || (dsec == 0 && dnsec <= 0)) {
            ms = 0;
        } else {
            ms = (unsigned long long)dsec * 1000ULL +
                 (unsigned long long)(dnsec + 999999LL) / 1000000ULL;
        }
    }

    if (ms > EZ_WAIT_MAX_MS) {
        ms = EZ_WAIT_MAX_MS;
    }
    *out_ms = (unsigned long)ms;
    return 0;
}

long __ez_win32_futex(volatile int *uaddr, int op, int val,
                      const struct timespec *timeout, int *uaddr2, int val3)
{
    (void)uaddr2;
    (void)val3;
    if (!uaddr) return -EFAULT;

    init_synch_api();

    int cmd = op & ~(FUTEX_PRIVATE | FUTEX_CLOCK_REALTIME);
    switch (cmd) {
    case FUTEX_WAIT:
    case FUTEX_WAIT_BITSET: {
        int is_abs = (cmd == FUTEX_WAIT_BITSET);
        unsigned long timeout_ms = EZ_INFINITE;
        int rc = compute_timeout_ms(op, is_abs, timeout, &timeout_ms);
        if (rc < 0) return rc;

        if (__atomic_load_n(uaddr, __ATOMIC_SEQ_CST) != val) {
            return -EAGAIN;
        }
        if (timeout_ms == 0) {
            return -ETIMEDOUT;
        }

        if (g_pfn_wait_on_addr) {
            int expected = val;
            if (!g_pfn_wait_on_addr((volatile void *)uaddr, &expected, sizeof(int), timeout_ms)) {
                if (GetLastError() == EZ_ERROR_TIMEOUT) {
                    return -ETIMEDOUT;
                }
            }
            return 0;
        }

        ez_futex_bucket *b = futex_bucket_for(uaddr);
        AcquireSRWLockExclusive(&b->lock);
        if (__atomic_load_n(uaddr, __ATOMIC_SEQ_CST) != val) {
            ReleaseSRWLockExclusive(&b->lock);
            return -EAGAIN;
        }
        int ok = SleepConditionVariableSRW(&b->cv, &b->lock, timeout_ms, 0);
        unsigned long err = ok ? 0 : GetLastError();
        ReleaseSRWLockExclusive(&b->lock);
        if (!ok && err == EZ_ERROR_TIMEOUT) {
            return -ETIMEDOUT;
        }
        return 0;
    }

    case FUTEX_WAKE:
    case FUTEX_WAKE_BITSET: {
        if (val <= 0) return 0;
        if (g_pfn_wake_single && g_pfn_wake_all) {
            if (val == 1) {
                g_pfn_wake_single((void *)uaddr);
                return 1;
            }
            g_pfn_wake_all((void *)uaddr);
            return val;
        }

        ez_futex_bucket *b = futex_bucket_for(uaddr);
        AcquireSRWLockExclusive(&b->lock);
        WakeAllConditionVariable(&b->cv);
        ReleaseSRWLockExclusive(&b->lock);
        return val;
    }

    default:
        return -ENOSYS;
    }
}

/* ---- Per-thread clear_child_tid + CreateThread __clone ---- */

static unsigned long g_ctid_tls_slot = EZ_TLS_OUT_OF_INDEXES;

static unsigned long ensure_ctid_slot(void)
{
    unsigned long slot = __atomic_load_n(&g_ctid_tls_slot, __ATOMIC_ACQUIRE);
    if (slot == EZ_TLS_OUT_OF_INDEXES) {
        unsigned long alloc_slot = TlsAlloc();
        if (alloc_slot != EZ_TLS_OUT_OF_INDEXES) {
            unsigned long expected = EZ_TLS_OUT_OF_INDEXES;
            if (__atomic_compare_exchange_n(&g_ctid_tls_slot, &expected, alloc_slot,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                slot = alloc_slot;
            } else {
                TlsFree(alloc_slot);
                slot = expected;
            }
        }
    }
    return slot;
}

long __ez_win32_set_tid_address(int *tidptr)
{
    unsigned long slot = ensure_ctid_slot();
    if (slot != EZ_TLS_OUT_OF_INDEXES) {
        TlsSetValue(slot, (void *)tidptr);
    }
    return (long)GetCurrentThreadId();
}

void __ez_win32_thread_exit(int code)
{
    unsigned long slot = __atomic_load_n(&g_ctid_tls_slot, __ATOMIC_ACQUIRE);
    if (slot != EZ_TLS_OUT_OF_INDEXES) {
        int *ctid = (int *)TlsGetValue(slot);
        if (ctid) {
            TlsSetValue(slot, NULL);
            __atomic_store_n(ctid, 0, __ATOMIC_SEQ_CST);
            __ez_win32_futex((volatile int *)ctid, FUTEX_WAKE, 1, NULL, NULL, 0);
        }
    }
    ExitThread((unsigned long)code);
}

typedef struct {
    int (*func)(void *);
    void *arg;
    int flags;
    void *tls;
    int *ctid;
} ez_clone_ctx;

static unsigned long __stdcall ez_win32_thread_trampoline(void *param)
{
    ez_clone_ctx *ctx = (ez_clone_ctx *)param;
    int (*func)(void *) = ctx->func;
    void *arg = ctx->arg;
    int flags = ctx->flags;
    void *tls = ctx->tls;
    int *ctid = ctx->ctid;
    HeapFree(GetProcessHeap(), 0, ctx);

    if ((flags & CLONE_SETTLS) && tls) {
        __set_thread_area(tls);
    }
    if ((flags & CLONE_CHILD_CLEARTID) && ctid) {
        __ez_win32_set_tid_address(ctid);
    }

    int rc = func(arg);
    __ez_win32_thread_exit(rc);
    return (unsigned long)rc;
}

int __clone(int (*func)(void *), void *stack, int flags, void *arg, ...)
{
    (void)stack;
    if (!func) return -EINVAL;

    va_list ap;
    va_start(ap, arg);
    int *ptid = va_arg(ap, int *);
    void *tls = va_arg(ap, void *);
    int *ctid = va_arg(ap, int *);
    va_end(ap);

    ez_clone_ctx *ctx = (ez_clone_ctx *)HeapAlloc(GetProcessHeap(), 0, sizeof(ez_clone_ctx));
    if (!ctx) return -ENOMEM;

    ctx->func = func;
    ctx->arg = arg;
    ctx->flags = flags;
    ctx->tls = tls;
    ctx->ctid = ctid;

    unsigned long tid = 0;
    EZ_HANDLE hThread = CreateThread(NULL, 0, ez_win32_thread_trampoline, ctx,
                                     EZ_CREATE_SUSPENDED, &tid);
    if (!hThread) {
        HeapFree(GetProcessHeap(), 0, ctx);
        return -EAGAIN;
    }

    if (tid == 0) tid = 1;
    if ((flags & CLONE_PARENT_SETTID) && ptid) {
        *ptid = (int)tid;
    }

    ResumeThread(hThread);
    CloseHandle(hThread);
    return (int)tid;
}
