---
name: project-overview
description: Auto-updating high-level resume of EzPacker's architecture, components, binaries, invariants, and test/CI status. Read this first at the start of any task to understand what the project does without scanning files, and update it whenever architecture, targets, CLI, version, invariants, or test counts change.
---

# EzPacker Project Resume (Auto-Updating)

> **Last synced:** `1.0.0-rc.1` (`feat/1.0-release-readiness`)  
> **Rule:** Any agent that adds/removes a subproject, target architecture, major pass, CLI flag, version bump, invariant, or changes CTest/CI counts **must** update this file in the same commit (enforced by `edit-rules`).

## What EzPacker Is (1-Minute Summary)
EzPacker is a self-contained **C++20 compiler toolchain** that compiles **ISO C11** (production-ready, freestanding & hosted), **experimental C++20** (EDG POD/namespaces/refs/`extern "C"`), and **MIR** straight into native **ELF64** / **PE-COFF** object files and linked executables — with **no external assembler** (`as`/`ml64`), a bundled `musl` 1.2.5 C library, a TableGen-style DSL meta-compiler, and an IR-level obfuscation/VM protection suite.

## End-to-End Pipeline
```text
.c/.cpp (EDG in-process) / .mir (Lexy)
  -> EzMir (unified SSA IR + middle-end opts, 100% target-agnostic via IMirTargetTransformInfo)
  -> [optional] EzProtector (MBA, CFF, SVP, tiered Fast/Hardened/Ultra VM, integrity guards)
  -> EzTriple + EzTargets (Legalizer -> ABI -> ISel -> Coalescer -> LinearScan RA -> Layout -> Frame)
  -> EzCodeEmitter (direct byte encoding + branch relaxation -> ELF64 .o / PE-COFF .obj + DWARF5 / CodeView CV8)
  -> EzLinker (ez-ld) + EzMusl / EzExceptionRuntime -> Native Executable
```

## Component Map (Where Things Live)
| Folder | Role |
| :--- | :--- |
| `EzCore/` | Zero-dep foundation: PMR/intrusive lists, `DenseBitSet`, exact `FlexInt`/`FlexFloat`, `SourceManager`, `DiagnosticCollector`, `TargetTriple`, format-neutral `DebugInfo`, `ThreadPool`. |
| `EzMir/` | Unified IR model, `.mir` parser, `IMirTargetTransformInfo`, CFG/liveness/alias/verifier analyses, Inliner, Mem2Reg, NonSsaToSsa, GVN, LoopRotate, LICM, IVSR, Peephole, CFG Simplify, SSA Destruction. |
| `EzDsl/` | 10-dialect meta-compiler (`.tyf`, `.irdf`, `.tdf`, `.rdf`, `.tidf`, `.edf`, `.isdf`, `.lad`, `.lrd`, `.ccdf`) generating constexpr C++ tables and auto-wiring `IMirTargetTransformInfo`. |
| `EzTriple/` | Shared backend lowering passes (`MirLegalizer`, `TargetLibcallRegistry`, `MirAbiLowerer`, `MirInstructionSelector`, Coalescer, LinearScan RA, `MirTargetPeephole`, `MirBlockLayout`, `MirFrameLowerer`). |
| `EzTargets/` | Concrete CPU backends: `X86_64` (Win64 & SysV, SSE/AVX) and `RiscV64` (RV64GCV, Bitmanip, RVV 1.0, LP64D). |
| `EzCodeEmitter/` | In-memory section buffers, branch relaxer loop, `Elf64Writer`, `CoffWriter`, `Dwarf5Emitter`, `CodeViewEmitter`. |
| `EzCompiler/` | `ezc` driver, EDG C/C++ frontend (`EdgWrapper`, `EdgTypeMapper`, `EdgFunctionLowerer`), deterministic LPT `-j N` parallel pipeline, `--time-passes` / `--dump-pipeline-json` telemetry. |
| `EzLinker/` | `ez-ld` cross-OS linker driver (`lld-link`/`link.exe`/`ld.lld`/`ld`/`gcc` auto-detect), SjLj `EzExceptionRuntime`, freestanding `runtime/EzStd.mir`. |
| `EzMusl/` | Bundled `musl` 1.2.5 (`libEzMusl.a`), pure-CMake header staging to `build/bin/include/musl`, EDG `compat_include/`, Linux `crt1` & Windows Win32 shims. |
| `EzProtector/` | `ez-protect` / `--ezprot-profile <none\|light\|balanced\|maximum>`: deterministic MBA/CFF/SVP/encryption, tiered bytecode VM, CRC32C integrity guards, Win/Linux runtime hardening. |
| `LibBf/` | Vendored Bellard `libbf` + `softfp` backing `FlexFloat`. |
| `tests/` | 14 test suites (unit, E2E, RISC-V ELF/QEMU, 4-profile protector matrix, DWARF5/CodeView/GDB smoke, YARPGen differential, 250k+ LOC SQLite 3.54 amalgamation). |
| `tools/` | `ezc_bench` (`ezc_bench.py`) benchmark harness comparing `ezc` vs `gcc`/`clang`. |
| `web/` | Express/TS + React/Monaco visual compiler workbench consuming `--dump-pipeline-json`. |

