# EzTriple Next Phase: Target-Architecture Abstraction Audit & Proposal

**Scope:** `EzTriple` (target-independent machine lowering engine), with secondary notes on `EzTargets`, `EzMir`, and the target DSL files.
**Goal:** Eliminate hardcoded target/ABI/architecture logic from generic passes by replacing it with data-driven metadata, existing virtual hooks, or new well-scoped abstractions.

---

## What already works (the design intent, for reference)

The architecture clearly *intends* target neutrality via three mechanisms, all of which exist but are under-used:

- **`TargetDesc` virtual hooks + per-target subclasses** (`EzTargets/{X86_64,RiscV64}`): frame lowerer, register allocator, instruction selector, code emitter.
- **`CallingConvDesc`** (`EzMir/include/Function/CallingConvDesc.h`) — generated from `.ezcc` DSL files: `getStackAlignment()`, `getShadowSpaceSize()`, `getRedZoneSize()`, `getFramePointerReg()`, `getStackPointerReg()`, `getLinkRegister()`, callee/caller-saved queries. *Note: `getRedZoneSize()` is generated and tested but consumed by zero production code — proof this "hook exists, nobody uses it" pattern recurs.*
- **`MirTargetInstructionDesc`** (`EzMir/include/Instruction/MirTargetInstructionDesc.h`) exposes `getImplicitDefs()/getImplicitUses()/getTargetFlags()`, the `.idf` DSL supports `FLAGS(...)`, `IMPLICIT_DEFS(...)`, `IMPLICIT_USES(...)` — yet **neither** `x86_64_instructions.idf` nor `riscv64_instructions.idf` declares a single implicit effect. Generic passes are forced to re-encode this knowledge in C++ string tables.

Two structural gaps force the smells below: **(1)** `MirRegisterBank`/`MirRegisterClass` have no typed kind or width (`registerClassWidthBits()` even parses class-name suffixes like `"GPR64"`), and **(2)** instruction metadata is incomplete for RISC-V (no CPU-flag data at all) while x86 has flags but no implicit effects.

---

## Findings — hardcoded target logic that should be abstracted

### Tier A: generic layers doing name-based target/ABI dispatch (the real violations)

| # | Location | Smell |
|---|----------|-------|
| A1 | `EzTriple/src/RegisterAllocator/MirRegisterAllocator.cpp:253-286, 361-390` | `ccName == "SysV_AMD64" \|\| "Win64"` string gates **plus** hardcoded argument-register hardware IDs per ABI (`hwId != 0 && hwId != 1 ...` rax/rcx/rdx/rsi/rdi/r8/r9; Win64 variant). This is x86-64 physical encoding baked into the allocator. |
| A2 | `EzTriple/src/AbiLowerer/MirAbiLowerer.cpp:619-631` | `cc->getName() == "Win64"` for variadic fixed-GP counting; lines 526/630 hardcode `16 + cc->getShadowSpaceSize()` — an x86-64 frame-layout assumption in generic code (the same `{16}` default lives in `EzMir/include/Function/MirFunction.h:32`). |
| A3 | `EzTriple/src/Passes/MirTargetPeepholePass.cpp:999-1022` | `m_targetDesc->getName().find("riscv") != npos` gate deciding whether RISC-V ALU ops are "pure". Root cause: `riscv64_instructions.idf` declares **no** CPU-flag data, so the pass can't distinguish x86's flag-writing ADD from RISC-V's via the existing `WritesCPUFlags` check it performs 10 lines earlier. |
| A4 | `MirTargetPeepholePass.cpp:597-607, 459, 1052-1053` | Hardwired-zero detection via `getRegId() == 0 && getName() == "zero"` (RISC-V x0) and reserved-register name list `"rsp","rbp","sp","s0","fp","zero"` — both targets' register names enumerated in generic code. Meanwhile the concept exists properly: virtual `MirRegisterAllocator::collectTargetReservedRegs()` (`EzTargets/RiscV64/.../RiscV64RegisterAllocator.cpp:16`) already reserves x0/gp/tp for RA only. |
| A5 | `MirTargetPeepholePass.cpp:649-664` | Hardcoded branch-inversion table (`BEQ↔BNE`, `JE↔JNE`, …) with inline `isRiscvBcc`/`isX86Jcc` flags — per-target ISA knowledge in a generic pass. |

