# EzPacker: Technical TODOs, Unimplemented Features & Optimization Roadmap

[EzPacker Documentation Index](index.md) > **TODOs & Optimization Roadmap**

---

## 1. Overview

This document catalogs identified technical debt, incomplete or stubbed implementations, language and runtime limitations, and concrete performance optimization opportunities across all EzPacker subprojects.

Items are organized by architectural subsystem and categorized by priority:
- **P1 (High)**: Core functionality required for complete language / runtime compliance or correctness.
- **P2 (Medium)**: Architectural enhancements, performance optimizations, and feature expansions.
- **P3 (Low / Future)**: Long-term architectural explorations, new hardware targets, and developer tooling.

---

## 2. Standard Runtime & CRT (`EzMusl`)

> **Migration Note**: Legacy `EzLibStdC` (`STD-01`..`STD-03`: OS file descriptors, `mallocng` heap allocator, and floating-point `vsnprintf` formatting) has been replaced by vendored **musl 1.2.5** (`EzMusl`). Remaining items below track Windows Win32 platform parity extensions for `EzMusl`.

### 2.1 Windows Win32 Platform Parity Extensions (`EzMusl/win32/`) ✅ Implemented (Milestone 4)
- **[Implemented] Win64 `setjmp`/`longjmp`/`sigsetjmp` Register Context (`win32_setjmp.c`, `STD-01`)**:
  - Replaced the stub `__sigsetjmp` / C-fallback `setjmp` with Win64 callee-saved register preservation (`rbx`, `rbp`, `rdi`, `rsi`, `r12`–`r15`, `rsp`, `rip`, `xmm6`–`xmm15`) in a 256-byte `__jmp_buf` (`win32/include/bits/setjmp.h`), plus `SYS_rt_sigprocmask` signal-mask save/restore for `sigsetjmp`/`siglongjmp`.
- **[Implemented] Windows Multithreading Runtime (`<threads.h>` / `<pthread.h>`, `win32_thread.c`, `STD-02`)**:
  - Backed `pthread_create`, `pthread_join`, `thrd_create`, `mtx_*`, `cnd_*`, and `__clone` / `__unmapself` on Windows with Win32 `CreateThread` (`CREATE_SUSPENDED` + TLS setup), `WaitOnAddress` / `WakeByAddressSingle` / `WakeByAddressAll` (with `SRWLOCK` / `CONDITION_VARIABLE` fallback), and per-thread Win32 `TlsAlloc`/`TlsGetValue`/`TlsSetValue` slots for `__ez_win32_get_tp()` / `__set_thread_area()` (`win32_crt.c`).
- **[Implemented] Windows Directory & Signal Support (`win32_syscall.c`, `STD-03`)**:
  - Implemented `SYS_getdents64` over `FindFirstFileA` / `FindNextFileA` (`<dirent.h>`), `SYS_rt_sigaction` / `SYS_rt_sigprocmask`, and Win32 console signal handling via `SetConsoleCtrlHandler`.

---

## 3. C Frontend & Semantic Lowering (`EzCompiler/CFrontend`)

### 3.1 Type System & Aggregate Layout
- **[Implemented] Native Aggregate Representation in MIR (`FE-01`, Milestone 4)**:
  - `MirTypeKind::Struct` and `MirTypeTable::getStruct()` structurally intern heterogeneous struct and union aggregate types by size, alignment, member types, and member byte offsets (`MirType::getMemberCount()`, `getMemberType()`, `getMemberOffset()`, `getMemberOffsetsInBytes()`).
  - `CFrontendTypeMapper.cpp` maps `TY_STRUCT` and `TY_UNION` directly to `MirTypeKind::Struct` with cycle breaking for self-referential pointers, and `CFrontendFunctionLowerer.cpp` lowers aggregate `ND_ASSIGN` using chunked `LOAD`/`STORE` (<= 64 bytes) or `memcpy` (> 64 bytes).
