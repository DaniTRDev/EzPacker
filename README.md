# EzPacker

**Version:** `1.0.0-rc.1` (SemVer — single source of truth in `CMakeLists.txt`)
**Language:** ISO C++20 | **Build:** CMake 3.27+ (Ninja recommended) | **License:** MIT | **Tests:** 169 / 169 PASS

EzPacker is a modular **ISO C11** (production-ready, freestanding & hosted), **experimental C++20** (EDG POD/namespace/`extern "C"`), and **MIR** compiler toolchain, DSL-driven multi-target backend, linker driver, bundled `musl` C library, and MIR/binary protection suite.

## Compilation Pipeline
```
  .c / .cpp (EDG in-process)  ──┐
  .mir (Lexy parser)          ──┴─► EzMir (SSA + middle-end opts, target-agnostic via IMirTargetTransformInfo)
                                      │
                                      ├─► [optional] EzProtector (MBA, CFF, SVP, tiered VM, integrity)
                                      ▼
                                    EzTriple + EzTargets (Legalizer, ABI, ISel, Coalescer, LinearScan RA, Frame)
                                      │   Targets: x86_64 (Win64 & SysV, SSE/AVX), riscv64 (RV64GCV + Bitmanip + RVV 1.0)
                                      ▼
                                    EzCodeEmitter (ELF64 .o / PE-COFF .obj + DWARF v5 / CodeView CV8)
                                      ▼
                                    EzLinker (ez-ld) + EzMusl (hosted C11/POSIX) ─► Native executable
```

---

## Good to Know Before Anything
1. **Out-of-source builds only:** Root `CMakeLists.txt` blocks in-source builds with `FATAL_ERROR`. Always build in `build/` (`cmake -B build -G Ninja`).
2. **Windows (MSYS2 UCRT64) PATH:** Always prepend `C:\msys64\ucrt64\bin` and `<repo>\build\bin` to `PATH` before running `cmake --build`, `ctest`, `ezc.exe`, or `ezc_bench.py`, otherwise UCRT64 shared DLLs fail to load silently.
3. **Strict `EzMir` boundary:** `EzMir` must never depend on `EzTriple` or `EzTargets`. All target queries go through `IMirTargetTransformInfo` (DSL-generated). Verify with `cmake -P cmake/CheckTargetAbstractionLint.cmake` (0 violations).
4. **Versioning (`1.0.0-rc.1`):** Defined once in `CMakeLists.txt` (`PROJECT_VERSION` + `EZPACKER_VERSION_PRERELEASE` -> `EZPACKER_VERSION_STRING`) and propagated to `ezc`, `EzDslCli`, `DebugInfo.h`, and `docs/Doxyfile`.
5. **Main binaries in `build/bin/`:** `ezc` (compiler driver), `ez-ld` (linker driver), `ez-protect` (protector CLI), `EzDslCli` (DSL meta-compiler).
6. **Headers:** Freestanding C11 headers live in `include/freestanding/`; hosted C11/POSIX headers come from `EzMusl` (staged into `build/bin/include/musl`).

---

## Quick Build, Test & Benchmark

```powershell
# Windows (PowerShell + MSYS2 UCRT64)
$env:PATH = "C:\msys64\ucrt64\bin;$PWD\build\bin;$env:PATH"
cmake -B build -G Ninja
cmake --build build -j 8
ctest --test-dir build --output-on-failure --timeout 120 -j 8
cmake -P cmake/CheckTargetAbstractionLint.cmake
```

```bash
# Linux
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j $(nproc)
ctest --test-dir build --output-on-failure --timeout 120 -j $(nproc)
```

### Benchmark Snapshot (`ezc` vs `gcc`, Windows x86_64)
Full tables, SQLite 3.54 amalgamation results, and reproduction commands live in **[tests/README.md](tests/README.md)**.

| Config | ME+BE Compile | Link | Hot Run | `.text` (obj) | Instrs |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `ezc -O1 -j1` | **25.3 ms** | **77.2 ms** | 13.33 ms | 1.18 KB | 314 |
| `gcc -O1` | 30.0 ms | 88.0 ms | 11.19 ms | 0.97 KB | 244 |
| `ezc -O2 -j1` | **38.0 ms** | **74.4 ms** | **12.75 ms** | **1.39 KB** | **372** |
| `gcc -O2` | 50.0 ms | 81.5 ms | 10.54 ms | — | 362 |

- **Compile speed:** `ezc` is **15.7% faster than GCC at `-O1`** and **24.0% faster at `-O2`**.
- **Determinism:** Bit-for-bit identical objects across `-j1`, `-j2`, `-j4`, `-j8` (verified on 250k+ LOC `sqlite3.c`).

---

## Subprojects

Every subproject has its own independent `README.md` detailing its internal sub-components, the problems they solve, how they work, and how to run its tests:

