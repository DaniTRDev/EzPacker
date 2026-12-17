# EzCore

**Version:** `1.0.0` | **CMake Target:** `EzCore` (shared library) | **Dependencies:** `LibBF`, `libtommath`, `EzLogger` (`EzLib`)

`EzCore` is the compiler-agnostic foundation layer linked by every subproject in EzPacker. It contains **zero** IR, target, or ABI assumptions — providing PMR-friendly intrusive containers, arbitrary-width deterministic arithmetic, thread-safe source/diagnostic tracking, target-triple parsing, format-neutral debug metadata, RTTI descriptors, and the worker thread pool.

---

## Architectural Role

```mermaid
flowchart LR
    subgraph External["Low-Level Dependencies"]
        LTM["libtommath (mp_int)"]
        LBF["LibBF (IEEE-754 softfp)"]
        EZL["EzLib (EzLogger)"]
    end
    subgraph EzCore["EzCore Building Blocks"]
        CONT["IntrusiveLinkedList<T> · DenseBitSet · NameRegistry<T>"]
        NUM["FlexInt · FlexFloat"]
        DIAG["SourceManager · DiagnosticCollector (+ ThreadBufferGuard)"]
        META["EzCore::TargetTriple · EzCore::Debug::DebugCompileUnit · RttiTypeDescriptor"]
        PAR["EzCore::Concurrency::ThreadPool · parallelFor"]
    end
    LTM --> NUM
    LBF --> NUM
    EZL --> DIAG
    CONT --> Up["EzMir · EzDsl · EzTriple · EzTargets · EzCodeEmitter · EzCompiler · EzProtector · EzLinker"]
    NUM --> Up
    DIAG --> Up
    META --> Up
    PAR --> Up
```

---

## Sub-Components

### 1. PMR Memory & Cache-Dense Containers (`include/HelperClasses/`, `include/EzCoreCommon.h`)
- **Standard `<memory_resource>` integration:** EzCore avoids custom bespoke heap allocators and instead wires `std::pmr::memory_resource`, `std::pmr::polymorphic_allocator`, and `std::pmr::monotonic_buffer_resource` throughout all containers so per-function compiler workers can allocate linearly in isolated arenas with zero mutex contention.
- **`IntrusiveLinkedList<T>`:** Zero-allocation doubly-linked intrusive list backing `MirBuilderContext`'s function list, `MirFunction`'s `MirBlock` list, and `MirBlock`'s `MirInstruction` stream. Insertion, splicing, and erasure are $O(1)$ without invalidating neighboring iterators.
- **`DenseBitSet`:** PMR-backed contiguous `uint64_t` bitset for dataflow analyses (`LivenessAnalysisPass`, dominators, register interference). Provides fused single-pass liveness evaluation (`computeLiveIn(use, liveOut, def)` computing $\text{LiveIn} = \text{Use} \cup (\text{LiveOut} \setminus \text{Def})$ in-place) and hardware trailing-zero bit iteration (`forEachSetBit` via `std::countr_zero`).
- **`NameRegistry<T>`:** Case- and separator-normalized lookup table for identifiers, target extensions, and symbol registries.

### 2. Arbitrary-Width Host-Independent Numbers (`include/FlexNumber/`)
- **`FlexInt`:** Multi-precision integer wrapper over `libtommath` (`mp_int`) with explicit bitwidth clamping (`i1`..`i256`), signed/unsigned interpretation, modular two's-complement wrap (`OverflowPolicy::Wrap`) or trap (`OverflowPolicy::Trap`), endian-aware byte serialization, and high/low half splitting for scalar legalization.
- **`FlexFloat` (`LibBFWrapper.h`):** Arbitrary-precision IEEE-754 wrapper over `LibBF` (`bf_t`), guaranteeing bit-identical constant folding and float conversions across all host CPUs and OSes.