## Main Binaries (`build/bin/`)
- `ezc` — Compiler driver (`-O0/-O1/-O2/-Os`, `-j N`, `--target`, `-fhosted`/`-ffreestanding`, `-g`, `--ezprot-profile`, `--emit-mir`, `--dump-pipeline-json`).
- `ez-ld` — Cross-OS linker driver (`--hosted`, `--musl-path`, `--no-exception-rt`, `--ezprot`, `-g`, `--dry-run`).
- `ez-protect` — Standalone protection CLI.
- `EzDslCli` — DSL-to-C++ generator (invoked by CMake).

## Critical Invariants & Gotchas (Don't Break These)
1. **`EzMir` target boundary:** `EzMir` must NEVER include or link `EzTriple`/`EzTargets`. Always verify `cmake -P CMake/CheckTargetAbstractionLint.cmake` == **0 violations**.
2. **Out-of-source builds only:** Build in `build/` (`cmake -B build -G Ninja`); root `CMakeLists.txt` blocks in-source builds.
3. **Windows MSYS2 UCRT64 `PATH`:** Prepend `C:\msys64\ucrt64\bin;$PWD\build\bin` to `PATH` before building or running `ctest`/`ezc`.
4. **Deterministic `-j N` builds:** Parallel LPT workers use 1 MB per-worker PMR arenas and merge in declaration order; `-j1`/`-j2`/`-j4`/`-j8` must stay bit-for-bit identical.
5. **Runtime link split:** `TargetLibcallRegistry` (`EzTriple`) is compile-time metadata only; actual definitions come from `libEzMusl.a`, `libEzExceptionRuntime.a`, or `EzStd.mir` at link time.
6. **RISC-V 64 invariants:** `Elf64Writer` sets `e_flags = 0x0004` (`EF_RISCV_FLOAT_ABI_DOUBLE`); `x1` (`ra`) is reserved in RA; non-leaf functions force `s0`+`ra` save/restore; `BranchRel32` -> `R_RISCV_JAL` (17, addend `0`); global addrs materialize via `LUI`+`ADDI` (`R_RISCV_HI20`/`R_RISCV_LO12_I`).
7. **`EzMusl` POSIX macros:** Files using POSIX APIs (`strdup`, `fdopen`, etc.) need `#define _POSIX_C_SOURCE 200809L`.
8. **CI trigger:** `.github/workflows/ci.yml` runs full Linux + Windows jobs only on pushes to `master` (or manual `workflow_dispatch`); `.github/workflows/release.yml` runs on `v*` tags.

## Current Verification & Benchmark Baseline
- **CI:** Linux `165/165` PASS (~4.4s, includes 6 live `qemu-riscv64` runs + live `gdb` DWARF5 smoke + 20 Musl tests); Windows `167/167` PASS (~17.7s); Local Windows w/ SQLite `169/169` PASS.
- **Performance vs GCC (Windows x86_64):** `ezc` ME+BE compile is **15.7% faster at `-O1`** (25.3 vs 30.0 ms) and **24.0% faster at `-O2`** (38.0 vs 50.0 ms); `-O2` hot runtime is 12.75 ms vs GCC 10.54 ms (1.21x).

## Auto-Update Protocol
Update this file whenever a change affects any of the following:
- `EZPACKER_VERSION_STRING` in `CMakeLists.txt`
- Adding/removing a subproject, target architecture, binary, or major pass
- New/changed CLI flags or `EzProtector` presets
- New hard-won architectural invariants or gotchas
- CTest target counts, CI workflow triggers, or benchmark baselines
