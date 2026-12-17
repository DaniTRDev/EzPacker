# EzPacker

**Version:** `1.0.0-rc.1` (defined in `CMakeLists.txt`) | **Standard:** ISO C++20 | **Build:** CMake 3.27+ & Ninja | **Verification:** Linux CI `165/165` PASS · Windows CI `167/167` PASS · Local (+ SQLite 3.54) `169/169` PASS

**EzPacker** is a self-contained native compiler, code-protection, and linking toolchain written in C++20. It compiles **ISO C11** (freestanding and hosted), **experimental C++20**, and textual **`.mir`** modules directly into native **ELF64 (`.o`)** and **PE/COFF (`.obj`)** binaries and linked executables — without invoking an external assembler (`as` / `ml64`), without splitting high-level IR and machine IR into separate data structures, and without relying on host system C headers.

> **Deep-Dive Architecture Manual:** For the complete multi-diagram design walkthrough, pass-by-pass optimization matrix, register-state progression, and subsystem boundaries, read **[`docs/index.md`](docs/index.md)**.

![EzPacker End-to-End Architecture](docs/assets/architecture-overview.svg)

---

## Core Design Principles

1. **One Unified In-Place IR (`EzMir`) Behind a Strict Target Firewall**  
   Traditional compilers (such as LLVM) build a high-level SSA IR graph, optimize it, discard it, and rebuild a second MachineIR graph for instruction selection and register allocation. EzPacker keeps **one intrusive, PMR-arena-allocated `MirFunction` / `MirBlock` / `MirInstruction` graph** from frontend lowering all the way to binary byte emission, mutating instructions and operands in place across five stages:

   ![Unified In-Place IR Progression](docs/assets/unified-ir-progression.svg)

   To prevent target quirks from leaking into the optimizer, `EzMir` links **only** `EzCore` and `foonathan::lexy`. Middle-end passes query CPU legality, register pressure, immediate ranges, and scaled addressing exclusively through `IMirTargetTransformInfo` (enforced by `cmake -P CMake/CheckTargetAbstractionLint.cmake`).

2. **Build-Time Declarative Meta-Compilation (`EzDsl`)**  
   Instead of hand-maintaining fragile C++ switch tables, `EzDslCli` compiles **8 strongly-typed DSL dialects** (`.tyf`, `.irdf`, `.tdesc`, `.ezcc`/`.ccd`, `.idf`, `.lad`, `.lrd`, `.isf` — including embedded register-bank and bit-encoding sub-grammars) through **10 C++ code generators** into `constexpr` tables and matchers. `EzTriple::TargetTransformInfoAdapter` bridges the generated `TargetDesc` and `LegalizerActionTable` directly to `IMirTargetTransformInfo`.

3. **Dual-Strategy Register Allocation & Shared Lowering (`EzTriple` + `EzTargets`)**  
   `EzTriple` implements target-independent legalization, ABI lowering, maximal-munch instruction selection (including critical-edge `PHI` destruction into cycle-free parallel edge copies), register allocation, frame lowering, block layout, and machine peepholes:
   - **`-O0`**: Fast `LinearScanStrategy` (coalescing disabled) while keeping `ALLOC` stack slots unpromoted so `-O0 -g` binds local C variables directly to frame offsets.
   - **`-O1` / `-O2` / `-Os`**: Chaitin-Briggs `GraphColoringStrategy` with integrated George/Briggs copy coalescing.
   - **Shipped CPUs (`EzTargets`)**: **`X86_64`** (System V AMD64 ELF64 & Win64 PE/COFF, SSE–AVX2) and **`RiscV64`** (RV64GCV + Zba/Zbb/Zbc/Zbs LP64D ELF64, verified under `qemu-riscv64`).

