# EzLinker

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzLinkerLib`, `ez-ld` (CLI executable), `EzExceptionRuntime`

System linker driver (`ez-ld`), toolchain auto-detector, hosted `EzMusl` link orchestration, and portable SjLj exception runtime.

## Problem It Solves
Emitted `.o`/`.obj` files still need platform CRT startup objects, system import libraries (Windows `kernel32`/`ucrt` or Linux `crt1`), `libEzMusl.a`, and exception-runtime symbols stitched together into a runnable binary — and every host OS installs linkers in different places with incompatible flag dialects (`link.exe` vs `ld.lld` vs GNU `ld` vs MinGW `gcc`).

## Sub-Components

### 1. System Linker Detector (`SystemLinkerDetector.h` / `.cpp`)
- **Problem:** Hardcoding `/usr/bin/ld` or `C:\Program Files\...\link.exe` breaks across MSYS2 UCRT64, MSVC Build Tools, LLVM/lld, and Linux distros.
- **How it works:** Probes `PATH`, environment variables, and standard toolchain roots to locate an available linker (`lld-link`, `link.exe`, `ld.lld`, GNU `ld`, MinGW `gcc`) along with its CRT objects and library search paths, classifying its flag dialect automatically.

### 2. Linker Driver (`EzLinkerDriver.h` / `.cpp`, `Main.cpp`)
- **Problem:** `ezc` and CLI users need one uniform command (`ez-ld`) to link freestanding or hosted binaries on Windows and Linux without memorizing platform-specific linker flags.
- **How it works:** Translates portable options (`--hosted`, `--musl-path`, `--no-exception-rt`, `--debug`, `-o`, pass-through flags) into the detected system linker's command line, appends `libEzMusl.a` / `EzExceptionRuntime` / system import libs in the correct dependency order, executes the linker, and forwards diagnostics cleanly.

### 3. SjLj Exception Runtime (`runtime/EzExceptionRuntime.h` / `.cpp`, `runtime/EzStd.mir`)
- **Problem:** MIR `TRY`/`THROW`/`CATCH` exception blocks need a lightweight, cross-platform unwind mechanism that works on both Windows PE/COFF and Linux ELF64 without depending on `libstdc++`/`libunwind`.
- **How it works:** Maintains a thread-local stack of `setjmp`/`longjmp` exception frames paired with `EzCore::RttiDescriptor` type matching; `THROW` walks active frames, matches caught types, and jumps to the landing pad.

## Quick Usage
```bash
# Link a hosted C11 object with EzMusl
ez-ld --hosted --no-exception-rt --musl-path build/lib/libEzMusl.a app.obj -o app.exe
```

## Tests (`tests/EzLinkerTestSuite`)
3 GoogleTest binaries + hosted E2E coverage:
- `T_SystemLinkerDetector`
- `T_EzLinkerDriver`
- `T_EzExceptionRuntime`
- `EzCompilerEndToEnd_12_exceptions_*` (Win64 + SysV exception throw/catch runtime tests)
- All 21 `EzCompilerEndToEnd_Hosted_*` tests (linked via `ez-ld --hosted`).

```bash
ctest --test-dir build -R "T_(SystemLinkerDetector|EzLinkerDriver|EzExceptionRuntime)|12_exceptions" --output-on-failure
```
