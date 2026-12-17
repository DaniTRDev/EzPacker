# EzMusl

**Version:** `1.0.0-rc.1` (vendored `musl` 1.2.5) | **CMake Targets:** `EzMusl` (`libEzMusl.a` / `EzMusl.lib`), `EzMusl_StageHeaders`, `EzMusl_crt1` (non-Windows)

`EzMusl` bundles upstream **`musl` 1.2.5** (including `mallocng`) into EzPacker so `ezc --hosted` and `ez-ld --hosted` compile and link portable ISO C11 / POSIX programs identically on **Linux ELF64** and **Windows Win64** — without depending on host `glibc`, MSVC UCRT headers, or MinGW system includes.

---

## Cross-OS Build & Header Staging Architecture

```mermaid
flowchart LR
    Up["third_party/musl (v1.2.5 + mallocng)"] --> Gen["cmake/GenerateMuslHeaders.cmake (pure CMake, zero sed/awk)"]
    Gen --> Stage["build/bin/include/musl (LLP64-patched alltypes.h & inttypes.h on Win32)"]
    Compat["EzMusl/compat_include/stdarg.h"] --> StageC["build/bin/include/musl-compat"]
    StageC --> EZC["ezc --hosted (-I musl-compat first, -I musl second)"]
    Stage --> EZC
    Up --> Arch{"Host / Target OS"}
    Arch -->|"Linux / ELF64"| Lin["Native musl ASM & syscalls + build/lib/crt1.o (EzMusl_crt1)"]
    Arch -->|"Windows (WIN32)"| Win["16 Linux files excluded + 33 weak-hooked + EzMusl/win32/*.c -> kernel32.dll"]
    Lin --> Out["libEzMusl.a"]
    Win --> OutW["libEzMusl.a (MinGW) / EzMusl.lib (MSVC)"]
```

---

## Key Sub-Components

1. **Pure-CMake Header Generation (`cmake/GenerateMuslHeaders.cmake`):**
   - Replaces upstream `musl`'s POSIX shell/`sed` scripts with pure CMake so Windows builds require zero Unix shell tools.
   - Generates `bits/alltypes.h` (patching `_Addr`, `_Int64`, and `_Reg` to `long long` for Windows LLP64 so `size_t`/`intptr_t` stay 64-bit while `long` remains 32-bit), `bits/syscall.h`, and `version.h`, patches `inttypes.h` (`PRI64`/`PRIPTR` -> `"ll"` on `_WIN32`), and stages headers to `build/bin/include/musl`.
2. **EDG Builtin Compatibility (`compat_include/stdarg.h`):**
   - Copied to `build/bin/include/musl-compat` and placed *ahead* of `include/musl` by `EdgWrapper` so EDG's `__builtin_va_*` intrinsics work cleanly without modifying upstream `musl` headers.
3. **Win32 Kernel32 Subsystem (`EzMusl/win32/`):**
   - On Windows builds, `EzMusl/CMakeLists.txt` excludes 16 Linux-only `mman`/`thread`/`vfork`/`setjmp`/`signal` sources, enables `EZ_MUSL_WEAK_HOOKS=1` on 33 hookable files, and compiles 6 Win32 translation units against `kernel32.dll`:
     - `win32_crt.c`: `mainCRTStartup` parsing Windows command line, environment block, and synthetic auxv into `__libc_start_main`.
     - `win32_syscall.c`: POSIX FD table, file/console I/O (`CreateFileA`, `ReadFile`, `WriteFile`), directories, and high-resolution clocks.
     - `win32_mman.c`: `VirtualAlloc` / `VirtualFree` backing `mmap` / `munmap` and `mallocng`.
     - `win32_setjmp.c`: Win64 assembly `setjmp` / `longjmp` preserving non-volatile `rbx..r15` and `xmm6..xmm15`.
     - `win32_thread.c`: Threads and synchronization via `CreateThread` and `WaitOnAddress` / `SRWLOCK` futex emulation.
     - `win32_stubs.c`: Controlled ENOSYS stubs for unsupported Unix-only syscalls.

---

## Important POSIX Feature-Macro Gotcha (`_POSIX_C_SOURCE`)

`musl` strictly guards non-ISO-C11 POSIX declarations (`strdup`, `strndup`, `fdopen`, `fileno`, etc.) behind feature test macros. Without `#define _POSIX_C_SOURCE 200809L` before `#include` lines, C defaults undeclared identifiers to 32-bit `int` returns, truncating 64-bit pointers!

```c
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
```

---

## Tests

Verified by 20 `Musl`-labeled hosted E2E binaries in `tests/EzCompilerEndToEndTests/` plus the 250k+ LOC SQLite 3.54 amalgamation harness:

```bash
ctest --test-dir build -L Musl --output-on-failure
```