4. **Deterministic Multi-Core Compilation (`-j N`)**  
   `CompilationPipeline` dispatches functions Longest-Processing-Time-First (`LPT`) across `EzCore::ThreadPool`. Each worker owns an isolated `std::pmr::monotonic_buffer_resource` arena, private `MirPassManager`s, and private backend lowering instances, flushing diagnostics, telemetry, and parallel-encoded `CodeSection`s back in `0 .. M-1` declaration order. Outputs are **bit-for-bit identical** across `-j1`, `-j2`, `-j4`, and `-j8` (SHA-256 verified on the 250k+ LOC `sqlite3.c` amalgamation).

5. **Direct Object & Debug Serialization (`EzCodeEmitter`) + Portable `EzMusl` (`EzLinker`)**  
   `EzCodeEmitter` serializes machine bytes directly into `Elf64Writer` / `CoffWriter` along with **DWARF v5** (`.debug_*`) and **CodeView CV8** (`.debug$S`/`.debug$T`). For `--hosted` builds, `EzMusl` stages pure-CMake `musl` 1.2.5 headers and compiles `libEzMusl.a` / `EzMusl.lib` with native Linux `crt1.o` or Win32 `kernel32.dll` shims (`mmap`, futex threads, FD table, Win64 XMM-preserving `setjmp`), linked seamlessly by `ez-ld`.

6. **Pre-Legalization IR Obfuscation & Tiered Virtualization (`EzProtector`)**  
   When `--ezprot-profile <light|balanced|maximum>` is passed to `ezc`, `EzProtector` runs a Kahn-scheduled pass pipeline on SSA `EzMir` *before* target legalization — applying non-linear MBA, control-flow flattening, bi-opaque predicates, SVP anti-DSE, string/constant encryption, and tiered bytecode virtualization (`Fast` register VM / `Ultra` 256-bit hybrid VM). `ProtectorRuntimeBuilder` then compiles and protects the 5 C runtime units under the same profile and links the final protected executable via `ez-ld`.

---

## Quick Start: Build, Verify & Package

> **Important Build Invariants**
> - **Out-of-source builds only:** Root `CMakeLists.txt` rejects in-source builds; always configure `-B build`.
> - **Windows (MSYS2 UCRT64) `PATH`:** Prepend `C:\msys64\ucrt64\bin` and `$PWD\build\bin` to `PATH` before running `cmake --build`, `ctest`, or `ezc.exe` so runtime DLLs resolve cleanly.
> - **Linux case sensitivity:** The CMake directory is `CMake/` (capital `C` and `M`).

### Windows (PowerShell + MSYS2 UCRT64)
```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$PWD\build\bin;$env:PATH"
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
ctest --test-dir build --output-on-failure --timeout 180 -j 8
cmake -P CMake/CheckTargetAbstractionLint.cmake
```

