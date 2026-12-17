# EzCore

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzCore` (shared library)

`EzCore` is the bottom-most layer of EzPacker. Every single subproject links against it, and it depends on **nothing** else in the repo (no `EzMir`, no `EzTriple`, no targets).

---

## The Approach

Compilers do a ton of tiny allocations, bitset math, constant folding, and error reporting. If you just throw `std::list`, `std::unordered_map`, and host `double` at all of that, you end up spending half your compile time inside `malloc`/`free` and fighting host-CPU floating-point quirks.

So `EzCore` gives the whole toolchain a small set of fast, predictable building blocks:
- **Zero-churn IR storage:** Intrusive linked lists + PMR arenas so per-function worker threads allocate IR/RA scratch data linearly and drop the whole arena in one shot when the function finishes.
- **Exact host-independent math:** `FlexInt` (`libtommath`) and `FlexFloat` (`LibBf`) so folding `i128` or `f64` constants gives the exact same bits on Windows, Linux, x86, or ARM.
- **One diagnostic & debug model:** Frontends (EDG, `.mir`, `.tdf` DSL) all report spans through `SourceManager` + `DiagnosticCollector`, and emit format-neutral `DebugInfo` records that later turn into either DWARF v5 or CodeView CV8.

```mermaid
flowchart LR
    subgraph Frontends
        EDG["EDG C/C++"]
        MirP["MirParser"]
        DslP["EzDsl Lexer"]
    end
    subgraph EzCore
        SM["SourceManager + DiagnosticCollector"]
        FN["FlexInt / FlexFloat"]
        CONT["IntrusiveLinkedList + DenseBitSet + PMR"]
        DBG["DebugInfo + TargetTriple"]
        TP["ThreadPool + parallelFor"]
    end
    EDG --> SM
    MirP --> SM
    DslP --> SM
    SM --> Downstream["EzMir / EzTriple / EzCodeEmitter / Web Explorer"]
    FN --> Downstream
    CONT --> Downstream
    DBG --> Downstream
    TP --> Downstream
```

---

## Sub-Components & How They Work

### 1. Memory & Intrusive Containers (`HelperClasses/`, `EzCommonStd.h`)
- **Problem:** A single medium function can create thousands of `MirInstruction`s and liveness bitsets. `std::list` allocates a separate heap node for every instruction and trashes CPU caches.
- **Approach:**
  - `IntrusiveLinkedList<T>`: Puts `prev`/`next` pointers right inside the node (`MirInstruction`, `MirBlock`). Splice, insert, and erase are `O(1)` with zero extra allocations and iterators stay valid while passes rewrite blocks.
  - `DenseBitSet`: Packed array of `uint64_t` words with wordwise `OR`/`AND`/`ANDNOT` and `__builtin_ctzll` bit-scanning. Powers dominators, `LivenessAnalysisPass`, and Linear Scan register interference.
  - PMR helpers (`std::pmr::monotonic_buffer_resource`) & `NameRegistry`: Let each `-j N` worker thread own a 1 MB scratch arena with zero lock contention.

### 2. Arbitrary-Precision Compile-Time Math (`FlexNumber/`, `LibBFWrapper.h`)
- **Problem:** Host C++ `int64_t` can't represent `i128` or odd bitfield widths, signed overflow is UB in C++, and host FP rounding can vary across platforms.
- **Approach:**
  - `FlexInt`: Backed by `libtommath`, tracks explicit bit width and wrapping/extension rules (`sext`, `zext`, `trunc`). Used in constant folding and IVSR stride math (keeps 32-bit MSB wrap-around exact).
  - `FlexFloat`: Backed by `LibBf` (Bellard's `libbf` + `softfp`), guaranteeing exact IEEE-754 `f32`/`f64` folding everywhere.

### 3. Diagnostics & Source Spans (`Diagnostics/`, `SourceManager/`)
- **Problem:** Errors come from `.c`, `.mir`, and `.tdf` files, sometimes from multiple worker threads at once, and need to render cleanly in both the CLI and the `web/` Explorer.
- **Approach:** `SourceManager` interns source buffers once and maps byte offsets to `(file, line, col)` via `SourceReference`. Notice that if a file wasn't pre-loaded (e.g., an EDG `#include`), callers fall back to `SourceManager::loadFile()` so line offsets still resolve accurately. `DiagnosticCollector` + `DiagnosticBuilder` handle severity levels (`Trace` -> `Fatal`) and pluggable `DiagnosticListener`s.

### 4. Target Triple Parser (`TargetTriple.h`)
- **Problem:** Every stage needs to agree on arch, OS, ABI, and object format without string-matching random flags.
- **Approach:** Parses `<arch>-<vendor>-<os>-<abi>` (like `x86_64-pc-windows-msvc` or `riscv64-unknown-linux-gnu`) into typed enums (`Arch`, `OS`, `Abi`, `ObjectFormat`).

### 5. Format-Neutral Debug Info (`Debug/DebugInfo.h`, `Debug/TargetDebugInfo.h`)
- **Problem:** Frontends shouldn't know anything about DWARF ULEB128 or Microsoft CodeView CV8 records.
- **Approach:** Stores `DebugCompileUnit`, `DebugType`, `DebugFunction`, `DebugVariable`, and `DebugLineEntry` in plain C++ structs, plus `TargetDebugInfo` tables mapping physical registers to DWARF/CodeView register IDs. Automatically stamps `EZPACKER_VERSION_STRING` as the compiler producer string.

### 6. Concurrency (`Concurrency/ThreadPool.h`, `Concurrency/ParallelFor.h`)
- **Problem:** Spawning fresh `std::thread`s for every function in a 250k LOC file like `sqlite3.c` wastes OS time.
- **Approach:** Fixed-size `ThreadPool` + `parallelFor` chunking driving `EzCompiler`'s `-j N` LPT worker queue.

### 7. RTTI & CLI Helpers (`Rtti/RttiDescriptor.h`, `CliExitCode.h`, `StringUtils.h`)
- Shared `RttiDescriptor` metadata for `EzLinker`'s SjLj exception runtime and unified `CliExitCode` values across all CLI tools.

---

## Quick Example: Using `DenseBitSet` and `FlexInt`

```cpp
// Fast wordwise liveness merge (no heap allocations per iteration)
EzCore::DenseBitSet liveIn(numRegs), liveOut(numRegs), gen(numRegs), kill(numRegs);
liveIn = liveOut;
liveIn.differenceWith(kill);
liveIn.unionWith(gen);

// Exact 32-bit wrapping stride math without C++ signed-overflow UB
EzCore::FlexInt stride = EzCore::FlexInt::fromSigned(4, 32);
EzCore::FlexInt offset = EzCore::FlexInt::fromSigned(16, 32);
EzCore::FlexInt next   = stride.add(offset); // exact 32-bit wrap
```

---

## Layout & Tests
- `include/` — Public headers (`Concurrency/`, `Debug/`, `Diagnostics/`, `FlexNumber/`, `HelperClasses/`, `Rtti/`, `SourceManager/`).
- `src/` — Implementations.

7 built-in GoogleTest binaries (`T_DiagnosticLogger`, `T_IntrusiveLinkedList`, `T_DenseBitSet`, `T_SourceManager`, `T_FlexNumber`, `T_DebugInfo`, `T_Concurrency`):

```bash
ctest --test-dir build -R "^T_(DiagnosticLogger|IntrusiveLinkedList|DenseBitSet|SourceManager|FlexNumber|DebugInfo|Concurrency)$" --output-on-failure
```
