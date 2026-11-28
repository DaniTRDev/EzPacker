#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#include "syscall.h"
#include "kstat.h"
#include "ksigaction.h"

extern long __ez_win32_futex(volatile int *uaddr, int op, int val,
                             const struct timespec *timeout, int *uaddr2, int val3);
extern long __ez_win32_set_tid_address(int *tidptr);
extern void __ez_win32_thread_exit(int code);

/* Minimal Win32 kernel32.dll imports without pulling Windows SDK headers under -nostdinc */
typedef void *EZ_HANDLE;
typedef struct { unsigned long dwLowDateTime; unsigned long dwHighDateTime; } EZ_FILETIME;
typedef struct {
    unsigned long dwFileAttributes;
    EZ_FILETIME ftCreationTime;
    EZ_FILETIME ftLastAccessTime;
    EZ_FILETIME ftLastWriteTime;
    unsigned long dwVolumeSerialNumber;
    unsigned long nFileSizeHigh;
    unsigned long nFileSizeLow;
    unsigned long nNumberOfLinks;
    unsigned long nFileIndexHigh;
    unsigned long nFileIndexLow;
} EZ_BY_HANDLE_FILE_INFORMATION;

typedef struct {
    unsigned long dwFileAttributes;
    EZ_FILETIME ftCreationTime;
    EZ_FILETIME ftLastAccessTime;
    EZ_FILETIME ftLastWriteTime;
    unsigned long nFileSizeHigh;
    unsigned long nFileSizeLow;
} EZ_WIN32_FILE_ATTRIBUTE_DATA;

typedef struct {
    unsigned long dwFileAttributes;
    EZ_FILETIME ftCreationTime;
    EZ_FILETIME ftLastAccessTime;
    EZ_FILETIME ftLastWriteTime;
    unsigned long nFileSizeHigh;
    unsigned long nFileSizeLow;
    unsigned long dwReserved0;
    unsigned long dwReserved1;
    char cFileName[260];
    char cAlternateFileName[14];
} EZ_WIN32_FIND_DATAA;

typedef int (__stdcall *EZ_PHANDLER_ROUTINE)(unsigned long dwCtrlType);

#define EZ_INVALID_HANDLE_VALUE ((EZ_HANDLE)(long long)-1)
#define EZ_STD_INPUT_HANDLE  ((unsigned long)-10)
#define EZ_STD_OUTPUT_HANDLE ((unsigned long)-11)
#define EZ_STD_ERROR_HANDLE  ((unsigned long)-12)

#define EZ_GENERIC_READ     0x80000000UL
#define EZ_GENERIC_WRITE    0x40000000UL
#define EZ_FILE_SHARE_READ   0x00000001UL
#define EZ_FILE_SHARE_WRITE  0x00000002UL
#define EZ_FILE_SHARE_DELETE 0x00000004UL
#define EZ_CREATE_NEW       1UL
#define EZ_CREATE_ALWAYS    2UL
#define EZ_OPEN_EXISTING    3UL
#define EZ_OPEN_ALWAYS      4UL
#define EZ_TRUNCATE_EXISTING 5UL
#define EZ_FILE_ATTRIBUTE_NORMAL    0x00000080UL
#define EZ_FILE_ATTRIBUTE_DIRECTORY 0x00000010UL
#define EZ_FILE_FLAG_BACKUP_SEMANTICS 0x02000000UL
#define EZ_FILE_TYPE_CHAR   0x0002UL
#define EZ_FILE_TYPE_PIPE   0x0003UL
#define EZ_ERROR_FILE_NOT_FOUND 2UL
#define EZ_ERROR_PATH_NOT_FOUND 3UL
#define EZ_ERROR_ACCESS_DENIED  5UL
#define EZ_ERROR_NO_MORE_FILES  18UL
#define EZ_ERROR_HANDLE_EOF     38UL
#define EZ_ERROR_FILE_EXISTS    80UL
#define EZ_ERROR_BROKEN_PIPE    109UL
#define EZ_ERROR_ALREADY_EXISTS 183UL
#define EZ_TLS_OUT_OF_INDEXES   0xFFFFFFFFUL
#define EZ_CTRL_C_EVENT         0UL
#define EZ_CTRL_BREAK_EVENT     1UL
#define EZ_CTRL_CLOSE_EVENT     2UL