- **[P2] IEEE 80-Bit Extended / 128-Bit Quad Precision `long double`**:
  - `TY_LDOUBLE` currently aliases directly to 64-bit `f64`.
  - On x86-64, implement true 80-bit x87 extended precision or 128-bit IEEE quad-precision float support in `FlexFloat`, type mapper, and register lowerer.
- **[Implemented] Full Designated Initializers in Nested Aggregates (Milestone 4)**:
  - Nested struct and array constant emission in `ND_INIT_LIST` supports member path overwrites and sparse array index designated initializers.

### 3.2 Advanced C11 Language Features
- **[Implemented] Dynamic Stack Frame Cleanup for VLAs and `alloca` (Milestone 4)**:
  - `ND_VLA_PTR` and `__builtin_alloca()` lower to `MirInstructionOpCode::DALLOC` and mark `m_hasDynamicAllocs = true`.
  - `MirRegisterAllocator` / `LinearScanStrategy` enforce `getDAllocScratchRegId()` interference (`r11` on x86-64, `t0`/`x5` on RISC-V 64), and `X86_64FrameLowerer` / `RiscV64FrameLowerer` emit 16-byte aligned `lowerDAlloc` sequences and `rbp`/`s0`-based epilogue `rsp`/`sp` restoration.
- **[P3] ISO C11 `_Atomic` Type Qualifiers & Operations**:
  - Provide complete frontend mapping for `_Atomic` type qualifiers, lowering atomic loads and stores to acquire/release memory barriers or target-specific atomic instructions (`LOCK` prefix on x86, `.aq` / `.rl` bits on RISC-V).

---

## 4. Intermediate Representation & Middle-End Optimizations (`EzMir`)

### 4.1 Optimization Passes ✅ Implemented (Milestone 2)
- **[Implemented] Global Value Numbering (GVN) & Common Subexpression Elimination (CSE) (`OPT-01`)**:
  - `MirGvnPass` performs dominator-tree scoped GVN/CSE, constant folding, algebraic simplification, local load/store-to-load forwarding (via `MirAliasAnalysisPass`), and worklist SSA dead-code elimination across basic blocks.
- **[Implemented] Loop-Invariant Code Motion (LICM) (`OPT-02`)**:
  - `CodeFlowAnalysisPass` constructs the dominator tree (Lengauer-Tarjan), reverse post-order (RPO), and natural loop hierarchy (`NaturalLoop` with latches, bodies, exits, nesting depth, and parent links).
  - `MirLicmPass` iterates natural loops innermost-first, lazily reuses or synthesizes loop preheaders, and hoists loop-invariant pure/non-trapping instructions and alias-safe header loads in topological order.
- **[Implemented] Dead Block Elimination & CFG Simplification**:
  - `MirCfgSimplifyPass` iterates to a fixed point (up to 16 rounds) to fold constant/identical-target `BR_COND` instructions, fold trivial `PHI` nodes, erase unreachable blocks, thread empty trampoline jumps, and merge linear `A -> B` block chains while preserving PHI predecessor ordering.
- **[Implemented] Memory Disambiguation & Alias Analysis**:
  - `MirAliasAnalysisPass` performs per-function SSA address tracing (`StackObject`, `GlobalVar`, `AllocaReg`, `Unknown`) and escape analysis across calls/stores/returns, exposing `getLocation()`, `alias()`, `getModRefInfo()`, and `isEscaped()` to `MirGvnPass` and `MirLicmPass`.

---

## 5. Target Lowering & Backend Optimization (`EzTriple` & `EzTargets`)

### 5.1 Register Allocator (`MirRegisterAllocatorPass`)
- **[Implemented] Loop-Depth Weighted Spill Costs, Loop-Priority Coalescing & Caller-Saved Coloring (`OPT-03`, Milestone 3)**:
  - `MirRegisterAllocator` and `LinearScanStrategy` consume `CodeFlowResult` (`RegisterAllocatorCtx::m_cfg`) and weight per-instruction defs/uses by `10^min(depth, 4)` so values in inner loops are prioritized for physical registers.
  - `MirRegisterAllocator::coalesce()` sorts move/two-address candidates by descending `loopDepth`, and `selectColors()` deterministically iterates sorted register IDs while preferring caller-saved registers before callee-saved ones.
