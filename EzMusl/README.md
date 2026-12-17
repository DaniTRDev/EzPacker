# EzMusl

**Version:** `1.0.0-rc.1` (wraps `musl` 1.2.5) | **CMake Targets:** `EzMusl` (static archive), `EzMusl_StageHeaders`, `EzMusl_crt1` (Linux)

`EzMusl` is EzPacker's bundled ISO C11 / POSIX standard library (`musl` 1.2.5), wired to work out of the box on both **Linux ELF64** and **Windows Win32** hosted builds.

---

## The Approach

Pointing EDG at random host system headers (MSVC UCRT, MinGW, or distro glibc) is a recipe for pain — every host libc drags in compiler-specific `__declspec`, GCC extensions, and version-dependent macros. Bundling `musl` 1.2.5 means `ezc --hosted` sees the **exact same clean C11/POSIX headers** on Windows and Linux.

Because Windows machines don't have POSIX `sed`/`awk` to run upstream musl's `Makefile`s, `GenerateMuslHeaders.cmake` does all the header generation in pure CMake and stages everything into `build/bin/include/musl` right next to `ezc`.

```mermaid
flowchart LR
    Src["Upstream musl 1.2.5 templates"] --> CMake["GenerateMuslHeaders.cmake (pure CMake)"]
    CMake --> Stage["build/bin/include/musl (staged headers)"]
    Compat["EzMusl/compat_include/ (EDG varargs & intrinsics)"] --> EZC["ezc --hosted include path (compat first, staged second)"]
    Stage --> EZC
    Src --> Lib["libEzMusl.a (stdio, stdlib, string, ctype, math, time, POSIX)"]
    Lib --> OS{"Target OS"}
    OS -->|Linux| Lin["Native musl syscalls + EzMusl_crt1"]
    OS -->|Windows| Win["EzMusl/win32/ shims -> kernel32.dll (HeapAlloc, CreateFileA, ...)"]
```

---

## Sub-Components & Gotchas

1. **Header Generator & Stager (`cmake/GenerateMuslHeaders.cmake`, `generated/`, `staged_include/`):** Generates `bits/alltypes.h`, `bits/syscall.h`, and `internal/version.h` in pure CMake and copies the full header tree to `build/bin/include/musl`.
2. **EDG Compatibility Layer (`compat_include/`):** Placed *ahead* of `staged_include/` on `ezc`'s include search path so EDG's `stdarg.h` / builtin intrinsics map cleanly onto musl without patching upstream musl files.
3. **Static Archive (`libEzMusl.a`):** Full `stdio`, `stdlib` (`malloc`/`calloc`/`realloc`/`free`, `strtoll`, `qsort`, `div`), `string`, `ctype`, `errno`, `time`, `assert`, `math`, and POSIX file/process primitives — enough to compile and run the full 250k+ LOC `sqlite3.c` amalgamation!
4. **Platform Shims (`win32/` & Linux `EzMusl_crt1`):**
   - **Linux:** Uses musl's native Linux syscall wrappers and `EzMusl_crt1`.
   - **Windows:** Maps CRT startup (`argc`/`argv`/`exit`), heap (`HeapAlloc`/`VirtualAlloc`), file/console I/O (`CreateFileA`/`ReadFile`/`WriteFile`), and clocks straight onto `kernel32.dll`.

> **Important Gotcha (`_POSIX_C_SOURCE`):** `musl` hides non-ISO-C11 POSIX functions (`strdup`, `strndup`, `fdopen`, `fileno`, etc.) unless a feature test macro is defined. If you forget it on 64-bit Linux, C treats the undeclared function as returning 32-bit `int`, truncates the returned pointer, and segfaults! Always put `#define _POSIX_C_SOURCE 200809L` at the top of C files using POSIX APIs:
> ```c
> #define _POSIX_C_SOURCE 200809L
> #include <stdio.h>
> #include <string.h>
> ```

---

## Tests
Verified by all 20 `Musl`-labeled runtime E2E tests in `tests/EzCompilerEndToEndTests/c11_hosted/` (100% green on both Linux and Windows CI):
`test_exec`, `test_arr`, `test_malloc`, `test_sz`, `test_field`, `test_div`, `test_qsort`, `test_debug`, `test_stdio_format`, `test_stdio_file_io`, `test_stdlib_alloc_conv`, `test_stdlib_sort_search`, `test_string_mem`, `test_ctype_errno`, `test_time_assert`, `test_aggregates_vla_alloca`, `test_crt_args_exit`, `test_crt_exit_code`, `test_posix_musl`, `example_10_pipeline`.

```bash
ctest --test-dir build -L Musl --output-on-failure
```