__declspec(dllimport) void __stdcall ExitProcess(unsigned int uExitCode);
__declspec(dllimport) EZ_HANDLE __stdcall GetStdHandle(unsigned long nStdHandle);
__declspec(dllimport) int __stdcall ReadFile(EZ_HANDLE hFile, void *lpBuffer, unsigned long nNumberOfBytesToRead, unsigned long *lpNumberOfBytesRead, void *lpOverlapped);
__declspec(dllimport) int __stdcall WriteFile(EZ_HANDLE hFile, const void *lpBuffer, unsigned long nNumberOfBytesToWrite, unsigned long *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) EZ_HANDLE __stdcall CreateFileA(const char *lpFileName, unsigned long dwDesiredAccess, unsigned long dwShareMode, void *lpSecurityAttributes, unsigned long dwCreationDisposition, unsigned long dwFlagsAndAttributes, EZ_HANDLE hTemplateFile);
__declspec(dllimport) int __stdcall CloseHandle(EZ_HANDLE hObject);
__declspec(dllimport) int __stdcall SetFilePointerEx(EZ_HANDLE hFile, long long liDistanceToMove, long long *lpNewFilePointer, unsigned long dwMoveMethod);
__declspec(dllimport) unsigned long __stdcall GetFileType(EZ_HANDLE hFile);
__declspec(dllimport) int __stdcall GetConsoleMode(EZ_HANDLE hConsoleHandle, unsigned long *lpMode);
__declspec(dllimport) int __stdcall GetFileInformationByHandle(EZ_HANDLE hFile, EZ_BY_HANDLE_FILE_INFORMATION *lpFileInformation);
__declspec(dllimport) int __stdcall GetFileAttributesExA(const char *lpFileName, int fInfoLevelId, void *lpFileInformation);
__declspec(dllimport) int __stdcall DeleteFileA(const char *lpFileName);
__declspec(dllimport) int __stdcall MoveFileExA(const char *lpExistingFileName, const char *lpNewFileName, unsigned long dwFlags);
__declspec(dllimport) int __stdcall CreateDirectoryA(const char *lpPathName, void *lpSecurityAttributes);
__declspec(dllimport) int __stdcall RemoveDirectoryA(const char *lpPathName);
__declspec(dllimport) unsigned long __stdcall GetCurrentDirectoryA(unsigned long nBufferLength, char *lpBuffer);
__declspec(dllimport) int __stdcall SetCurrentDirectoryA(const char *lpPathName);
__declspec(dllimport) unsigned long __stdcall GetCurrentProcessId(void);
__declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);
__declspec(dllimport) void __stdcall GetSystemTimeAsFileTime(EZ_FILETIME *lpSystemTimeAsFileTime);
__declspec(dllimport) int __stdcall QueryPerformanceCounter(long long *lpPerformanceCount);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(long long *lpFrequency);
__declspec(dllimport) void __stdcall Sleep(unsigned long dwMilliseconds);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
__declspec(dllimport) int __stdcall DuplicateHandle(EZ_HANDLE hSourceProcessHandle, EZ_HANDLE hSourceHandle, EZ_HANDLE hTargetProcessHandle, EZ_HANDLE *lpTargetHandle, unsigned long dwDesiredAccess, int bInheritHandle, unsigned long dwOptions);
__declspec(dllimport) EZ_HANDLE __stdcall GetCurrentProcess(void);
__declspec(dllimport) EZ_HANDLE __stdcall FindFirstFileA(const char *lpFileName, EZ_WIN32_FIND_DATAA *lpFindFileData);
__declspec(dllimport) int __stdcall FindNextFileA(EZ_HANDLE hFindFile, EZ_WIN32_FIND_DATAA *lpFindFileData);
__declspec(dllimport) int __stdcall FindClose(EZ_HANDLE hFindFile);
__declspec(dllimport) int __stdcall SetConsoleCtrlHandler(EZ_PHANDLER_ROUTINE HandlerRoutine, int Add);
__declspec(dllimport) unsigned long __stdcall TlsAlloc(void);
__declspec(dllimport) int __stdcall TlsFree(unsigned long dwTlsIndex);
__declspec(dllimport) void *__stdcall TlsGetValue(unsigned long dwTlsIndex);
__declspec(dllimport) int __stdcall TlsSetValue(unsigned long dwTlsIndex, void *lpTlsValue);

#define EZ_MAX_FDS 1024

typedef struct {
    EZ_HANDLE handle;
    int open;
    int flags;
    int is_std;
    int is_dir;
    char dir_path[512];
    EZ_HANDLE dir_search;
    int dir_started;
    int dir_eof;
    int dir_has_pending;
    char dir_pending_name[260];
    unsigned long dir_pending_attr;
    long long dir_offset;
} ez_fd_entry;

static ez_fd_entry g_fds[EZ_MAX_FDS];
static int g_fds_init = 0;

static void init_fds(void)
{
    if (g_fds_init) return;
    g_fds_init = 1;
    g_fds[0].handle = GetStdHandle(EZ_STD_INPUT_HANDLE);
    g_fds[0].open = 1; g_fds[0].flags = O_RDONLY; g_fds[0].is_std = 1;
    g_fds[1].handle = GetStdHandle(EZ_STD_OUTPUT_HANDLE);
    g_fds[1].open = 1; g_fds[1].flags = O_WRONLY; g_fds[1].is_std = 1;
    g_fds[2].handle = GetStdHandle(EZ_STD_ERROR_HANDLE);
    g_fds[2].open = 1; g_fds[2].flags = O_WRONLY; g_fds[2].is_std = 1;
}

static int win32_err_to_errno(unsigned long err)
{
    switch (err) {
    case EZ_ERROR_FILE_NOT_FOUND:
    case EZ_ERROR_PATH_NOT_FOUND:
        return ENOENT;
    case EZ_ERROR_ACCESS_DENIED:
        return EACCES;
    case EZ_ERROR_FILE_EXISTS:
    case EZ_ERROR_ALREADY_EXISTS:
        return EEXIST;
    default:
        return EIO;
    }
}

static long long filetime_to_unix_nsec(EZ_FILETIME ft, long long *out_sec, long *out_nsec)
{
    unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    const unsigned long long EPOCH_DIFF = 116444736000000000ULL;
    if (t < EPOCH_DIFF) {
        *out_sec = 0;
        *out_nsec = 0;
        return 0;
    }
    unsigned long long adj = t - EPOCH_DIFF;
    *out_sec = (long long)(adj / 10000000ULL);
    *out_nsec = (long)((adj % 10000000ULL) * 100ULL);
    return *out_sec;
}

