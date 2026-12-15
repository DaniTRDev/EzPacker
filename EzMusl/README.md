# EzMusl

**Version:** `1.0.0-rc.1` (wraps `musl` 1.2.5) | **CMake Targets:** `EzMusl` (static archive), `EzMusl_StageHeaders`, `EzMusl_crt1` (Linux)

Vendored ISO C11 / POSIX standard library (`musl` 1.2.5) built with `EzCMK` and adapted for both Linux ELF64 and Windows Win32 hosted executables.

## What it does
- **Header Staging (`EzMusl_StageHeaders`):** Stages `musl` headers into `build/bin/include/musl` and pairs them with `EzMusl/compat_include/` so `ezc --hosted` works out of the box without system libc headers.
- **Portable Runtime (`libEzMusl.a`):** Provides `stdio`, `stdlib` (`malloc`/`calloc`/`realloc`/`free`, `strtoll`, `qsort`, `div`), `string`, `ctype`, `errno`, `time`, `assert`, `math`, and POSIX syscalls/Win32 shims.
- **Platform Shims:** Linux uses native syscalls + `crt1`; Windows maps CRT startup, heap, file I/O, and console/time primitives onto Win32 APIs.

## Layout
- `compat_include/` — Compatibility headers bridging EDG + musl on Windows/Linux.
- `generated/` — Pre-generated architecture `bits/alltypes.h` and headers.
- `win32/` / `src/` — Win32 shims and musl C sources.

## Tests
Directly verified by all 20 `Musl`-labeled runtime E2E tests in `tests/EzCompilerEndToEndTests/c11_hosted/`:
`test_exec`, `test_arr`, `test_malloc`, `test_sz`, `test_field`, `test_div`, `test_qsort`, `test_debug`, `test_stdio_format`, `test_stdio_file_io`, `test_stdlib_alloc_conv`, `test_stdlib_sort_search`, `test_string_mem`, `test_ctype_errno`, `test_time_assert`, `test_aggregates_vla_alloca`, `test_crt_args_exit`, `test_crt_exit_code`, `test_posix_musl`, `example_10_pipeline`.

```bash
ctest --test-dir build -L Musl --output-on-failure
```