- **[P2] Live Range Splitting**:
  - When a virtual register interferes with all available physical registers across a large function, split the live range across control-flow edges instead of spilling the variable throughout the entire function.
- **[Implemented] Cross-Block Rematerialization (Milestone 3)**:
  - `MirRegisterAllocator` and `LinearScanStrategy` detect single-def (`defCount == 1`) rematerializable virtual registers whose defining instruction reads zero virtual registers (`isRematerializable()` + `X86_64RegisterAllocator` / `RiscV64RegisterAllocator` target-selected constant/address hooks), discounting their spill cost (`* 0.5`) and re-emitting them directly before each use instead of spilling to stack slots.

### 5.2 Instruction Selection & Target Emitter
- **[Implemented] x86-64 Complex Memory Addressing Synthesis (Milestone 3)**:
  - `MirInstructionSelector::selectBlock()` resolves the active matcher via `resolveAddressingModeMatcher()` / `setOwnedAddressingModeMatcher()`, and `X86AddressingModeMatcher` synthesizes `[base + index*scale + disp32]` (`scale` in `{1, 2, 4, 8}`, excluding `RSP` as index, signed 32-bit displacement) across `ADD`/`SUB`/`SHL`/`MUL`/`IMUL` trees and erases dead intermediate arithmetic instructions.
- **[Implemented] RISC-V Bitmanip & Vector Extensions (Milestone 5)**:
  - Added declarative IDF/encoding definitions for RISC-V Bitmanip (`Zba`, `Zbb`, `Zbc`, `Zbs`) extensions (`sh1add`/`sh2add`/`sh3add`, `*.uw`, `andn`, `orn`, `xnor`, `clz`/`ctz`/`cpop`, `min`/`max`, `sext.b`/`sext.h`/`zext.h`, `rol`/`ror`, `orc.b`, `rev8`, `clmul*`, `bclr`/`bext`/`binv`/`bset`) gated by `-mattr=+zba,+zbb,+zbc,+zbs` / `-mzba` etc., with pattern selection in `RiscV64TargetInstructionSelector::trySelectBitmanip()`.
  - Expanded RVV 1.0 lowering for 128-bit (`VR128`) and 256-bit (`VR256` `LMUL=m2` even register pairs) SIMD operations (`VNEG`, `VNOT`, `VANDN`, `VBROADCAST`, `VEXTRACT`, `VINSERT`, `VSHUFFLE`, unsigned/float min/max/div) with automatic block-cached `vsetvli`/`vsetivli` emission.
- **[P3] New Target Architectures**:
  - **AArch64 (ARM64)**: Implement 64-bit ARM target descriptors, calling conventions (AAPCS64), instruction encodings, and Mach-O/ELF64 object writers.
  - **AVX-512**: Support 512-bit `ZMM` registers and EVEX prefix encoding on x86-64.

---

## 6. Linking, Debug Information & Object Emitter (`EzLinker` & `EzCodeEmitter`)

### 6.1 Debug Information Generation ✅ Implemented
- **[Implemented] DWARF v5 Emission (Linux ELF64)**:
  - `Dwarf5Emitter` generates `.debug_info`, `.debug_abbrev`, `.debug_line`, `.debug_str`, `.debug_line_str`, and `.debug_frame` sections for x86-64 and RISC-V 64 (`-g` / `-g1` / `-g2`, `--debug-format=dwarf`).
- **[Implemented] CodeView / PDB Information Emission (Windows PE/COFF)**:
  - `CodeViewEmitter` generates `.debug$T` and `.debug$S` (CV8 C13) sections with `SECREL`/`SECTION` relocations, and `ez-ld -g` passes `/DEBUG` for PDB generation.
  - See the **[Debugging Information Guide](debug_information.md)** for architecture, CLI flags, and workflows.