### Linux (GCC / Clang + Ninja)
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j $(nproc)
ctest --test-dir build --output-on-failure --timeout 180 -j $(nproc)
cmake -P CMake/CheckTargetAbstractionLint.cmake
```

### Portable Packaging (`CPack`)
```bash
cpack --config build/CPackConfig.cmake -G ZIP   # Windows (EzPacker-win64)
cpack --config build/CPackConfig.cmake -G TGZ   # Linux   (EzPacker-linux-x86_64)
```

---

## Toolchain CLI Binaries (`build/bin/`)

| Binary | Role | Verified Usage Examples |
| :--- | :--- | :--- |
| **`ezc`** | C11 / C++20* / `.mir` compiler driver; emits `.o`/`.obj`, MIR/ASM dumps, pipeline JSON, or protected executables (`--ezprot-profile`) | `ezc --hosted -O2 -j 4 app.c -o app.obj`<br>`ezc -ffreestanding -O1 -g --target riscv64-unknown-linux-gnu kern.c -o kern.o`<br>`ezc --hosted -O2 --ezprot-profile balanced app.c -o app_prot.exe` |
| **`ez-ld`** | Cross-OS linker driver (`lld-link`, `link.exe`, `ld.lld`, `ld`, `clang`, `gcc`) wiring `EzMusl`, `EzExceptionRuntime`, and CRT | `ez-ld --hosted --no-exception-rt app.obj -o app.exe`<br>`ez-ld --dry-run --hosted -g app.obj -o app.exe` |
| **`ez-protect`** | Standalone `EzProtector` policy validator, platform anti-debug probe inspector, and topological pass-schedule planner | `ez-protect --profile maximum --target x86_64-pc-windows-msvc --plan`<br>`ez-protect --list-passes`<br>`ez-protect --describe-platform` |
| **`EzDslCli`** | Build-time DSL-to-C++20 code generator and AST/symbol inspector for `.tyf`, `.irdf`, `.tdesc`, `.ezcc`, `.idf`, `.lad`, `.lrd`, `.isf` | `EzDslCli --emit-target-desc x86_64.tdesc --target X86_64 -o gen/`<br>`EzDslCli --check-only --dump-symbols riscv64.tdesc` |

---

## Performance Snapshot (`ezc` vs `gcc`, Windows x86_64)

Measured via [`tools/ezc_bench/ezc_bench.py`](tools/README.md) on `bench_workload.c` (FNV integer mixing, 16,384-element Shell sort, 128×128 FP64 matrix multiply, 200k prime sieve):

| Configuration | ME+BE Compile | Link (`ez-ld` / `gcc`) | Hot Execution | `.text` Size | Instructions |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `ezc -O1 -j1` | **25.3 ms** | **77.2 ms** | 13.33 ms | 1.18 KB | 314 |
| `gcc -O1` | 30.0 ms | 88.0 ms | 11.19 ms | 0.97 KB | 244 |
| `ezc -O2 -j1` | **38.0 ms** | **74.4 ms** | **12.75 ms** | **1.39 KB** | **372** |
| `gcc -O2` | 50.0 ms | 81.5 ms | 10.54 ms | — | 362 |

- **Compile throughput:** `ezc` Middle-End + Backend compiles **15.7% faster than GCC at `-O1`** and **24.0% faster at `-O2`**.
- **Scale & Determinism:** Compiles the full 250k+ LOC **SQLite 3.54 amalgamation (`sqlite3.c`)** with bit-for-bit identical SHA-256 object hashes across `-j1` and `-j4`, passing 10,000 SQL queries under both standard `-O2` and `--ezprot-profile light`.

---

## Repository & Documentation Map

Start with **[`docs/index.md`](docs/index.md)** for the unified architectural narrative, then dive into any subsystem guide below:

| Layer | Directory & Guide | Responsibility |
| :--- | :--- | :--- |
| **Architecture Hub** | **[`docs/`](docs/index.md)** | System design manual, 5 SVG architecture diagrams, pass & stage matrices, Doxygen API config. |
| **Foundation** | **[`EzCore/`](EzCore/README.md)** | PMR helpers, `IntrusiveLinkedList`, `DenseBitSet`, `FlexInt` (`libtommath`), `FlexFloat` (`LibBF`), `SourceManager`, `DiagnosticCollector`, `TargetTriple`, `DebugInfo`, `RttiTypeDescriptor`, `ThreadPool`. |
| **Foundation Math** | **[`LibBf/`](LibBf/README.md)** | Vendored Fabrice Bellard `libbf` + `softfp` (`LibBF` target) for host-independent IEEE-754 folding. |
| **Unified IR & Opts** | **[`EzMir/`](EzMir/README.md)** | SSA IR model, `.mir` parser/printer, `IMirTargetTransformInfo` firewall, 4 analysis & 9 transform passes. |
| **Meta-Compiler** | **[`EzDsl/`](EzDsl/README.md)** | 8 DSL dialects (+ 2 embedded sub-grammars) -> Lexy parser -> Sema -> 10 C++20 `constexpr` generators. |
| **Shared Backend** | **[`EzTriple/`](EzTriple/README.md)** | `TargetDesc`, `TargetTransformInfoAdapter`, `TargetLibcallRegistry`, Legalizer, ABI Lowerer, ISel + PHI destruction, LinearScan/GraphColoring RA, FrameLowerer, BlockLayout, TargetPeephole. |
| **CPU Targets** | **[`EzTargets/`](EzTargets/README.md)** | Concrete `X86_64` (SysV ELF64 & Win64 COFF) and `RiscV64` (LP64D RV64GCV/Bitmanip ELF64) backends. |
| **Binary Emitter** | **[`EzCodeEmitter/`](EzCodeEmitter/README.md)** | `CodeSection` node streams, `Elf64Writer`, `CoffWriter`, `Dwarf5Emitter`, `CodeViewEmitter`. |
| **Compiler Driver** | **[`EzCompiler/`](EzCompiler/README.md)** | `ezc` driver, in-process EDG C11/C++20* frontend, LPT `-j N` parallel pipeline, `ProtectorRuntimeBuilder`, JSON telemetry. |
| **Code Protection** | **[`EzProtector/`](EzProtector/README.md)** | `ez-protect` inspector + 13 Kahn-scheduled protection passes (non-linear MBA, CFF, SVP, `Fast`/`Ultra` VM, self-protected C/ASM runtime). |
| **Linker & Unwind** | **[`EzLinker/`](EzLinker/README.md)** | `ez-ld` cross-OS linker driver, `SystemLinkerDetector`, SjLj `EzExceptionRuntime`, pure-MIR `EzStd.mir`. |
| **Bundled Libc** | **[`EzMusl/`](EzMusl/README.md)** | Bundled `musl` 1.2.5 (`EzMusl`), pure-CMake header staging, EDG `compat_include/`, Linux `crt1.o` & Win32 shims. |
| **Verification** | **[`tests/`](tests/README.md)** | 169 CTest targets across 14 suites (unit, E2E, QEMU RV64, GDB/DWARF5/CodeView, YARPGen, SQLite 3.54). |
| **Benchmarks** | **[`tools/`](tools/README.md)** | `ezc_bench` (`ezc_bench.py` + `bench_workload.c`) compile/link/runtime benchmark harness vs GCC/Clang. |
| **Visual Workbench** | **[`web/`](web/README.md)** | Express/TypeScript + React 18/Monaco compiler explorer consuming `ezc --dump-pipeline-json` & Doxygen XML. |

---

## Common Troubleshooting

- **Windows test or `ezc.exe` exits immediately with `-1073741515` (`STATUS_DLL_NOT_FOUND`):** Prepend `C:\msys64\ucrt64\bin;$PWD\build\bin` to `$env:PATH`.
- **Hosted C file segfaults calling POSIX functions (`strdup`, `fdopen`, `fileno`):** `EzMusl` enforces strict ISO C11 namespaces by default; add `#define _POSIX_C_SOURCE 200809L` before `#include` directives so pointer-returning prototypes are visible on 64-bit targets.
- **`ezc --ezprot-profile ...` fails looking for `ez-ld`:** Ensure `ez-ld` is built in the same `build/bin/` directory as `ezc`, because `--ezprot-profile` compiles the 5 C runtime sources and invokes `ez-ld` to output a linked protected binary.
- **RISC-V cross-linker reports `can't link soft-float modules with double-float modules`:** Ensure objects are emitted through `Elf64Writer` (`e_machine == EM_RISCV` sets `e_flags = 0x0004`, `EF_RISCV_FLOAT_ABI_DOUBLE`).

---

## AI Agent Skills & Repository Rules (`.agents/`)

- **[`project-overview`](.agents/skills/project-overview/SKILL.md)** — Source-verified architectural briefing, pass pipelines, invariants, and CLI map for coding agents.
- **[`edit-rules`](.agents/skills/edit-rules/SKILL.md)** — Minimal root-cause edits, mandatory regression tests, `CheckTargetAbstractionLint.cmake` verification, and doc sync.
- **[`git-flow`](.agents/skills/git-flow/SKILL.md)** — Branch naming, Conventional Commits, and PR verification checklist.
