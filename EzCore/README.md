# EzCore

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzCore` (shared library)

Foundational utilities shared by every subproject in EzPacker. Zero dependencies on `EzMir`, `EzTriple`, or any target backend.

## Sub-Components

### 1. Memory & Intrusive Containers (`HelperClasses/`, `EzCommonStd.h`)
- **Problem:** Compilers allocate millions of short-lived IR instructions, operands, and liveness bitsets. Standard `std::list` / `std::vector<bool>` heap churn dominates compile time and causes pointer chasing.
- **How it works:**
  - `IntrusiveLinkedList<T>`: Embeds `prev`/`next` pointers directly inside IR nodes (`MirInstruction`, `MirBlock`), giving O(1) splice/insert/erase with zero extra heap allocations and stable iterators during pass rewrites.
  - `DenseBitSet`: Packed `uint64_t` word array with hardware-friendly wordwise bitwise `OR`/`AND`/`ANDNOT` and `__builtin_ctzll` iteration, used by CFG dominators, liveness sets, and register allocator interference/live intervals.
  - PMR (`std::pmr::monotonic_buffer_resource`) helpers and `NameRegistry`: Let per-function worker threads allocate IR/RA scratch state from thread-local arenas and free everything in O(1) when a function finishes.

### 2. Arbitrary-Precision Compile-Time Arithmetic (`FlexNumber/`, `LibBFWrapper.h`)
- **Problem:** Host C++ `int64_t`/`double` cannot faithfully represent 128-bit/arbitrary-width integers, non-power-of-two bitfields, or cross-compiled IEEE-754 rounding without host-FPU drift or UB on signed overflow.
- **How it works:**
  - `FlexInt`: Arbitrary-bit-width integer backed by `libtommath`, carrying explicit bit-width and signed/unsigned extension semantics (`sext`, `zext`, `trunc`, wrapping arithmetic). Used by MIR constants, constant folding, and IVSR stride math.
  - `FlexFloat`: Arbitrary-precision IEEE-754 float backed by `LibBf`, ensuring deterministic compile-time constant folding across `f32`/`f64` regardless of host CPU/FPU state.

### 3. Diagnostics & Source Spans (`Diagnostics/`, `SourceManager/`)
- **Problem:** Errors can originate from C/C++ source files (via EDG), `.mir` text, or `.tdf`/`.isdf` DSL files, and multiple threads may emit diagnostics concurrently.
- **How it works:**
  - `SourceManager` / `GenericSourceManager`: Interns file buffers and maps byte offsets to `(file, line, column)` spans (`SourceReference`) without duplicating file paths in every AST/IR node.
  - `DiagnosticCollector` + `DiagnosticBuilder` + `DiagnosticListener` + `DiagnosticScope`: Structured severity levels (`Trace`, `Debug`, `Info`, `Warning`, `Error`, `Fatal`) with fluent span formatting and listener sinks so CLI, tests, and the Web Explorer consume the same diagnostics.

### 4. Target Triple Parser (`TargetTriple.h`)
- **Problem:** Every stage (frontend, legalizer, object writer, linker driver) needs to agree on architecture, OS, ABI, and object format without string-comparing ad-hoc flags.
- **How it works:** Parses `<arch>-<vendor>-<os>-<abi>` strings (e.g. `x86_64-pc-windows-msvc`, `x86_64-unknown-linux-gnu`, `riscv64-unknown-linux-gnu`) into typed enums for arch (`X86_64`, `RiscV64`, `AArch64`), OS (`Windows`, `Linux`), ABI (`Win64`, `SysV`, `LP64D`), and object format (`COFF`, `ELF64`).

### 5. Target-Independent Debug Info Model (`Debug/DebugInfo.h`, `Debug/TargetDebugInfo.h`)
- **Problem:** Frontend debug metadata (C types, functions, locals, source lines) must survive middle-end passes and feed both DWARF v5 (ELF) and CodeView CV8 (PE/COFF) without coupling the frontend to either binary format.
- **How it works:** Defines format-neutral descriptors (`DebugCompileUnit`, `DebugType`, `DebugFunction`, `DebugVariable`, `DebugLineEntry`, `DebugLocation`) plus `TargetDebugInfo` register-number mappings translating physical registers to DWARF/CodeView IDs. Propagates `EZPACKER_VERSION_STRING` as the producer string.

### 6. Concurrency Primitives (`Concurrency/ThreadPool.h`, `Concurrency/ParallelFor.h`)
- **Problem:** Compiling large translation units (like 250k+ LOC `sqlite3.c`) single-threaded leaves modern multi-core CPUs idle, while spawning raw `std::thread`s per function adds OS overhead.
- **How it works:** Fixed-size `ThreadPool` with mutex/condvar task queue and `parallelFor` chunking. Drives `EzCompiler`'s parallel per-function middle-end + backend worker execution (`-j N`) while preserving deterministic output ordering.

### 7. RTTI & CLI Utilities (`Rtti/RttiDescriptor.h`, `CliExitCode.h`, `StringUtils.h`)
- **Problem:** Consistent exit codes, lightweight RTTI metadata for exception handling, and zero-dependency string helpers shared across `ezc`, `ez-ld`, `ez-protect`, and `EzDslCli`.
- **How it works:** `RttiDescriptor` / `RttiTypeKind` represent exception type descriptors; `CliExitCode` standardizes process return codes across all CLI binaries.

## Layout
- `include/` — Public headers grouped by subsystem (`Concurrency/`, `Debug/`, `Diagnostics/`, `FlexNumber/`, `HelperClasses/`, `Rtti/`, `SourceManager/`).
- `src/` — Implementations.

## Tests (`EzCore` built-in test targets)
7 GoogleTest binaries registered directly by `EzCore/CMakeLists.txt`:
`T_DiagnosticLogger`, `T_IntrusiveLinkedList`, `T_DenseBitSet`, `T_SourceManager`, `T_FlexNumber`, `T_DebugInfo`, `T_Concurrency`.

```bash
ctest --test-dir build -R "^T_(DiagnosticLogger|IntrusiveLinkedList|DenseBitSet|SourceManager|FlexNumber|DebugInfo|Concurrency)$" --output-on-failure
```
