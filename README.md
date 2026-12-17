# EzPacker

**Version:** `1.0.0-rc.1` (SemVer — single source of truth in `CMakeLists.txt`)  
**Language:** ISO C++20 | **Build:** CMake 3.27+ (Ninja recommended) | **License:** MIT | **CI:** Linux `165/165` PASS, Windows `167/167` PASS, Local (w/ SQLite) `169/169` PASS

EzPacker is a full compiler toolchain built from scratch in C++20: an **ISO C11** (production-ready, freestanding & hosted) + **experimental C++20** frontend (EDG in-process), a target-agnostic SSA IR and optimizer (`EzMir`), a TableGen-style multi-dialect DSL (`EzDsl`), a shared lowering backend (`EzTriple`) with `x86_64` and `riscv64` targets (`EzTargets`), direct ELF64/PE-COFF binary emission (`EzCodeEmitter`), a linker driver (`EzLinker`), a bundled `musl` libc (`EzMusl`), and an IR-level code obfuscation & VM protection suite (`EzProtector`).

---

## How the Whole Thing Fits Together

Instead of shelling out to `as` or stuffing target-specific hacks into the optimizer, everything flows through one IR (`EzMir`) and strict layer boundaries. `EzMir` literally cannot include anything from `EzTriple` or `EzTargets` — if an optimizer pass needs to know something about the CPU, it asks `IMirTargetTransformInfo` (which `EzDsl` generates automatically from the target's `.tdf` and `.lad` files).

```mermaid
flowchart TD
    C[".c / .cpp source"] --> EDG["EDG Frontend (in-process)"]
    MIR[".mir text"] --> Parser["MirParser (Lexy)"]
    EDG --> IR["EzMir (SSA + Middle-End Opts)"]
    Parser --> IR
    TTI["IMirTargetTransformInfo (DSL-generated)"] -.->|cost & legality queries| IR
    IR --> Opt{"--ezprot-profile?"}
    Opt -->|yes| Prot["EzProtector (MBA / CFF / SVP / Tiered VM)"]
    Opt -->|no| BE["EzTriple + EzTargets (Legalizer -> ABI -> ISel -> RA -> Frame)"]
    Prot --> BE
    BE --> Emit["EzCodeEmitter (ELF64 .o / PE-COFF .obj + DWARF5 / CodeView)"]
    Emit --> LD["EzLinker (ez-ld) + EzMusl / EzExceptionRuntime"]
    LD --> Bin["Native Executable"]
```

### Compile-Time vs Link-Time Runtime Contract
A common question when digging into the repo is how `TargetLibcallRegistry`, `EzMusl`, `EzExceptionRuntime`, and `EzStd.mir` relate to each other. Short version:
- **Compile time (`EzTriple/Libcall`):** `TargetLibcallRegistry` is just metadata. When the legalizer hits an op the CPU doesn't have (like `i128` divide or a bulk `memcpy`), it looks up the right external symbol name for the target ABI and emits a `CALL` to it. No code lives there.
- **Link time (`EzLinker` + `EzMusl`):** `ez-ld` stitches in the actual implementations — `libEzMusl.a` for hosted C11/POSIX programs, `libEzExceptionRuntime.a` for MIR `TRY`/`THROW`/`CATCH` SjLj unwinding, and `EzStd.mir` for freestanding pure-MIR runtime helpers.

---

## Good to Know Before You Touch Anything

1. **Out-of-source builds only:** Root `CMakeLists.txt` blocks in-source builds with `FATAL_ERROR`. Always configure into `build/` (`cmake -B build -G Ninja`).
2. **Windows (MSYS2 UCRT64) PATH gotcha:** Always put `C:\msys64\ucrt64\bin` and `<repo>\build\bin` at the front of `PATH` before running `cmake --build`, `ctest`, `ezc.exe`, or `ezc_bench.py`. Otherwise Windows silently fails to load UCRT64 DLLs and tests exit with weird status codes.
3. **Linux is case-sensitive:** The CMake helper folder is `CMake/` (capital `C` and `M`), so always run `cmake -P CMake/CheckTargetAbstractionLint.cmake`, not `cmake/...`.
4. **Strict `EzMir` boundary:** `EzMir` must never depend on `EzTriple` or `EzTargets`. Run `cmake -P CMake/CheckTargetAbstractionLint.cmake` — it has to stay at **0 violations**.
5. **Versioning (`1.0.0-rc.1`):** Defined in one place in `CMakeLists.txt` (`PROJECT_VERSION` + `EZPACKER_VERSION_PRERELEASE` -> `EZPACKER_VERSION_STRING`) and automatically fed into `ezc`, `EzDslCli`, `DebugInfo.h`, and `docs/Doxyfile`.
6. **Where the binaries land:** Everything builds into `build/bin/`: `ezc`, `ez-ld`, `ez-protect`, and `EzDslCli`.
7. **POSIX functions under `EzMusl`:** `EzMusl` follows strict ISO C11 headers by default. If your hosted C file calls POSIX functions like `strdup` or `fdopen`, put `#define _POSIX_C_SOURCE 200809L` at the top so the compiler sees the real prototype instead of assuming an implicit 32-bit `int` return.

---

## Quick Build, Test & Package

```powershell
# Windows (PowerShell + MSYS2 UCRT64)
$env:PATH = "C:\msys64\ucrt64\bin;$PWD\build\bin;$env:PATH"
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
ctest --test-dir build --output-on-failure --timeout 180 -j 8
cmake -P CMake/CheckTargetAbstractionLint.cmake
```

```bash
# Linux
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j $(nproc)
ctest --test-dir build --output-on-failure --timeout 180 -j $(nproc)
cmake -P CMake/CheckTargetAbstractionLint.cmake
```

### Packaging, CI & Releases
- **Local package:** Run `cpack --config build/CPackConfig.cmake -G ZIP` (Windows) or `-G TGZ` (Linux). `CMake/InstallRules.cmake` bundles the CLI tools, shared libs, `libEzMusl.a`, freestanding headers, and staged musl headers into a portable archive.
- **GitHub Actions CI (`.github/workflows/ci.yml`):** Full CI runs only on pushes to `master` (or manual `workflow_dispatch`) so feature branches don't burn runner minutes on every WIP push. Both Linux and Windows jobs upload downloadable `.tar.gz` / `.zip` artifacts (`EzPacker-linux-x86_64`, `EzPacker-win64`).
- **Tagged Releases (`.github/workflows/release.yml`):** Pushing a `v*` tag (e.g., `v1.0.0`) builds both platforms, runs `cpack`, and publishes a GitHub Release with SHA-256 checksums.

---

## CLI Cheat Sheet

| Binary | What it does | Everyday Example |
| :--- | :--- | :--- |
| `ezc` | Compiles `.c`/`.cpp`/`.mir` to `.o`/`.obj` (or dumps MIR/JSON) | `ezc --hosted -O2 -j 4 app.c -o app.obj` |
| `ez-ld` | Links objects with `EzMusl` / CRT / system linker | `ez-ld --hosted --no-exception-rt --musl-path build/lib/libEzMusl.a app.obj -o app.exe` |
| `ez-protect` | Runs standalone MIR/binary protection | `ez-protect --profile balanced input.mir -o protected.mir` |
| `EzDslCli` | Compiles `.tdf`/`.isdf`/`.lad` DSL specs into C++ | `EzDslCli --generator target-desc target.tdf -o generated/` |

### Benchmark Snapshot (`ezc` vs `gcc`, Windows x86_64)
Full tables, SQLite 3.54 amalgamation results, and reproduction steps are in **[tests/README.md](tests/README.md)**.

| Config | ME+BE Compile | Link | Hot Run | `.text` (obj) | Instrs |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `ezc -O1 -j1` | **25.3 ms** | **77.2 ms** | 13.33 ms | 1.18 KB | 314 |
| `gcc -O1` | 30.0 ms | 88.0 ms | 11.19 ms | 0.97 KB | 244 |
| `ezc -O2 -j1` | **38.0 ms** | **74.4 ms** | **12.75 ms** | **1.39 KB** | **372** |
| `gcc -O2` | 50.0 ms | 81.5 ms | 10.54 ms | — | 362 |

- **Compile speed:** `ezc` beats GCC by **15.7% at `-O1`** and **24.0% at `-O2`**.
- **Determinism:** Bit-for-bit identical objects across `-j1`, `-j2`, `-j4`, `-j8` (verified on 250k+ LOC `sqlite3.c`).

---

## Component Deep-Dive Guides

Every subproject has its own standalone markdown guide with its design approach, process graphs, concrete examples, invariants, and test commands:

| Subproject | What's Inside the Guide |
| :--- | :--- |
| **[EzCore](EzCore/README.md)** | Arena/intrusive containers (`IntrusiveLinkedList`, `DenseBitSet`), exact math (`FlexInt`/`FlexFloat`), `SourceManager`/diagnostics, `TargetTriple`, format-neutral `DebugInfo`, `ThreadPool`. |
| **[EzMir](EzMir/README.md)** | SSA IR data model, `.mir` syntax, `IMirTargetTransformInfo`, exact `-O0`/`-O1`/`-O2` pass pipeline graph, before/after pass examples, and verifier invariants. |
| **[EzDsl](EzDsl/README.md)** | The 10 DSL dialects, Lexy -> Sema -> C++ CodeGen pipeline graph, real `.tdf`/`.isdf`/`.lad` snippets, and how `IMirTargetTransformInfo` gets auto-wired. |
| **[EzTriple](EzTriple/README.md)** | Shared backend lowering pipeline graph (`Legalizer` -> `ABI` -> `ISel` -> `Coalescer` -> `LinearScan RA` -> `BlockLayout` -> `Frame`), `TargetLibcallRegistry` contract, and examples. |
| **[EzTargets](EzTargets/README.md)** | `x86_64` (Win64/SysV) & `riscv64` (RV64GCV/LP64D) backend architecture, ISA/ABI invariants (`ra` reservation, `LUI`+`ADDI` relocs, `e_flags`), and how to add a new CPU target. |
| **[EzCodeEmitter](EzCodeEmitter/README.md)** | Direct byte encoding, branch relaxation loop, `TargetCodeRelocationType` -> ELF64/COFF mapping table, and DWARF v5 / CodeView CV8 serialization. |
| **[EzCompiler](EzCompiler/README.md)** | `ezc` CLI flags table, EDG C/C++ lowering, LPT `-j N` deterministic parallel pipeline graph, `-O0 -g` local debug binding, and JSON telemetry. |
| **[EzLinker](EzLinker/README.md)** | `ez-ld` CLI flags table, linker auto-detection flow, runtime link contract (`EzMusl`, `EzExceptionRuntime`, `EzStd.mir`), and SjLj exception unwinding. |
| **[EzMusl](EzMusl/README.md)** | Bundled `musl` 1.2.5 header staging, EDG `compat_include/`, Linux `crt1` vs Windows Win32 shims, and `_POSIX_C_SOURCE` gotchas. |
| **[EzProtector](EzProtector/README.md)** | Protection pipeline graph, preset matrix (`none`/`light`/`balanced`/`maximum`), MBA/CFF/SVP/VM examples, and OS hardening runtime. |
| **[LibBf](LibBf/README.md)** | Vendored Bellard `libbf` + `softfp` backing `FlexFloat` for deterministic cross-compile IEEE-754 folding. |
| **[tests](tests/README.md)** | Full 169-target test breakdown, CI matrix (Linux QEMU/GDB + Windows), CTest label filters, and full GCC benchmark tables. |
| **[tools](tools/README.md)** | `ezc_bench` (`ezc_bench.py` + `bench_workload.c`) benchmark runner comparing `ezc` vs `gcc`/`clang`. |
| **[web](web/README.md)** | Express/TypeScript + React/Monaco visual compiler explorer (pass diffs, CFG, liveness, stack frames, object/debug viewers). |

---

## Troubleshooting

- **Windows test crashes immediately with no output / exit code `-1073741515`:** Missing MSYS2 UCRT64 DLLs in `PATH`. Run `$env:PATH = "C:\msys64\ucrt64\bin;$PWD\build\bin;$env:PATH"`.
- **CMake fails with `In-source builds are not allowed`:** Delete any stray `CMakeCache.txt` / `CMakeFiles/` in repo root and run `cmake -B build -G Ninja`.
- **Linux hosted test segfaults on `strdup`, `fdopen`, or `strndup`:** Add `#define _POSIX_C_SOURCE 200809L` at the top of the C file so `EzMusl` exposes the pointer-returning prototype.
- **RISC-V cross-link says `can't link soft-float modules with double-float modules`:** Make sure the object was emitted by `Elf64Writer` with `EF_RISCV_FLOAT_ABI_DOUBLE` (`0x0004`) set in `e_flags` (covered by `TestElf64RiscV64SetsLp64dFloatAbiFlag`).

---

## Agent Skills & Repo Rules (`.agents/`)

AI agents working on EzPacker have project-scoped skills and rules — read them before editing or committing:

- **[project-overview](.agents/skills/project-overview/SKILL.md)** — Auto-updating at-a-glance project resume (architecture, component map, binaries, invariants, CI/benchmark status) so agents understand EzPacker immediately without scanning files.
- **[git-flow](.agents/skills/git-flow/SKILL.md)** — Local branch creation, Conventional Commits with bug/test reporting, and PR checklist.
- **[edit-rules](.agents/skills/edit-rules/SKILL.md)** — Only change code when needed; report bugs in commits; add & document regression tests for every fix; sync internal and external docs on every code change.
- **[graphify rule](.agents/rules/graphify.md)** & **[graphify workflow](.agents/workflows/graphify.md)** — Query `graphify-out/` before broad greps for architecture questions, and run `graphify update .` after code edits.