### Tier B: instruction-name string matching where descriptor/flags data exists or belongs

| # | Location | Smell |
|---|----------|-------|
| B1 | `MirTargetPeepholePass.cpp:534-548` and ~`1073-1090` | Hardcoded implicit-clobber lists (`IDIV*`, `CDQ/CQO`, `CPUID`, `RDTSC`, variable shifts…) despite `getImplicitUses()` existing and the DSL supporting `IMPLICIT_USES`. x86 `.idf` declares none. |
| B2 | `MirTargetPeepholePass.cpp:717-785` (`tryEliminateZeroIdentity`) | Lowercased substring matching (`name.find("add")…`) for op classification — while a typed `MirInstructionCategory` enum already exists (`MirInstructionMetadata.h:178`, `MirCat_Arithmetic`/`MirCat_Bitwise`) and is never consulted. Also excludes `"addi32ri"` (sext.w) by name. |
| B3 | `MirTargetPeepholePass.cpp:43-56, 103-123, 1148`; `MirAbiLowerer.cpp:539-541`; `MirRegisterAllocator.cpp:368-369, 1184-1185`; `RegisterAllocationStrategy.cpp:829-830` | Systemic string classification of register banks/classes: `== "FPR"`, `find("FPR")`, `starts_with("GPR")`, width-by-name-suffix. No typed alternative exists anywhere in EzMir. |
| B4 | `MirTargetPeepholePass.cpp:125-135, 475-481, 508-512` | `"MV"` fallback move detection; x86-specific `MOV32rr` exclusions (zero-extension semantics) — semantic properties that belong as instruction-descriptor annotations/flags. |
| B5 | `MirTargetPeepholePass.cpp:801-817` | `memWidthBytes()` parses `"STORE8"/"LOAD16"` strings instead of using the operand type width already present in the `MirMemory` operand. |

### Tier C: lower priority (inside target code, but same anti-pattern; fixes cheap once Phase 3 lands)

- `EzTargets/X86_64/src/FrameLowerer/X86_64FrameLowerer.cpp:193-197` — `== "Win64"` then `max(raw, 32)` instead of `cc->getShadowSpaceSize()`; lines 177-189 hardcode 16-byte alignment math instead of `cc->getStackAlignment()`.
- `X86_64FrameLowerer.cpp:243-308` — entire variadic-arg prologue emission branched on CC-name strings with hardcoded per-ABI register tables (`kSysVGpArgs`, `kWin64GpArgs`). Correct *place* for target code, wrong *kind* of input.
- `EzTriple/src/Libcall/TargetLibcallRegistry.cpp:13-40` — magic-string OS/arch mapping (`"windows"/"win32"/"msvc"`, `"i386"/"i686"/"x86"`). Data-driven init API, but should be enums.

---

## Proposed solution: "Phase N — Make the generic layer target-neutral"

Five sequential phases; each is independently shippable and testable. The order front-loads the cheap data fixes that unblock everything else.

### Phase 1 — Complete instruction metadata in the DSL (data-only, zero runtime risk)

**1a.** Add flag + implicit-effect declarations to both `.idf` files:
- `riscv64_instructions.idf`: integer ALU/shifts → no flags (correct by absence), branches are already `FLAGS(IsBranch)`; add `IMPLICIT_DEFS(...)` where the encoder needs link-register awareness.
- `x86_64_instructions.idf`: `IMPLICIT_DEFS(EFLAGS);` on all flag-writing ALU ops; `IMPLICIT_USES(EAX, EDX);` on DIV/IDIV; implicit CL reads for variable shifts; defs on MUL/IMUL, CDQ/CQO family.

**1b.** In `MirTargetPeepholePass`, replace name tables with descriptor queries:
- Implicit-clobber barriers (`B1`) → `!inst->getTargetDesc()->getImplicitUses().empty()` (plus existing `IsCall/IsTerminator` flag checks).
- Zero-identity classification (`B2`) → `MirInstructionCategory` from the opcode metadata table (extend `.idf`/generated metadata so target instructions carry a category; the enum already exists in EzMir).
- Delete the entire `isRiscV64` name gate (`A3`): with x86 ADD flagged `WritesCPUFlags`, the existing `forbiddenFlags` check handles both targets uniformly. Keep `addi32ri` handling by annotating it in `.idf` (e.g. a `Semantics(SignExtending)` annotation or simply no elimination when the destination width ≠ source width semantics — better: only eliminate when the result is *value-preserving*, derivable from flags like a new `PreservesSignExtension` bit, or keep an explicit exclusion list **on the descriptor**).