### 3. Source Buffers & Multi-Threaded Diagnostics (`include/SourceManager/`, `include/Diagnostics/`)
- **`GenericSourceManager` & PMR `SourceManager`:** Interns source files once, precomputes `SourceFileEntry::m_lines` at load time, maps byte offsets to 1-based `(file, line, column)` coordinates via `SourceReference`, and exposes $O(1)$ `findSourceId()` / `getLineByNumber()` lookups for frontend debug-line emission.
- **`DiagnosticCollector`, `DiagnosticBuilder`, `DiagnosticThreadBufferGuard`:** Thread-safe diagnostic hub with pluggable `DiagnosticListener` sinks (`DiagnosticLogger` for console output; `PipelineTelemetry` for JSON capture). During `-j N` parallel compilation, `DiagnosticThreadBufferGuard` diverts worker diagnostics into per-function PMR vectors that flush deterministically in `0 .. M-1` declaration order.

### 4. Target Triples, Debug Metadata & RTTI (`include/TargetTriple.h`, `include/Debug/`, `include/Rtti/`)
- **`EzCore::TargetTriple`:** Parses `<arch>-<vendor>-<os>-<abi>` strings (`x86_64-pc-windows-msvc`, `x86_64-unknown-linux-gnu`, `riscv64-unknown-linux-gnu`) into typed enums and default object/calling-convention traits.
- **`EzCore::Debug` (`DebugInfo.h`, `TargetDebugInfo.h`):** Format-neutral `DebugCompileUnit`, `DebugType`, `DebugFunction`, `DebugVariable`, and `DebugLineEntry` records plus target DWARF5/CodeView register-ID mappers, consumed downstream by `Dwarf5Emitter` and `CodeViewEmitter`.
- **`EzCore::RttiTypeDescriptor` & `RichExceptionPayload`:** Portable type hierarchy descriptors (`isA` matching) shared between compiler emission and `EzLinker`'s `EzExceptionRuntime`.

### 5. Concurrency & CLI Utilities (`include/Concurrency/`, `include/CliExitCode.h`, `include/StringUtils.h`)
- **`EzCore::Concurrency::ThreadPool` & `parallelFor`:** Fixed worker pool powering `EzCompiler`'s Longest-Processing-Time (`LPT`) per-function compilation queue and `EmissionEngine`'s parallel `CodeSection` encoding.
- **`EzCli` (`CliExitCode.h`):** Shared process exit codes (`kSuccess = 0`, `kError = 1`, `kFatalException = 2`) across `ezc`, `EzDslCli`, `ez-ld`, and `ez-protect`.

---

## Verified C++ API Example

```cpp
#include "HelperClasses/DenseBitSet.h"
#include "FlexNumber/FlexInt.h"

// 1. Single-pass wordwise liveness transfer: LiveIn = Use | (LiveOut & ~Def)
DenseBitSet use(128), def(128), liveOut(128), liveIn(128);
use.set(3);
liveOut.set(19);
const bool changed = liveIn.computeLiveIn(use, liveOut, def);
liveIn.forEachSetBit([](size_t vregId) { /* fast std::countr_zero scan */ });

// 2. Exact 32-bit two's-complement wrapping arithmetic (no host signed-overflow UB)
FlexInt offset(int32_t{ 16 }, 32);
FlexInt stride(int32_t{ 4 }, 32);
FlexInt nextOffset = offset + stride; // clamped to 32-bit modular arithmetic
```

---

## Unit Tests (`EzCore/tests/`)

7 GoogleTest targets registered directly by `EzCore/CMakeLists.txt`:
`T_DiagnosticLogger`, `T_IntrusiveLinkedList`, `T_DenseBitSet`, `T_SourceManager`, `T_FlexNumber`, `T_DebugInfo`, `T_Concurrency`.

```bash
ctest --test-dir build -R "^T_(DiagnosticLogger|IntrusiveLinkedList|DenseBitSet|SourceManager|FlexNumber|DebugInfo|Concurrency)$" --output-on-failure
```
