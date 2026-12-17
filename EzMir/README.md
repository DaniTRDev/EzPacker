# EzMir

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzMir` (shared library) | **Dependencies:** `EzCore`, `foonathan::lexy`

`EzMir` is EzPacker's unified Machine Intermediate Representation, `.mir` text parser/printer, SSA construction framework, and target-agnostic middle-end optimizer.

---

## Unified In-Place IR & Strict Target Firewall

Unlike dual-IR compilers that build and discard a high-level SSA IR before constructing a separate MachineIR, EzPacker uses **one intrusive IR graph (`EzMir`)** from frontend lowering all the way to binary byte encoding:

![Unified In-Place IR Progression](../docs/assets/unified-ir-progression.svg)

### The Hard Architectural Invariant
`EzMir` **must never** link against or `#include` `EzTriple` or `EzTargets`, and `EzMir/src/*.cpp` must contain **zero** hardcoded target or ABI literals (`"Win64"`, `"SysV_AMD64"`, `"x86_64"`, `"riscv64"`).
- All target queries go through **`IMirTargetTransformInfo`** (`include/Target/IMirTargetTransformInfo.h`):
  - `getPointerBitWidth()` / `getMemDisplacementType(MirTypeTable*)`
  - `isStrictAlignment()` / `doesIntDivTrap()`
  - `isOperationLegal(MirInstructionOpCode, const MirType*)`
  - `isLegalImmediate(MirInstructionOpCode, size_t, int64_t, size_t)`
  - `getNumAllocatableGprs()` / `hasFreeScaledAddressing(int64_t)`
- Enforced on every build/CI run by `cmake -P CMake/CheckTargetAbstractionLint.cmake` (**0 violations**).

---

## Actual Middle-End Pipeline (`-O0` / `-O1` / `-Os` / `-O2`)

Orchestrated by `EzCompiler::CompilationPipeline`:

```mermaid
flowchart TD
    In["Frontend Output (Raw MIR: stack ALLOCs, non-SSA vregs)"] --> Inl{"-O1 or -O2?"}
    Inl -->|"Yes (skipped at -O0 & -Os)"| ModInl["Module: MirInlinerPass (-O1: 25/100, -O2: 45/180/800)"]
    Inl -->|"No"| Ver["Stage 0: MirVerifierPass"]
    ModInl --> Ver
    Ver --> CFG["CodeFlowAnalysisPass (+ MirAliasAnalysisPass registered)"]
    CFG --> O0Chk1{"Opt != -O0?"}
    O0Chk1 -->|"Yes"| M2R["MirMem2RegPass (promote non-escaping scalar ALLOCs)"]
    O0Chk1 -->|"-O0 (keep ALLOCs for -g)"| SSA["NonSsaToSsaPass (pruned SSA PHIs + renaming)"]
    M2R --> SSA
    SSA --> O0Chk2{"Opt != -O0?"}
    O0Chk2 -->|"-O0"| Done["Exit Stage 1 (--emit-mir) -> EzProtector / EzTriple Legalizer"]
    O0Chk2 -->|"-O1 / -Os / -O2"| Cfg1["MirCfgSimplifyPass"]
    Cfg1 --> Gvn1["MirGvnPass (dominator GVN/CSE + load forwarding + DCE)"]
    Gvn1 --> O2Chk{"Opt == -O2?"}
    O2Chk -->|"Yes"| Licm["MirLicmPass (innermost-first hoist; skips cheap TTI immediates)"]
    Licm --> Gvn2["Conditional MirGvnPass (if LICM modified MIR)"]
    Gvn2 --> Rot["MirLoopRotatePass (top-tested while -> guarded bottom-tested)"]
    Rot --> Ivsr["MirIndVarStrengthReducePass (iv * stride -> additive latch PHI)"]
    Ivsr --> Peep["MirPeepholePass (FlexInt/FlexFloat fold + TTI pow2 div/shift)"]
    O2Chk -->|"-O1 / -Os"| Peep
    Peep --> Cfg2["Conditional MirCfgSimplifyPass -> CodeFlowAnalysisPass -> LivenessAnalysisPass"]
    Cfg2 --> Done
```

> **Where does SSA Destruction (`PHI` elimination) happen?**  
> There is **no** SSA-destruction pass in `EzMir`. `PHI` instructions remain in SSA form across Stage 2 (`EzMir`) and Stage 3 (`EzTriple` Legalization) and are lowered directly into cycle-free parallel edge copies inside `EzTriple::MirInstructionSelectorPass` (`splitCriticalPhiEdges` + `eliminatePhiParallelCopyCycles` + target `selectPHI`).