**Execution notes — deviations discovered while implementing Phase 1a:**

- **Not data-only**: `CppTargetInstructionGenerator` emitted empty `{}` implicit lists and Sema already retained the parsed names as string_views ("retained; not yet emitted"). Phase 1a therefore also wires the toolchain: generator emits a `findReg` resolution lambda in `initializeTargetInstructionTable`, and `MirTargetInstructionDesc` gains `addImplicitDef/addImplicitUse` (ignoring non-physical refs so unresolvable names degrade to a no-op).
- **No EFLAGS/CSR register exists** in either target's register model (`x86_64.tdesc`/`riscv64.tdesc` declare no flags bank), and physical `MirRegisterRef` equality compares the class pointer — a flag-register ref would require fabricating a bank. Flag semantics instead live at instruction level via `MirInstructionFlags`; x86 ALU ops gain `WritesCPUFlags` in Phase 1b together with the peephole consumer rewrite that needs it.
- **CDQ/CQO/CWD/CBW/CWDE/CDQE do not exist** in `x86_64_instructions.idf` — those names in the peephole clobber list are dead for this instruction set and get dropped in Phase 1b. There is also no one-operand MUL/IMUL form (only two-operand `IMUL*rr/ri`, whose sole register effect is dst), so "defs on MUL/IMUL" has nothing to attach to.
- **Variable-shift CL reads deferred**: the count register is not modeled as an operand anywhere, so no dependency chain can be traced from it today, and sub-register views (`CL` vs `RCX`) are distinct refs under pointer equality — a hazard for future liveness consumers. Revisit when/if shift-count operands land in the instruction model.
- **RISC-V verified: zero annotations needed.** DIV/REM take an explicit dst operand (unlike x86's implicit EAX:EDX pair) and JAL/JALR already carry rd explicitly, so "link-register awareness" is already data-driven; fabricating entries would violate the no-invention rule.
- **Implicit refs are not inert**: `MirRegisterAllocatorPass` runs *after* `MirInstructionSelectorPass`, and `RegisterAllocationStrategy`/liveness recomputation read `getUsedRegisters()/getDefinedRegisters()`. Width-matched names (EDX for 32-bit div, RDX for 64-bit) are therefore mandatory — mixing class views would fracture interference. The added annotations (`IMPLICIT_DEFS/USES(EDX|RDX)` on DIV/IDIV×4) encode a genuinely missing hardware dependency: the upper half of the implicit dividend/remainder pair is not covered by the single-`src` operand model.
- **Register names are case-exact at runtime**: `MirRegisterClass::getReg` is a plain map lookup on keys that preserve source case, and `.tdesc` register names (mirrored into generated `*RegisterInfo.h`) are lowercase (`edx`, `rdx`). Annotations therefore use lowercase register names (`IMPLICIT_DEFS(edx)`) while class names stay uppercase (`GPR32`) exactly as they appear in the target description.
- **Static descriptor table must be reset on re-initialization**: `initializeTargetInstructionTable` runs once per TargetDesc construction (i.e. every compileAsm), but the resolved register-class pointers belong to *that* compilation's session arena (`DriverContext::m_sessionArena`), which is destroyed with the context. The append-only `addImplicitDef/addImplicitUse` API initially accumulated references into dead compilations inside the process-static descriptor table, producing access violations at heap-reuse-dependent locations in RA graph construction (register-ref hashing via `getClass()->getName()` and class/bank traversal). This surfaced during Phase 1a verification as an AV in `TestMiddleEndOptLevelsDeterminism` — which performs j1→j2 compileAsm pairs per triple inside one process, so the first call saw a clean table while later calls read stale pointers. Fixed by emitting `clearImplicitDefs()/clearImplicitUses()` before each descriptor re-adds its refs, mirroring the self-healing assignment semantics `setOperandClass` already had (the baseline survived only because operand classes are overwritten rather than appended to).

**Execution notes — deviations discovered while implementing Phase 1b:**

- **B2 shipped flag-based instead of category-based**: the spec proposed deriving zero-identity classification from `MirInstructionCategory` in the opcode metadata table. Instead, a new instruction-level flag `MirInstructionFlags::IsSignExtending` (bit 16) was added and declared on RISC-V `ADDI32ri`; the peephole checks the descriptor's flags before any classification. The category plumbing from `.idf` into generated metadata remains a design gap deferred to a later phase, and the existing substring op-name classification (`add/sub/or/xor/shl/shr`) stays intact — full removal of the name tables belongs to Phase 2 scope.
- **B1 barrier is descriptor data plus existing flags**: implemented exactly as specced (`getTargetDesc() && !getImplicitUses().empty()` OR opcode/flag barriers). Coverage map: CL-form shifts stop the walk via their newly declared `IMPLICIT_USES(cl)`; DIV/IDIV via Phase 1a's EDX/RDX annotations; SYSCALL/CPUID/RDTSC via existing `HasSideEffect`. Dead names from the old list (`CDQ/CQO/CWD/CBW/CWDE/CDQE`, one-operand MUL) were dropped — none exist in `x86_64_instructions.idf`.
- **CL declaration suffices for the cutoff**: Phase 1a deferred "variable-shift CL reads" because `%cl` is not modeled as an operand and CL-vs-RCX sub-register views are distinct refs under pointer equality. The barrier only requires *non-empty* implicit uses to stop the liveness walk, so declaring `IMPLICIT_USES(cl)` on the six CL-form shifts is safe today; the identity-tracing hazard for future liveness consumers remains open as noted in Phase 1a.
- **DIV/IDIV intentionally left without WritesCPUFlags**: harmless today because neither name is eligible for dead-write elimination under any target gate (not in group 1 or group 2 lists); recording it as a residual gap should the names become eligible later.
- **A3 removed only the group 2 gate**: the `isRiscV64 &&` condition on shared ALU rr names was deleted so `forbiddenFlags` + newly annotated x86 `WritesCPUFlags` block uniformly; the group 1 name list is kept intact until Phase 2's flag-driven rewrite.
- **Unit tests had to migrate with the knowledge**: `T_MirTargetPeepholePass` builds synthetic descriptors, so deleting name-based behavior broke two assertions that relied on names carrying semantics implicitly. Fixed by making the test data reflect what real targets now declare: `SHL32rCL` gets an implicit-use ref (via `%rcx`, standing in for `%cl` since the mock has no sub-register modeling) and `SUB32rr` gains `WritesCPUFlags`. General lesson for this refactor: every synthetic/target fixture that previously leaned on a name is now obligated to carry the corresponding descriptor metadata.
- **Verification**: full build clean; generated target tables confirmed to carry the new annotations (`IsSignExtending` in RISC-V table, `addImplicitUse(findReg("cl"))` ×6 plus flag updates in x86 table); full suite failure set identical to baseline (23/24/61/68 deterministic + 77/86 environmental DebugInfo) with all 47 E2E compiler tests passing — confirming the newly blocked x86 zero-identity/dead-write paths caused no behavioral regressions end-to-end.

### Phase 2 — Typed register classification (removes B3/B4-class smells)

- Add to EzMir:
  ```cpp
  enum class MirRegisterBankKind : uint8_t { Unknown, GPR, FPR, VR, CCR };
  MirRegisterBank(const char *name, MirRegisterBankKind kind, ...);
  MirRegisterClass(...); // + m_bitWidth set at construction from the .tdesc declaration
  size_t getWidthBits() const;   // replaces registerClassWidthBits() suffix parsing
  ```
- `.tdesc` files already name banks/classes (`GPR`, `FPR64`, …); the generator passes the kind/width through. Keep names for diagnostics only.
- Rewrite: peephole `classifyRegBank`/`registerClassWidthBits`/`"MV"` move fallback → `IsMove` flag (declare it in RISC-V's `MV` def — the DSL supports it); AbiLowerer `isFpClass` → `bank->getKind() == MirRegisterBankKind::FPR`; allocator/strategy FPR checks likewise.
- Give `MOV32rr` an explicit descriptor property (e.g. reuse flag data: a new `ZeroesUpperBits` or, more simply, mark it non-`IsMove` in x86's `.idf` since it's semantically an extend-move) so the generic self-move/reciprocal-move elimination stops special-casing names (`B4`).

### Phase 3 — Extend `CallingConvDesc` (removes A1/A2; fixes X86_64FrameLowerer smells)

New virtuals with backward-compatible defaults, plus `.ezcc` DSL properties that `CppCallingConvGenerator.cpp` emits (mirror how `getRedZoneSize()` is already generated):

```cpp
// All GPR registers usable as argument/return slots for this ABI.
virtual const std::pmr::vector<MirRegisterRef> &getArgumentRegisters() const;  // default: empty

// Compute variadic bookkeeping (fixed GP count + overflow offset from FP).
virtual void computeVariadicMetadata(MirFunctionAnalysisData *ad,
                                     CallLoweringState &callState,
                                     uint32_t vaFpCount, size_t vaStackArgBytes) const; // default: current SysV logic
```

- `.ezcc` gains e.g. `argument_registers: [rdi, rsi, rdx, rcx, r8, r9];` and a Win64 override for the fixed-count semantics — data that already exists implicitly in each CC's arg-placement rules.
- **Call-site rewrites:**
  - `MirRegisterAllocator.cpp:253-286/361-390` → iterate `cc->getArgumentRegisters()` instead of name checks + hwId sets. *The current code exists to stop indirect calls from grabbing arg registers; that intent survives unchanged via the descriptor query.*
  - `MirAbiLowerer.cpp:520-530/619-631` → delegate to `computeVariadicMetadata`; delete `"Win64"` string test and both magic `16`s (default `MirFunction.h:32` becomes `{}` or CC-computed).
  - `X86_64FrameLowerer.cpp:193-197` → `std::max(rawOutgoingBytes, setup.m_cc->getShadowSpaceSize())`; alignment math from `cc->getStackAlignment()`; vaarg emission keeps its target-code status but branches on CC properties rather than names.
  - Wire the dormant `getRedZoneSize()` into frame lowerer/alloca decisions while here (it's fully generated and tested today — pure dead-hook cleanup).

### Phase 4 — Architectural concept hooks on `TargetDesc` (removes A4/A5)

```cpp
virtual std::optional<MirRegisterRef> getHardwiredZeroRegister() const { return std::nullopt; } // RISC-V: x0
virtual const std::pmr::vector<MirRegisterRef> &getArchitecturallyProtectedRegs() const;        // sp, fp, zero, reserved
```

- Promote/reuse `collectTargetReservedRegs` logic from `RiscV64RegisterAllocator` into the TargetDesc so peephole and RA share one source of truth.
- `MirTargetPeepholePass.cpp:1052-1053` name list → protected-reg query; line 603 JAL-zero and line 459 zero-write checks → `getHardwiredZeroRegister()`.
- Branch inversion (`A5`): add an `.idf` annotation `INVERTIBLE_WITH(BNE);` parsed into a new accessor on `MirTargetInstructionDesc` (constructor already takes several initializer lists — one more is consistent). Peephole replaces the 16-entry table + `isRiscvBcc/isX86Jcc` with `prevDesc->getInvertibleWith()`, keeping the existing float-comparison guard.

### Phase 5 — Regression guard + cleanup

- Extend `tests/EzTripleTestSuite/include/EzTripleTestSuite.h` mocks: add a second mock CC/target whose *names differ but behavior matches* (e.g. `"MyWin64Clone"`), then run AbiLowerer/RA/peephole tests against it — any reintroduced name dispatch fails immediately. This directly guards the exact bugs found above.
- Add a small CTest lint step grepping `EzTriple/src` for comparisons of `getName()` results against target/ABI/instruction literals (allowlist: pass names like `"AbiLowerer"`). Cheap, catches regressions without brittle parsing.
- Final sweep deletes any remaining Tier-B/C code paths now unreachable; update `docs/projects/EzTriple.md` §2 with the new descriptor/CC properties.

---

## Notes on risk and effort

- **Phases 1–2 are behavior-preserving data changes** — the biggest win is that RISC-V/x86 semantics become correct-by-construction rather than heuristic.
- **Phase 3 changes variadic overflow computation for Win64/SysV**; cover with the existing `T_MirAbiLowerer.cpp` + add a differential test compiling a variadic printf-style function through both CCs (the YARPGen corpus infrastructure noted in `docs/` can host it).
- **Phase 4's inversion-table move needs care**: RISC-V currently only inverts when operand count is exactly 3 and the target block falls through — preserve those structural guards, only swap the name lookup for the descriptor query.