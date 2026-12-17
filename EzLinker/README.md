# EzLinker

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzLinkerLib`, `ez-ld` (CLI executable), `EzExceptionRuntime`

`EzLinker` is the cross-OS linker driver (`ez-ld`), toolchain auto-detector, and portable SjLj exception runtime.

---

## The Approach

Every OS and toolchain hides its linker somewhere else and speaks a totally different flag language (`lld-link` / `link.exe` on Windows vs `ld.lld` / GNU `ld` / `gcc` on Linux). On top of that, an emitted `.o`/`.obj` file still needs the right CRT startup object, `libEzMusl.a` (if hosted), `libEzExceptionRuntime.a` (if MIR exceptions are used), and OS import libraries linked in the right dependency order.

`ez-ld` hides all of that behind one portable CLI. It probes the machine for an available system linker, figures out its dialect, wires up the runtime archives in order, and invokes it cleanly.

```mermaid
flowchart TD
    In["Objects (.o / .obj) + ez-ld flags"] --> Det["SystemLinkerDetector (probes PATH & toolchain roots)"]
    Det --> Dial{"Linker Dialect"}
    Dial -->|"Windows"| Win["lld-link / link.exe / MinGW gcc"]
    Dial -->|"Linux"| Lin["ld.lld / GNU ld / gcc"]
    In --> RT{"Runtime Archives"}
    RT -->|"--hosted"| Musl["libEzMusl.a + CRT1 / Win32 shims"]
    RT -->|"default (unless --no-exception-rt)"| Exc["libEzExceptionRuntime.a (SjLj)"]
    RT -->|"--ezprot"| Prot["EzProtectorRuntime"]
    RT -->|"Freestanding MIR helpers"| Std["EzStd.mir (source-level pure-MIR memcpy/memset/...)"]
    Win --> Out["Executable / Shared Lib"]
    Lin --> Out
    Musl --> Win
    Musl --> Lin
    Exc --> Win
    Exc --> Lin
    Prot --> Win
    Prot --> Lin
```

---

## `ez-ld` CLI Reference

| Flag | What it does |
| :--- | :--- |
| `<inputs...>` | One or more `.o` / `.obj` / `.a` / `.lib` files |
| `-o`, `--output <path>` | Output executable or shared library |
| `--hosted` / `--freestanding` | Link with `EzMusl` + platform CRT vs bare freestanding |
| `--musl-path <path>` | Explicit path to `libEzMusl.a` |
| `--no-exception-rt` | Skip linking `libEzExceptionRuntime.a` (faster/smaller for pure C) |
| `--ezprot`, `--protector-runtime <path>` | Link `EzProtector` runtime archive |
| `--linker <name\|path>` | Override auto-detected system linker |
| `--target <triple>` | Target triple for cross-linking |
| `-L <dir>`, `-l <lib>` | Extra library search dirs and libraries |
| `--entry <sym>`, `--subsystem <name>` | Custom entry point / Windows subsystem |
| `--shared`, `--static`, `--nodefaultlibs`, `--no-compiler-rt` | Linkage mode and default library controls |
| `-g`, `--debug` | Preserve/generate debug symbols (`.pdb` on Windows, DWARF on Linux) |
| `-Xlinker <arg>`, `--dry-run`, `-v` | Pass raw linker flags, print resolved command without running, verbose mode |

---

## Sub-Components

1. **System Linker Detector (`SystemLinkerDetector.h`/`.cpp`):** Scans `PATH`, environment vars, and standard MSYS2/MSVC/LLVM/Linux install roots to find `lld-link`, `link.exe`, `ld.lld`, GNU `ld`, or MinGW `gcc` along with CRT objects and system lib paths.
2. **Linker Driver (`EzLinkerDriver.h`/`.cpp`, `Main.cpp`):** Translates portable `ez-ld` flags into the detected linker's dialect and runs it. Supports `--dry-run` when you want to see the exact underlying command line.
3. **SjLj Exception Runtime (`runtime/EzExceptionRuntime.h`/`.cpp`, `runtime/EzStd.mir`):**
   - Keeps a thread-local stack of `setjmp`/`longjmp` frames paired with `EzCore::RttiDescriptor` type IDs. When `THROW` fires, it walks active frames, checks the type match, and jumps straight to the `CATCH` landing pad — works identically on Windows PE/COFF and Linux ELF64 with zero `libstdc++`/`libunwind` dependency.
   - `runtime/EzStd.mir` holds pure-MIR freestanding implementations of `memcpy`, `memset`, `memmove`, `memcmp`, `bzero`, `abort`, and `exit` for freestanding MIR targets (kept as a `.mir` source file today, not yet pre-archived by CMake).

---

## Quick Examples
```bash
# Link a hosted C11 object with EzMusl (Windows or Linux)
ez-ld --hosted --no-exception-rt --musl-path build/lib/libEzMusl.a app.obj -o app.exe

# Preview the resolved system linker command without running it
ez-ld --dry-run --hosted -g app.obj -o app.exe
```

## Tests (`tests/EzLinkerTestSuite`)
3 GoogleTest binaries (`T_SystemLinkerDetector`, `T_EzLinkerDriver`, `T_EzExceptionRuntime`) + `EzCompilerEndToEnd_12_exceptions_*` + all 21 `EzCompilerEndToEnd_Hosted_*` tests:

```bash
ctest --test-dir build -R "T_(SystemLinkerDetector|EzLinkerDriver|EzExceptionRuntime)|12_exceptions" --output-on-failure
```