| Subproject | Core Problem Solved & Key Sub-Components |
| :--- | :--- |
| **[EzCore](EzCore/README.md)** | Zero-dependency foundation: PMR/intrusive containers (`IntrusiveLinkedList`, `DenseBitSet`), exact compile-time math (`FlexInt`/`FlexFloat`), `SourceManager`/diagnostics, `TargetTriple`, format-neutral `DebugInfo`, `ThreadPool`. |
| **[EzMir](EzMir/README.md)** | Target-agnostic SSA IR & middle-end optimizer: MIR model, `.mir` parser, `IMirTargetTransformInfo`, CFG/liveness/alias/verifier analyses, Inliner, Mem2Reg, NonSsaToSsa, GVN, LoopRotate, LICM, IVSR, Peephole, CFG Simplify, SSA Destruction. |
| **[EzDsl](EzDsl/README.md)** | Eliminates target/IR C++ boilerplate: 10-dialect Lexy parser, cross-dialect `Sema`, 10 C++ generators (including auto-wired `IMirTargetTransformInfo`), and `EzDslCli`. |
| **[EzCodeEmitter](EzCodeEmitter/README.md)** | Assembler-free binary emission: section/fixup buffers, `Elf64Writer`, `CoffWriter`, `Dwarf5Emitter`, and `CodeViewEmitter`. |
| **[EzTriple](EzTriple/README.md)** | Shared target-generic backend lowering: `TargetTransformInfoAdapter`, `MirLegalizer`, `TargetLibcallRegistry`, `MirAbiLowerer`, `MirInstructionSelector`, Coalescer + Linear-Scan RA, `MirTargetPeepholePass`, `MirBlockLayoutPass`, `MirFrameLowerer`. |
| **[EzCompiler](EzCompiler/README.md)** | `ezc` driver & parallel compilation: CLI/target resolver, in-process EDG C/C++ frontend (`EdgTypeMapper`, `EdgFunctionLowerer`), LPT `-j N` deterministic worker pipeline, `PipelineTelemetry`, `EmissionEngine`. |
| **[EzTargets](EzTargets/README.md)** | Isolated ISA backends (`X86_64` Win64/SysV SSE/AVX, `RiscV64` RV64GCV/Bitmanip/RVV 1.0): DSL specs + lowering, ISel, RA, frame, encoder, branch relaxer, relocation resolver. |
| **[EzLinker](EzLinker/README.md)** | Cross-OS linking & exceptions: `SystemLinkerDetector`, `EzLinkerDriver` (`ez-ld`), and portable SjLj `EzExceptionRuntime`. |
| **[EzMusl](EzMusl/README.md)** | Self-contained hosted C11/POSIX libc (`musl` 1.2.5): pure-CMake header staging, EDG `compat_include/`, `libEzMusl.a`, and Linux `crt1` / Windows Win32 shims. |
| **[EzProtector](EzProtector/README.md)** | IR-level & runtime code protection (`ez-protect`): deterministic policy pipeline, MBA/CFF/SVP/encryption passes, tiered Fast/Hardened/Ultra VM, integrity guards, and Win/Linux runtime hardening. |
| **[LibBf](LibBf/README.md)** | Exact cross-compile IEEE-754 floating-point math: vendored Bellard `libbf` + `softfp` backing `FlexFloat`. |
| **[tests](tests/README.md)** | Verification & performance tracking: all 169 CTest targets (unit, E2E, RISC-V ELF/QEMU, EzProtector 4-profile matrix, `-g` debugger smoke, YARPGen differential, SQLite amalgamation) and full GCC benchmark tables. |
| **[tools](tools/README.md)** | Reproducible performance harness: `ezc_bench` (`ezc_bench.py` + `bench_workload.c`) comparing `ezc` vs `gcc`/`clang`. |
| **[web](web/README.md)** | Visual compiler debugger: Express/TypeScript API (`compiler`, `parser`, `objectParser`) + React/Monaco workbench (pass diffs, CFG, liveness, stack, object/debug viewers). |

---

## Agent Skills & Repo Rules (`.agents/`)

AI agents working on EzPacker have the following project-scoped skills and rules available — read and follow them before editing or committing:

- **[git-flow](.agents/skills/git-flow/SKILL.md)** — Standard Git workflow: creating local feature/fix/perf/docs branches, Conventional Commit format with bug/test reporting, and PR checklist.
- **[edit-rules](.agents/skills/edit-rules/SKILL.md)** — Strict editing policy: only change code when truly needed; report any discovered bug in the commit; add & document a regression test for every bug fix; sync internal (comments/headers) and external (`README.md`) docs on every code change.
- **[graphify rule](.agents/rules/graphify.md)** & **[graphify workflow](.agents/workflows/graphify.md)** — Query `graphify-out/` before broad greps for architecture questions, and run `graphify update .` after code edits.