### 6.2 Native Linker Engine
- **[P2] Direct Internal Object Linking**:
  - `EzLinkerDriver` currently invokes external system linkers (`lld-link`, `link.exe`, `ld.lld`, `ld`).
  - Implement a direct, built-in binary linker in `EzLinker` capable of resolving relocations, laying out sections, and emitting standalone ELF64 executables and PE/COFF `.exe` files directly without relying on external toolchain installations.
- **[P3] Link-Time Optimization (LTO)**:
  - Allow emitting serialized MIR bytecode into dedicated object sections (`.ez_mir`), enabling cross-module inlining and dead code elimination at link time.

---

## 7. Web Explorer & Developer Workbench (`web/`)

### 7.1 Features & Interactivity
- **[P2] WebAssembly Compilation of `ezc`**:
  - Compile the `ezc` core and target backends to WebAssembly (Wasm) via Emscripten.
  - Enable running the complete compilation pipeline client-side in the browser without requiring a running Node.js backend.
- **[P2] Interactive CFG Editing & Block Highlighting**:
  - Enable bidirectional selection: clicking an instruction in Monaco highlights its corresponding basic block in `CfgViewer` and its register lifetime in `LivenessViewer`.
- **[P3] Pass Performance Flame Graph**:
  - Render an interactive flame graph of pass durations, highlighting which passes consume the largest fraction of total compilation time across large test cases.
- **[P3] Multi-File Project Workspace**:
  - Support multi-file C/MIR projects with `#include` and cross-module symbol resolution in the browser workbench.

---

## 8. Summary Table of Action Items

| ID | Subsystem | Action Item | Priority | Target Milestone |
| :--- | :--- | :--- | :--- | :--- |
| `STD-01` | `EzMusl` | Win64 callee-saved `setjmp`/`longjmp`/`sigsetjmp` register save/restore on Windows | ✅ Done | v1.1 |
| `STD-02` | `EzMusl` | Win32 `<threads.h>` / `<pthread.h>` runtime (`CreateThread` + `WaitOnAddress` + TLS) | ✅ Done | v1.2 |
| `STD-03` | `EzMusl` | Win32 `<dirent.h>` (`SYS_getdents64` via `FindFirstFileA`) & `SetConsoleCtrlHandler` | ✅ Done | v1.2 |
| `FE-01` | `EzCompiler` | Model native aggregate struct/union types in MIR (`MirTypeKind::Struct`) | ✅ Done | v1.1 |
| `FE-02` | `EzCompiler` | True 80-bit/128-bit `long double` support | P2 | v1.2 |
| `OPT-01` | `EzMir` | Implement Global Value Numbering (GVN) pass | ✅ Done | v1.1 |
| `OPT-02` | `EzMir` | Implement Loop-Invariant Code Motion (LICM) | ✅ Done | v1.2 |
| `OPT-03` | `EzTriple` | Loop-depth weighted spill costs, cross-block rematerialization, coalescing & x86-64 SIB addressing | ✅ Done | v1.1 |
| `DBG-01` | `EzCodeEmitter` | Emit DWARF v5 line and symbol tables for Linux ELF64 | ✅ Done | v1.1 |
| `DBG-02` | `EzCodeEmitter` | Emit CodeView / PDB debug sections for Windows | ✅ Done | v1.2 |
| `TGT-01` | `EzTargets` | Declarative RISC-V Bitmanip (Zba/Zbb/Zbc/Zbs) extension support | ✅ Done | v1.2 |
| `TGT-02` | `EzTargets` | AArch64 (ARM64) Target Architecture Backend | P3 | v2.0 |
| `WEB-01` | `web` | Compile `ezc` to WebAssembly for offline in-browser execution | P2 | v1.2 |