static long long win32_sys_read(int fd, void *buf, size_t count)
{
    init_fds();
    if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
    if (count == 0) return 0;
    if (!buf) return -EFAULT;
    unsigned long chunk = (count > 0x7fffffffULL) ? 0x7fffffffUL : (unsigned long)count;
    unsigned long read_bytes = 0;
    if (!ReadFile(g_fds[fd].handle, buf, chunk, &read_bytes, NULL)) {
        unsigned long err = GetLastError();
        if (err == EZ_ERROR_BROKEN_PIPE || err == EZ_ERROR_HANDLE_EOF) return 0;
        return -win32_err_to_errno(err);
    }
    return (long long)read_bytes;
}

static long long win32_sys_write(int fd, const void *buf, size_t count)
{
    init_fds();
    if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
    if (count == 0) return 0;
    if (!buf) return -EFAULT;
    if (g_fds[fd].flags & O_APPEND) {
        SetFilePointerEx(g_fds[fd].handle, 0, NULL, 2 /* FILE_END */);
    }
    unsigned long chunk = (count > 0x7fffffffULL) ? 0x7fffffffUL : (unsigned long)count;
    unsigned long written = 0;
    if (!WriteFile(g_fds[fd].handle, buf, chunk, &written, NULL)) {
        return -win32_err_to_errno(GetLastError());
    }
    return (long long)written;
}

static void normalize_dir_path(const char *src, char *dst, size_t dst_cap)
{
    size_t n = 0;
    while (src[n] && n + 1 < dst_cap) {
        dst[n] = (src[n] == '/') ? '\\' : src[n];
        n++;
    }
    dst[n] = '\0';
    while (n > 1 && dst[n - 1] == '\\') {
        if (n == 3 && dst[1] == ':') break;
        dst[--n] = '\0';
    }
}

static long long win32_sys_open(const char *path, int flags, int mode)
{
    (void)mode;
    init_fds();
    if (!path) return -EFAULT;

    /* Redirect /dev/null to Windows NUL device */
    if (strcmp(path, "/dev/null") == 0) {
        path = "NUL";
    }

    int fd = -1;
    for (int i = 3; i < EZ_MAX_FDS; i++) {
        if (!g_fds[i].open) {
            fd = i;
            break;
        }
    }
    if (fd < 0) return -EMFILE;

    EZ_WIN32_FILE_ATTRIBUTE_DATA fad;
    int attr_ok = GetFileAttributesExA(path, 0, &fad);
    int is_dir_attr = attr_ok && ((fad.dwFileAttributes & EZ_FILE_ATTRIBUTE_DIRECTORY) != 0);

    if ((flags & O_DIRECTORY) && attr_ok && !is_dir_attr) {
        return -ENOTDIR;
    }
    if ((flags & O_DIRECTORY) && !attr_ok) {
        return -win32_err_to_errno(GetLastError());
    }

    if (is_dir_attr) {
        if ((flags & O_ACCMODE) != O_RDONLY) {
            return -EISDIR;
        }
        if (strlen(path) >= sizeof(g_fds[fd].dir_path) - 3) {
            return -ENAMETOOLONG;
        }
        EZ_HANDLE h = CreateFileA(path, EZ_GENERIC_READ,
                                  EZ_FILE_SHARE_READ | EZ_FILE_SHARE_WRITE | EZ_FILE_SHARE_DELETE,
                                  NULL, EZ_OPEN_EXISTING, EZ_FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (h == EZ_INVALID_HANDLE_VALUE) {
            return -win32_err_to_errno(GetLastError());
        }
        memset(&g_fds[fd], 0, sizeof(g_fds[fd]));
        g_fds[fd].handle = h;
        g_fds[fd].open = 1;
        g_fds[fd].flags = flags;
        g_fds[fd].is_dir = 1;
        g_fds[fd].dir_search = EZ_INVALID_HANDLE_VALUE;
        normalize_dir_path(path, g_fds[fd].dir_path, sizeof(g_fds[fd].dir_path));
        return fd;
    }

    unsigned long access = 0;
    int accmode = flags & O_ACCMODE;
    if (accmode == O_RDONLY) access = EZ_GENERIC_READ;
    else if (accmode == O_WRONLY) access = EZ_GENERIC_WRITE;
    else access = EZ_GENERIC_READ | EZ_GENERIC_WRITE;

    unsigned long disp = EZ_OPEN_EXISTING;
    if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) {
        disp = EZ_CREATE_NEW;
    } else if ((flags & (O_CREAT | O_TRUNC)) == (O_CREAT | O_TRUNC)) {
        disp = EZ_CREATE_ALWAYS;
    } else if (flags & O_CREAT) {
        disp = EZ_OPEN_ALWAYS;
    } else if (flags & O_TRUNC) {
        disp = EZ_TRUNCATE_EXISTING;
    }

    EZ_HANDLE h = CreateFileA(path, access, EZ_FILE_SHARE_READ | EZ_FILE_SHARE_WRITE,
                              NULL, disp, EZ_FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == EZ_INVALID_HANDLE_VALUE) {
        return -win32_err_to_errno(GetLastError());
    }

    memset(&g_fds[fd], 0, sizeof(g_fds[fd]));
    g_fds[fd].handle = h;
    g_fds[fd].open = 1;
    g_fds[fd].flags = flags;
    g_fds[fd].dir_search = EZ_INVALID_HANDLE_VALUE;
    return fd;
}