---

## Verified `.mir` Syntax Example

Real `.mir` modules parsed by `EzMir::MirParser` use typed operations, semicolon statement terminators, and explicit `label %block` branch targets (from [`examples/branch_control_flow.mir`](../examples/branch_control_flow.mir)):

```mir
fn @abs_diff(i64 %a, i64 %b) -> i64 {
entry:
    %is_gt = CMP_SGT i1 %a, %b;
    BR_COND %is_gt, label %a_greater, label %b_greater;

a_greater:
    %diff1 = SUB i64 %a, %b;
    BR label %exit;

b_greater:
    %diff2 = SUB i64 %b, %a;
    BR label %exit;

exit:
    %res = PHI i64 [%diff1, %a_greater], [%diff2, %b_greater];
    RET i64 %res;
}
```

---

## Sub-Components

### 1. Core IR Hierarchy (`include/Builder/`, `Function/`, `Block/`, `Instruction/`, `Operand/`, `GlobalVar/`, `Debug/`)
- **`MirBuilderContext`:** Module container owning `IntrusiveLinkedList<MirFunction>`, `MirGlobalVar` definitions (constants, raw bytes, `MirGlobalRelocation`s), `MirTypeTable`, `MirDebugMetadata` (`DebugCompileUnit` + function/variable/global bindings), and global + thread-local worker `monotonic_buffer_resource` hooks.
- **`MirFunction`:** Intrusive list of `MirBlock`s, `CallingConvDesc`, `MirFunctionRegisterInfo` (virtual/physical registers, SSA def-use lists), `MirFunctionStackFrame` (`StackFrameObject` kinds: `Parameter`, `Variable`, `Spill`, `OutgoingArg`), and `MirFunctionAnalysisData`.
- **`MirInstruction` & `MirOperand`:** Each instruction stores an opcode, PMR operand vector, `MirInstructionMetadata` flags, optional `MirTargetInstructionDesc` (bound during ISel), and `SourceReference`. Concrete `MirOperand` subclasses:
  - `MirInteger` (`FlexInt`), `MirFloat` (`FlexFloat`), `MirRegister` (`MirRegisterRef`, `MirRegisterClass`, `MirRegisterBank`), `MirMemory` (`[base + index*scale + disp]`), `MirReference` (`Block`, `Function`, `GlobalVar`, `StackFrameObject`), and `MirRuntimeSymbol`.

### 2. Build-Time DSL Tables (`types.tyf`, `instructions.irdf`)
- `EzMir/types.tyf` -> `EzDslCli --emit-type-table` -> `MirTypeTable.{h,cpp}` (`_void`, `__bindToken`, `ptr`, `i1`..`i256`, `f32`/`f64`/`f128`, 128-bit SSE & 256-bit AVX vectors).
- `EzMir/instructions.irdf` -> `EzDslCli --emit-instructions` -> `MirInstructionSetDefs.h` (opcode enum, operand arity/directions, `CATEGORY`, `TIER`, and `MirInstructionFlags`).

### 3. `.mir` Parser & Printer (`include/Parser/`, `include/Printer/`)
- **`MirParser::parseModule`:** Exception-free Lexy parser supporting generic and target opcodes, `[base + index*scale + disp]` memory expressions, global data initializers, forward branch/call fixups, error recovery, and optional SSA verification.
- **`MirPrinter`:** Formats modules, functions, blocks, or single instructions in `MirPrinterMode::{Parseable, Diagnostic}` and `MirPrinterDetail::{General, Detailed}`.

### 4. Passes in `include/MirPasses/Passes/` (4 Analysis + 9 Transform)
- **Analysis (4):** `CodeFlowAnalysisPass`, `LivenessAnalysisPass`, `MirAliasAnalysisPass`, `MirVerifierPass`.
- **Transform (9):** `MirInlinerPass`, `MirMem2RegPass`, `NonSsaToSsaPass`, `MirCfgSimplifyPass`, `MirGvnPass`, `MirLicmPass`, `MirLoopRotatePass`, `MirIndVarStrengthReducePass`, `MirPeepholePass`.

---

## Tests (`tests/EzMirTestSuite/`)

20 GoogleTest binaries (including `T_MirTargetAbstractionRegression` verifying TTI-driven middle-end behavior):

```bash
ctest --test-dir build -R "^T_(Block|CodeFlowPass|Function|GlobalVar|Instruction|LivenessAnalysis|Mir|NonSsaToSsa|Operand)" --output-on-failure
cmake -P CMake/CheckTargetAbstractionLint.cmake
```
