# EzMusl

**Version:** `1.0.0-rc.1` (wraps `musl` 1.2.5) | **CMake Targets:** `EzMusl` (static archive), `EzMusl_StageHeaders`, `EzMusl_crt1` (Linux)

Vendored ISO C11 / POSIX standard library (`musl` 1.2.5) adapted for both Linux ELF64 and Windows Win32 hosted executables.

## Problem It Solves
Relying on host system libc headers (MSVC UCRT, MinGW, or glibc) pulls in compiler-specific extensions (`__declspec`, GCC builtins, non-standard pragmas) that break EDG C11 compilation or differ across OSes. Bundling `musl` gives `ezc --hosted` a self-contained, deterministic C11/POSIX library and header set everywhere.

## Sub-Components

### 1. Header Generator & Stager (`cmake/GenerateMuslHeaders.cmake`, `generated/`, `staged_include/`)
- **Problem:** `musl` generates `bits/alltypes.h`, `bits/syscall.h`, and `internal/version.h` from architecture `.in` templates at configure time; Windows builds lack POSIX shell tools (`sed`/`awk`) to run upstream `Makefile`s.
- **How it works:** Pure-CMake script `GenerateMuslHeaders.cmake` generates the architecture headers and `EzMusl_StageHeaders` copies the complete C11/POSIX tree into `build/bin/include/musl` so `ezc --hosted` locates them automatically relative to the compiler binary.

### 2. Frontend Compatibility Layer (`compat_include/`)
- **Problem:** Varargs (`stdarg.h`) and certain compiler-intrinsic macros differ between EDG and GCC/Clang.
- **How it works:** Placed ahead of `staged_include/` on `ezc`'s include path to bridge EDG varargs/intrinsics cleanly onto `musl`'s headers without modifying upstream `musl` sources.

### 3. Core C11 / POSIX Static Archive (`libEzMusl.a`)
- **Problem:** Hosted programs (including `sqlite3.c` and the 20 hosted E2E tests) require full `stdio`, `stdlib` (`malloc`/`calloc`/`realloc`/`free`, `strtoll`, `qsort`, `div`), `string`, `ctype`, `errno`, `time`, `assert`, `math`, and POSIX file/process primitives.
- **How it works:** Compiles upstream `musl` 1.2.5 C sources into `libEzMusl.a`, linked automatically by `ez-ld --hosted`.

### 4. Platform Shims (`win32/` & Linux `EzMusl_crt1`)
- **Problem:** `musl` assumes Linux raw `syscall` instructions and `_start` entry points, which do not exist on Windows.
- **How it works:**
  - **Linux:** Uses native `musl` syscall wrappers and `EzMusl_crt1` startup object.
  - **Windows:** Implements Win32 shims mapping CRT startup (`argc`/`argv`/`exit`), heap allocation (`HeapAlloc`/`VirtualAlloc`), file descriptors & console I/O (`CreateFileA`/`ReadFile`/`WriteFile`), and clock/time queries directly onto `kernel32.dll`.

## Tests
Directly verified by all 20 `Musl`-labeled runtime E2E tests in `tests/EzCompilerEndToEndTests/c11_hosted/`:
`test_exec`, `test_arr`, `test_malloc`, `test_sz`, `test_field`, `test_div`, `test_qsort`, `test_debug`, `test_stdio_format`, `test_stdio_file_io`, `test_stdlib_alloc_conv`, `test_stdlib_sort_search`, `test_string_mem`, `test_ctype_errno`, `test_time_assert`, `test_aggregates_vla_alloca`, `test_crt_args_exit`, `test_crt_exit_code`, `test_posix_musl`, `example_10_pipeline`.

```bash
ctest --test-dir build -L Musl --output-on-failure
```
