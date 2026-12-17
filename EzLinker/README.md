# EzLinker (`ez-ld`)

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzLinkerLib` (shared), `ez-ld` (CLI executable), `EzExceptionRuntime` (static)

`EzLinker` provides EzPacker's cross-platform linker driver (`ez-ld`), host system-linker discovery engine (`SystemLinkerDetector`), and portable SjLj exception runtime (`EzExceptionRuntime`).

---

## Linker Discovery & Dialect Translation Flow

```mermaid
flowchart TD
    In["Input Objects (.o / .obj / .a / .lib) + ez-ld Flags"] --> Det["SystemLinkerDetector (scans PATH, LLVM, MSYS2, VS2022, /usr/bin)"]
    Det --> OS{"Target Triple / Host"}
    OS -->|"Windows"| Win["Precedence: lld-link -> link.exe -> ld.lld -> ld -> clang -> gcc"]
    OS -->|"Linux / ELF"| Lin["Precedence: ld.lld -> ld.gold -> ld.bfd -> ld -> clang -> gcc"]
    In --> RT{"Automatic Runtime Wiring"}
    RT -->|"--hosted"| Musl["EzMusl (libEzMusl.a / EzMusl.lib) + Linux crt1.o or kernel32"]
    RT -->|"Default (unless --no-exception-rt)"| Exc["EzExceptionRuntime (SjLj stack + RTTI match)"]
    RT -->|"--ezprot / --protector-runtime"| Prot["EzProtectorRuntime[_protected]"]
    Win --> Out["Native Executable / Shared Library"]
    Lin --> Out
    Musl --> Win
    Musl --> Lin
    Exc --> Win
    Exc --> Lin
    Prot --> Win
    Prot --> Lin
```

`EzLinkerDriver` translates portable `ez-ld` options into the exact dialect required by the discovered backend:
- **MSVC / `lld-link`:** `/nologo`, `/out:`, `/libpath:`, `/entry:mainCRTStartup`, `/subsystem:console`, `kernel32.lib user32.lib`, `/debug`.
- **Raw ELF / MinGW `ld` (`ld.lld`, `ld.bfd`, `ld.gold`):** `crt1.o` (non-Windows `--hosted`), `-L`/`-l`, `-e mainCRTStartup` (Windows), `-lgcc` or `-lkernel32`.
- **Compiler drivers (`clang`, `gcc`):** `-nostdlib`, `-Wl,-e,...`, pass-through `-Xlinker` flags.

---

## Complete `ez-ld` CLI Reference (`EzLinker/src/Main.cpp`)

| Flag | Description |
| :--- | :--- |
| `<inputs...>` | Input object files and static archives (`.o`, `.obj`, `.a`, `.lib`) |
| `-o`, `--output <path>` | Output executable or shared library path |
| `--hosted` / `--freestanding` | Link bundled `EzMusl` (+ `crt1.o` on Linux / `kernel32` on Windows) vs. bare freestanding |
| `--musl-path <path>` | Explicit override path to `libEzMusl.a` / `EzMusl.lib` |
| `--no-exception-rt` | Omit `EzExceptionRuntime` (recommended for pure freestanding/C binaries that do not use exceptions) |
| `--ezprot`, `--protector-runtime <path>` | Link `EzProtectorRuntime` (or custom protected runtime archive) |
| `--linker <name\|path>` | Override auto-detected system linker (e.g. `--linker lld-link`, `--linker gcc`) |
| `--target <triple>` | Target triple guiding linker dialect and CRT selection |
| `-L <dir>`, `-l <lib>` | Append library search paths and libraries (repeatable) |
| `--entry <symbol>`, `--subsystem <name>` | Override entry symbol and Windows PE subsystem (`console`, `windows`) |
| `--shared`, `--static` | Emit a shared library (`.dll`/`.so`) or force static linking |
| `--nodefaultlibs`, `--no-compiler-rt` | Suppress default OS/compiler runtime libraries |
| `-g`, `--debug` | Preserve debug sections / emit `.pdb` on Windows |
| `-Xlinker <arg>` | Forward raw argument directly to the underlying system linker (repeatable) |
| `--dry-run`, `-v` / `--verbose` | Print resolved system-linker command without executing; verbose discovery logs |

---

## Runtime Components (`EzLinker/runtime/`)

1. **`EzExceptionRuntime` (`EzExceptionRuntime.h` / `.cpp`):**
   - Implements a thread-local Setjmp/Longjmp (`SjLj`) frame stack (`EzExceptionFrame` with a 256-byte `EzJmpBuf`), naked assembly `__ez_setjmp` / `__ez_longjmp` implementations for **Win64**, **System V `x86_64`**, and **RV64GC**, plus `__ez_try_enter`, `__ez_try_leave`, `__ez_throw` (traps via `__builtin_trap()` if uncaught), and `__ez_catch_matches` (`EzCore::RttiTypeDescriptor::isA`).
   - **Current 1.0 ISel Status:** Backend instruction selectors lower MIR `THROW` to `__ez_throw` and `CATCH` to `__ez_get_current_exception`, while `selectTRY` currently jumps unconditionally into `%try_body` without auto-inserting `__ez_try_enter`/`__ez_setjmp` (full automatic `TRY` frame lowering is scheduled alongside C++ EH in `1.1.x`).
2. **`EzStd.mir` (`EzLinker/runtime/EzStd.mir`):**
   - Pure-MIR freestanding reference implementations of `@memcpy`, `@memset`, `@bzero`, `@memmove`, `@memcmp`, and halting `@abort` / `@exit`. Kept in-tree as a source-level `.mir` module (not pre-archived or auto-linked by CMake/`ez-ld`).

---

## Tests (`tests/EzLinkerTestSuite/`)

3 GoogleTest binaries (`T_SystemLinkerDetector`, `T_EzLinkerDriver`, `T_EzExceptionRuntime`) plus all hosted E2E link tests:

```bash
ctest --test-dir build -R "T_(SystemLinkerDetector|EzLinkerDriver|EzExceptionRuntime)|12_exceptions" --output-on-failure
```