static long long win32_sys_close(int fd)
{
    init_fds();
    if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
    if (g_fds[fd].is_dir && g_fds[fd].dir_search != EZ_INVALID_HANDLE_VALUE) {
        FindClose(g_fds[fd].dir_search);
        g_fds[fd].dir_search = EZ_INVALID_HANDLE_VALUE;
    }
    if (!g_fds[fd].is_std && g_fds[fd].handle != EZ_INVALID_HANDLE_VALUE) {
        CloseHandle(g_fds[fd].handle);
    }
    memset(&g_fds[fd], 0, sizeof(g_fds[fd]));
    g_fds[fd].handle = EZ_INVALID_HANDLE_VALUE;
    g_fds[fd].dir_search = EZ_INVALID_HANDLE_VALUE;
    return 0;
}

static ino_t hash_dirent_ino(const char *name, long long seq)
{
    uint64_t h = 14695981039346656037ULL ^ (uint64_t)seq;
    for (size_t i = 0; name[i]; i++) {
        h ^= (unsigned char)name[i];
        h *= 1099511628211ULL;
    }
    return (ino_t)(h ? h : 1);
}

static int pack_dirent(ez_fd_entry *e, char *buf, size_t count, size_t *pos,
                       const char *name, unsigned long attr)
{
    size_t name_len = strlen(name);
    if (name_len > 255) name_len = 255;
    size_t raw_len = offsetof(struct dirent, d_name) + name_len + 1;
    size_t reclen = (raw_len + 7) & ~(size_t)7;

    if (*pos + reclen > count) {
        if (*pos == 0) return -EINVAL;
        return 1; /* buffer full */
    }

    struct dirent *de = (struct dirent *)(buf + *pos);
    memset(de, 0, reclen);
    e->dir_offset++;
    de->d_ino = hash_dirent_ino(name, e->dir_offset);
    de->d_off = (off_t)e->dir_offset;
    de->d_reclen = (unsigned short)reclen;
    de->d_type = (attr & EZ_FILE_ATTRIBUTE_DIRECTORY) ? DT_DIR : DT_REG;
    memcpy(de->d_name, name, name_len);
    de->d_name[name_len] = '\0';
    *pos += reclen;
    return 0;
}

static long long win32_sys_getdents64(int fd, void *buf, size_t count)
{
    init_fds();
    if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
    if (!g_fds[fd].is_dir) return -ENOTDIR;
    if (!buf) return -EFAULT;

    ez_fd_entry *e = &g_fds[fd];
    if (e->dir_eof) return 0;

    size_t pos = 0;
    char *out = (char *)buf;

    if (e->dir_has_pending) {
        int rc = pack_dirent(e, out, count, &pos, e->dir_pending_name, e->dir_pending_attr);
        if (rc < 0) return rc;
        if (rc > 0) return (long long)pos;
        e->dir_has_pending = 0;
    }

    for (;;) {
        EZ_WIN32_FIND_DATAA fd_data;
        if (!e->dir_started) {
            char pattern[520];
            size_t plen = strlen(e->dir_path);
            memcpy(pattern, e->dir_path, plen);
            if (plen > 0 && pattern[plen - 1] != '\\') {
                pattern[plen++] = '\\';
            }
            pattern[plen++] = '*';
            pattern[plen] = '\0';

            e->dir_started = 1;
            e->dir_search = FindFirstFileA(pattern, &fd_data);
            if (e->dir_search == EZ_INVALID_HANDLE_VALUE) {
                unsigned long err = GetLastError();
                e->dir_eof = 1;
                if (err == EZ_ERROR_FILE_NOT_FOUND || err == EZ_ERROR_NO_MORE_FILES) {
                    return (long long)pos;
                }
                return pos > 0 ? (long long)pos : -win32_err_to_errno(err);
            }
        } else {
            if (!FindNextFileA(e->dir_search, &fd_data)) {
                unsigned long err = GetLastError();
                FindClose(e->dir_search);
                e->dir_search = EZ_INVALID_HANDLE_VALUE;
                e->dir_eof = 1;
                if (err == EZ_ERROR_NO_MORE_FILES) {
                    return (long long)pos;
                }
                return pos > 0 ? (long long)pos : -win32_err_to_errno(err);
            }
        }

        int rc = pack_dirent(e, out, count, &pos, fd_data.cFileName, fd_data.dwFileAttributes);
        if (rc != 0) {
            size_t nlen = strlen(fd_data.cFileName);
            if (nlen >= sizeof(e->dir_pending_name)) nlen = sizeof(e->dir_pending_name) - 1;
            memcpy(e->dir_pending_name, fd_data.cFileName, nlen);
            e->dir_pending_name[nlen] = '\0';
            e->dir_pending_attr = fd_data.dwFileAttributes;
            e->dir_has_pending = 1;
            return (rc < 0) ? rc : (long long)pos;
        }
    }
}

/* ---- Signal action table, per-thread sigmask, and Console Ctrl Handler ---- */

#define EZ_NSIG 65

static struct k_sigaction g_sigactions[EZ_NSIG];
static int g_ctrl_handler_installed = 0;
static unsigned long g_sigmask_tls_slot = EZ_TLS_OUT_OF_INDEXES;
static unsigned long g_sigpend_tls_slot = EZ_TLS_OUT_OF_INDEXES;
static uint64_t g_fallback_sigmask = 0;
static uint64_t g_fallback_sigpend = 0;

static unsigned long ensure_syscall_tls_slot(unsigned long *slot_ptr)
{
    unsigned long slot = __atomic_load_n(slot_ptr, __ATOMIC_ACQUIRE);
    if (slot == EZ_TLS_OUT_OF_INDEXES) {
        unsigned long alloc_slot = TlsAlloc();
        if (alloc_slot != EZ_TLS_OUT_OF_INDEXES) {
            unsigned long expected = EZ_TLS_OUT_OF_INDEXES;
            if (__atomic_compare_exchange_n(slot_ptr, &expected, alloc_slot,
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

static uint64_t get_thread_sigmask_slot(unsigned long *slot_ptr, uint64_t *fallback)
{
    unsigned long slot = __atomic_load_n(slot_ptr, __ATOMIC_ACQUIRE);
    if (slot != EZ_TLS_OUT_OF_INDEXES) {
        return (uint64_t)(uintptr_t)TlsGetValue(slot);
    }
    return *fallback;
}

static void set_thread_sigmask_slot(unsigned long *slot_ptr, uint64_t *fallback, uint64_t mask)
{
    unsigned long slot = ensure_syscall_tls_slot(slot_ptr);
    if (slot != EZ_TLS_OUT_OF_INDEXES) {
        TlsSetValue(slot, (void *)(uintptr_t)mask);
    } else {
        *fallback = mask;
    }
}

static uint64_t get_thread_sigmask(void)
{
    return get_thread_sigmask_slot(&g_sigmask_tls_slot, &g_fallback_sigmask);
}

static void set_thread_sigmask(uint64_t mask)
{
    set_thread_sigmask_slot(&g_sigmask_tls_slot, &g_fallback_sigmask, mask);
}

static uint64_t get_thread_sigpend(void)
{
    return get_thread_sigmask_slot(&g_sigpend_tls_slot, &g_fallback_sigpend);
}

static void set_thread_sigpend(uint64_t mask)
{
    set_thread_sigmask_slot(&g_sigpend_tls_slot, &g_fallback_sigpend, mask);
}

static int ez_win32_deliver_signal_now(int sig)
{
    struct k_sigaction act = g_sigactions[sig];
    if (act.handler == SIG_IGN) {
        return 0;
    }
    if (act.handler == SIG_DFL) {
        if (sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH || sig == SIGCONT) {
            return 0;
        }
        if (sig == SIGABRT) {
            ExitProcess(134);
        }
        ExitProcess(128U + (unsigned int)sig);
    }

    if (act.flags & (unsigned long)SA_RESETHAND) {
        g_sigactions[sig].handler = SIG_DFL;
    }
    if (act.flags & SA_SIGINFO) {
        void (*fn)(int, void *, void *) = (void (*)(int, void *, void *))act.handler;
        fn(sig, NULL, NULL);
    } else {
        act.handler(sig);
    }
    return 0;
}

static int ez_win32_dispatch_signal(int sig)
{
    if (sig < 1 || sig >= EZ_NSIG) return -EINVAL;

    if (sig != SIGKILL && sig != SIGSTOP) {
        uint64_t bit = 1ULL << (sig - 1);
        if ((get_thread_sigmask() & bit) != 0) {
            if (g_sigactions[sig].handler != SIG_IGN) {
                set_thread_sigpend(get_thread_sigpend() | bit);
            }
            return 0;
        }
    }
    return ez_win32_deliver_signal_now(sig);
}

static int __stdcall ez_win32_ctrl_handler(unsigned long ctrl_type)
{
    if (ctrl_type == EZ_CTRL_C_EVENT) {
        ez_win32_dispatch_signal(SIGINT);
        return 1;
    }
    if (ctrl_type == EZ_CTRL_BREAK_EVENT || ctrl_type == EZ_CTRL_CLOSE_EVENT) {
        ez_win32_dispatch_signal(SIGTERM);
        return 1;
    }
    return 0;
}

static long long win32_sys_fstat_handle(EZ_HANDLE h, struct kstat *kst)
{
    memset(kst, 0, sizeof(*kst));
    unsigned long ftype = GetFileType(h);
    if (ftype == EZ_FILE_TYPE_CHAR) {
        kst->st_mode = S_IFCHR | 0666;
        kst->st_nlink = 1;
        kst->st_blksize = 4096;
        return 0;
    }
    if (ftype == EZ_FILE_TYPE_PIPE) {
        kst->st_mode = S_IFIFO | 0666;
        kst->st_nlink = 1;
        kst->st_blksize = 4096;
        return 0;
    }

    EZ_BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info)) {
        return -win32_err_to_errno(GetLastError());
    }
    kst->st_dev = info.dwVolumeSerialNumber;
    kst->st_ino = ((ino_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    kst->st_nlink = info.nNumberOfLinks ? info.nNumberOfLinks : 1;
    kst->st_mode = (info.dwFileAttributes & EZ_FILE_ATTRIBUTE_DIRECTORY)
        ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    kst->st_size = ((off_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    kst->st_blksize = 4096;
    kst->st_blocks = (kst->st_size + 511) / 512;

    long long sec = 0;
    long nsec = 0;
    filetime_to_unix_nsec(info.ftLastAccessTime, &sec, &nsec);
    kst->st_atime_sec = sec; kst->st_atime_nsec = nsec;
    filetime_to_unix_nsec(info.ftLastWriteTime, &sec, &nsec);
    kst->st_mtime_sec = sec; kst->st_mtime_nsec = nsec;
    filetime_to_unix_nsec(info.ftCreationTime, &sec, &nsec);
    kst->st_ctime_sec = sec; kst->st_ctime_nsec = nsec;
    return 0;
}

static long long win32_sys_stat_path(const char *path, struct kstat *kst)
{
    if (!path) return -EFAULT;
    EZ_WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(path, 0 /* GetFileExInfoStandard */, &data)) {
        return -win32_err_to_errno(GetLastError());
    }
    memset(kst, 0, sizeof(*kst));
    kst->st_nlink = 1;
    kst->st_mode = (data.dwFileAttributes & EZ_FILE_ATTRIBUTE_DIRECTORY)
        ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    kst->st_size = ((off_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    kst->st_blksize = 4096;
    kst->st_blocks = (kst->st_size + 511) / 512;

    long long sec = 0;
    long nsec = 0;
    filetime_to_unix_nsec(data.ftLastAccessTime, &sec, &nsec);
    kst->st_atime_sec = sec; kst->st_atime_nsec = nsec;
    filetime_to_unix_nsec(data.ftLastWriteTime, &sec, &nsec);
    kst->st_mtime_sec = sec; kst->st_mtime_nsec = nsec;
    filetime_to_unix_nsec(data.ftCreationTime, &sec, &nsec);
    kst->st_ctime_sec = sec; kst->st_ctime_nsec = nsec;
    return 0;
}

long long __ez_win32_syscall(long n,
                             long long a1, long long a2, long long a3,
                             long long a4, long long a5, long long a6)
{
    (void)a5; (void)a6;
    init_fds();

    switch (n) {
    case SYS_exit:
        __ez_win32_thread_exit((int)a1);
        return 0;

    case SYS_exit_group:
        ExitProcess((unsigned int)a1);
        return 0;

    case SYS_read:
        return win32_sys_read((int)a1, (void *)a2, (size_t)a3);

    case SYS_write:
        return win32_sys_write((int)a1, (const void *)a2, (size_t)a3);

    case SYS_readv: {
        const struct iovec *iov = (const struct iovec *)a2;
        int iovcnt = (int)a3;
        if (iovcnt < 0) return -EINVAL;
        if (iovcnt > 0 && !iov) return -EFAULT;
        long long total = 0;
        for (int i = 0; i < iovcnt; i++) {
            if (iov[i].iov_len == 0) continue;
            long long r = win32_sys_read((int)a1, iov[i].iov_base, iov[i].iov_len);
            if (r < 0) return total > 0 ? total : r;
            total += r;
            if ((size_t)r < iov[i].iov_len) break;
        }
        return total;
    }

    case SYS_writev: {
        const struct iovec *iov = (const struct iovec *)a2;
        int iovcnt = (int)a3;
        if (iovcnt < 0) return -EINVAL;
        if (iovcnt > 0 && !iov) return -EFAULT;
        long long total = 0;
        for (int i = 0; i < iovcnt; i++) {
            if (iov[i].iov_len == 0) continue;
            long long r = win32_sys_write((int)a1, iov[i].iov_base, iov[i].iov_len);
            if (r < 0) return total > 0 ? total : r;
            total += r;
            if ((size_t)r < iov[i].iov_len) break;
        }
        return total;
    }

    case SYS_open:
        return win32_sys_open((const char *)a1, (int)a2, (int)a3);

    case SYS_openat:
        return win32_sys_open((const char *)a2, (int)a3, (int)a4);

    case SYS_close:
        return win32_sys_close((int)a1);

    case SYS_lseek: {
        int fd = (int)a1;
        if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
        if (g_fds[fd].is_dir) {
            if (a2 == 0 && a3 == SEEK_SET) {
                if (g_fds[fd].dir_search != EZ_INVALID_HANDLE_VALUE) {
                    FindClose(g_fds[fd].dir_search);
                    g_fds[fd].dir_search = EZ_INVALID_HANDLE_VALUE;
                }
                g_fds[fd].dir_started = 0;
                g_fds[fd].dir_eof = 0;
                g_fds[fd].dir_has_pending = 0;
                g_fds[fd].dir_offset = 0;
                return 0;
            }
            return -EINVAL;
        }
        if (a3 < 0 || a3 > 2) return -EINVAL;
        unsigned long ftype = GetFileType(g_fds[fd].handle);
        if (ftype == EZ_FILE_TYPE_CHAR || ftype == EZ_FILE_TYPE_PIPE) return -ESPIPE;
        long long new_pos = 0;
        if (!SetFilePointerEx(g_fds[fd].handle, a2, &new_pos, (unsigned long)a3)) {
            return -EINVAL;
        }
        return new_pos;
    }

    case SYS_getdents64:
#if defined(SYS_getdents) && SYS_getdents != SYS_getdents64
    case SYS_getdents:
#endif
        return win32_sys_getdents64((int)a1, (void *)a2, (size_t)a3);

    case SYS_ioctl: {
        int fd = (int)a1;
        unsigned long req = (unsigned long)a2;
        if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
        if (req == TIOCGWINSZ) {
            unsigned long mode = 0;
            if (GetConsoleMode(g_fds[fd].handle, &mode)) {
                struct winsize *ws = (struct winsize *)a3;
                if (ws) { ws->ws_row = 24; ws->ws_col = 80; ws->ws_xpixel = 0; ws->ws_ypixel = 0; }
                return 0;
            }
            return -ENOTTY;
        }
        return -ENOSYS;
    }

    case SYS_fstat: {
        int fd = (int)a1;
        if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
        return win32_sys_fstat_handle(g_fds[fd].handle, (struct kstat *)a2);
    }

    case SYS_stat:
    case SYS_lstat:
        return win32_sys_stat_path((const char *)a1, (struct kstat *)a2);

    case SYS_newfstatat: {
        int fd = (int)a1;
        const char *path = (const char *)a2;
        struct kstat *kst = (struct kstat *)a3;
        int flag = (int)a4;
        if ((flag & AT_EMPTY_PATH) && (!path || !*path)) {
            if (fd < 0 || fd >= EZ_MAX_FDS || !g_fds[fd].open) return -EBADF;
            return win32_sys_fstat_handle(g_fds[fd].handle, kst);
        }
        return win32_sys_stat_path(path, kst);
    }

    case SYS_statx:
        return -ENOSYS;

    case SYS_access: {
        const char *path = (const char *)a1;
        EZ_WIN32_FILE_ATTRIBUTE_DATA data;
        if (!path) return -EFAULT;
        if (!GetFileAttributesExA(path, 0, &data)) return -win32_err_to_errno(GetLastError());
        return 0;
    }

    case SYS_faccessat: {
        const char *path = (const char *)a2;
        EZ_WIN32_FILE_ATTRIBUTE_DATA data;
        if (!path) return -EFAULT;
        if (!GetFileAttributesExA(path, 0, &data)) return -win32_err_to_errno(GetLastError());
        return 0;
    }

    case SYS_unlink:
        return DeleteFileA((const char *)a1) ? 0 : -win32_err_to_errno(GetLastError());

    case SYS_unlinkat:
        if ((int)a3 & AT_REMOVEDIR) {
            return RemoveDirectoryA((const char *)a2) ? 0 : -win32_err_to_errno(GetLastError());
        }
        return DeleteFileA((const char *)a2) ? 0 : -win32_err_to_errno(GetLastError());

    case SYS_rename:
        return MoveFileExA((const char *)a1, (const char *)a2, 1 /* MOVEFILE_REPLACE_EXISTING */)
            ? 0 : -win32_err_to_errno(GetLastError());

    case SYS_renameat:
        return MoveFileExA((const char *)a2, (const char *)a4, 1 /* MOVEFILE_REPLACE_EXISTING */)
            ? 0 : -win32_err_to_errno(GetLastError());

    case SYS_mkdir:
        return CreateDirectoryA((const char *)a1, NULL) ? 0 : -win32_err_to_errno(GetLastError());

    case SYS_rmdir:
        return RemoveDirectoryA((const char *)a1) ? 0 : -win32_err_to_errno(GetLastError());

    case SYS_getcwd: {
        char *buf = (char *)a1;
        unsigned long len = (unsigned long)a2;
        if (!buf || len == 0) return -EINVAL;
        unsigned long res = GetCurrentDirectoryA(len, buf);
        if (res == 0) return -ENOENT;
        if (res >= len) return -ERANGE;
        return (long long)(res + 1);
    }

    case SYS_chdir:
        return SetCurrentDirectoryA((const char *)a1) ? 0 : -win32_err_to_errno(GetLastError());

    case SYS_dup:
    case SYS_dup2:
    case SYS_dup3: {
        int oldfd = (int)a1;
        if (oldfd < 0 || oldfd >= EZ_MAX_FDS || !g_fds[oldfd].open) return -EBADF;
        int newfd = -1;
        if (n == SYS_dup) {
            for (int i = 0; i < EZ_MAX_FDS; i++) {
                if (!g_fds[i].open) { newfd = i; break; }
            }
            if (newfd < 0) return -EMFILE;
        } else {
            newfd = (int)a2;
            if (newfd < 0 || newfd >= EZ_MAX_FDS) return -EBADF;
            if (newfd == oldfd) return (n == SYS_dup3) ? -EINVAL : newfd;
            if (g_fds[newfd].open) win32_sys_close(newfd);
        }
        EZ_HANDLE dup_h = EZ_INVALID_HANDLE_VALUE;
        EZ_HANDLE proc = GetCurrentProcess();
        if (!DuplicateHandle(proc, g_fds[oldfd].handle, proc, &dup_h, 0, 1, 2 /* DUPLICATE_SAME_ACCESS */)) {
            return -EBADF;
        }
        g_fds[newfd].handle = dup_h;
        g_fds[newfd].open = 1;
        g_fds[newfd].flags = g_fds[oldfd].flags;
        g_fds[newfd].is_std = 0;
        return newfd;
    }

    case SYS_fcntl:
        return 0;

    case SYS_clock_gettime: {
        clockid_t clk = (clockid_t)a1;
        struct timespec *ts = (struct timespec *)a2;
        if (!ts) return -EFAULT;
        if (clk == CLOCK_MONOTONIC) {
            long long freq = 1, cnt = 0;
            if (!QueryPerformanceFrequency(&freq) || freq <= 0) freq = 1;
            QueryPerformanceCounter(&cnt);
            ts->tv_sec = (time_t)(cnt / freq);
            ts->tv_nsec = (long)(((cnt % freq) * 1000000000LL) / freq);
            return 0;
        }
        EZ_FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        long long sec = 0;
        long nsec = 0;
        filetime_to_unix_nsec(ft, &sec, &nsec);
        ts->tv_sec = (time_t)sec;
        ts->tv_nsec = nsec;
        return 0;
    }

    case SYS_gettimeofday: {
        struct timeval *tv = (struct timeval *)a1;
        if (tv) {
            EZ_FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            long long sec = 0;
            long nsec = 0;
            filetime_to_unix_nsec(ft, &sec, &nsec);
            tv->tv_sec = (time_t)sec;
            tv->tv_usec = (suseconds_t)(nsec / 1000);
        }
        return 0;
    }

    case SYS_nanosleep:
    case SYS_clock_nanosleep: {
        const struct timespec *req = (n == SYS_nanosleep)
            ? (const struct timespec *)a1
            : (const struct timespec *)a3;
        if (req) {
            if (req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L) return -EINVAL;
            unsigned long ms = (unsigned long)(req->tv_sec * 1000LL + req->tv_nsec / 1000000L);
            Sleep(ms);
        }
        return 0;
    }

    case SYS_getpid:
        return (long long)GetCurrentProcessId();

    case SYS_gettid:
        return (long long)GetCurrentThreadId();

    case SYS_getuid:
    case SYS_geteuid:
    case SYS_getgid:
    case SYS_getegid:
        return 1000;

    case SYS_getrandom: {
        unsigned char *buf = (unsigned char *)a1;
        size_t len = (size_t)a2;
        if (len > 0 && !buf) return -EFAULT;
        long long qpc = 0;
        QueryPerformanceCounter(&qpc);
        uint64_t s = (uint64_t)qpc ^ ((uint64_t)GetCurrentProcessId() << 32);
        for (size_t i = 0; i < len; i++) {
            s ^= s << 13; s ^= s >> 7; s ^= s << 17;
            buf[i] = (unsigned char)(s & 0xff);
        }
        return (long long)len;
    }

    case SYS_set_tid_address:
        return __ez_win32_set_tid_address((int *)a1);

    case SYS_brk:
        return -ENOMEM; /* Forces mallocng to use mmap/VirtualAlloc */

    case SYS_sched_yield:
        Sleep(0);
        return 0;

    case SYS_futex:
        return __ez_win32_futex((volatile int *)a1, (int)a2, (int)a3,
                                (const struct timespec *)a4, (int *)a5, (int)a6);

    case SYS_rt_sigaction: {
        int sig = (int)a1;
        const struct k_sigaction *ksa = (const struct k_sigaction *)a2;
        struct k_sigaction *old = (struct k_sigaction *)a3;
        if (sig < 1 || sig >= EZ_NSIG) return -EINVAL;
        if (old) {
            *old = g_sigactions[sig];
        }
        if (ksa) {
            if (sig == SIGKILL || sig == SIGSTOP) return -EINVAL;
            g_sigactions[sig] = *ksa;
            if ((sig == SIGINT || sig == SIGTERM) &&
                !__atomic_exchange_n(&g_ctrl_handler_installed, 1, __ATOMIC_ACQ_REL)) {
                SetConsoleCtrlHandler(ez_win32_ctrl_handler, 1);
            }
        }
        return 0;
    }

    case SYS_rt_sigprocmask: {
        int how = (int)a1;
        const uint64_t *set = (const uint64_t *)a2;
        uint64_t *oldset = (uint64_t *)a3;
        size_t sigsetsize = (size_t)a4;
        uint64_t cur = get_thread_sigmask();
        if (oldset) {
            size_t copy_sz = sigsetsize < sizeof(cur) ? sigsetsize : sizeof(cur);
            memcpy(oldset, &cur, copy_sz);
        }
        if (set) {
            uint64_t val = 0;
            size_t copy_sz = sigsetsize < sizeof(val) ? sigsetsize : sizeof(val);
            memcpy(&val, set, copy_sz);
            if (how == SIG_BLOCK) cur |= val;
            else if (how == SIG_UNBLOCK) cur &= ~val;
            else if (how == SIG_SETMASK) cur = val;
            else return -EINVAL;
            cur &= ~((1ULL << (SIGKILL - 1)) | (1ULL << (SIGSTOP - 1)));
            set_thread_sigmask(cur);

            uint64_t pend = get_thread_sigpend();
            uint64_t ready = pend & ~cur;
            if (ready) {
                set_thread_sigpend(pend & ~ready);
                for (int s = 1; s < EZ_NSIG; s++) {
                    if (ready & (1ULL << (s - 1))) {
                        ez_win32_deliver_signal_now(s);
                    }
                }
            }
        }
        return 0;
    }

    case SYS_tkill:
    case SYS_tgkill:
    case SYS_kill: {
        int sig = (n == SYS_tgkill) ? (int)a3 : (int)a2;
        if (sig == 0) return 0;
        if (sig < 1 || sig >= EZ_NSIG) return -EINVAL;
        return ez_win32_dispatch_signal(sig);
    }

    default:
        return -ENOSYS;
    }
}
