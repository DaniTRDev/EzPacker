# EzMir

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzMir` (shared library)

`EzMir` is EzPacker's Machine Intermediate Representation, SSA framework, and middle-end optimizer. Everything from the C/C++ frontend, `.mir` text parser, and `EzProtector` feeds into `EzMir`, and every target backend lowers out of it.

---

## The Approach & Hard Boundary Rule

Unlike LLVM (which splits LLVM IR and MachineIR into two completely separate data structures), EzPacker uses **one unified IR (`EzMir`)** all the way from frontend lowering down to binary encoding. Early on it holds SSA virtual registers, generic opcodes (`ADD`, `LOAD`, `ALLOC`, `PHI`), and high-level types; as it moves through `EzTriple`, instructions get rewritten in-place into target opcodes (`X86_ADD64rr`, `RV_ADDI64ri`) and physical registers. That avoids rebuilding the whole module twice and is a big reason `ezc` compiles faster than GCC at `-O1`/`-O2`.

**The one rule you cannot break:** `EzMir` **must never** depend on `EzTriple`, `EzTargets`, or any CPU-specific header. Whenever an optimization pass needs target info (pointer size, whether `i64` shifts are legal, whether `[base + idx*scale + disp]` folds into a memory operand, or if a 32-bit immediate is cheap to rematerialize), it asks `IMirTargetTransformInfo` (`EzMir/include/Target/IMirTargetTransformInfo.h`). `CMake/CheckTargetAbstractionLint.cmake` enforces this in CI and must stay at **0 violations**.

---

## Middle-End Pass Pipeline (`-O0` vs `-O1` vs `-O2`)

```mermaid
flowchart TD
    In["Raw MIR (stack ALLOCs, non-SSA)"] --> O0{"Opt level?"}
    O0 -->|"-O0"| Out0["Skip ME opts (keeps -O0 -g local StackFrameObjects intact)"]
    O0 -->|"-O1 / -O2"| Inl["Module: MirInlinerPass (-O1: 25/100, -O2: 45/180/800)"]
    Inl --> M2R["MirMem2RegPass (promote non-addr-taken ALLOCs)"]
    M2R --> SSA["NonSsaToSsaPass (Cytron PHIs + renaming)"]
    SSA --> GVN["MirGvnPass (dominator-tree value numbering + const prop)"]
    GVN --> O2Chk{"-O2?"}
    O2Chk -->|yes| Rot["MirLoopRotatePass (while -> guarded do-while)"]
    Rot --> LICM["MirLicmPass (hoist trap-safe invariants, skip cheap imm32)"]
    LICM --> IVSR["MirIndVarStrengthReducePass (affine mul -> add PHI)"]
    IVSR --> Peep["MirPeepholePass (algebraic + FlexInt/FlexFloat fold + pow2 div)"]
    O2Chk -->|"-O1"| Peep
    Peep --> CFG["MirCfgSimplifyPass (fold branches, merge blocks, prune dead)"]
    CFG --> Dest["MirSsaDestructionPass (PHIs -> parallel edge copies)"]
    Dest --> BE["Hand off to EzTriple Backend"]
```

---

## Concrete Pass Walkthrough Example

Here's what a tiny loop looks like as it moves through `EzMir`:

**1. Fresh out of EDG (stack-based, non-SSA):**
```mir
entry:
  %sum_slot = ALLOC i64
  STORE i64 0, %sum_slot
  %i_slot   = ALLOC i64
  STORE i64 0, %i_slot
  BR loop_hdr

loop_hdr:
  %i0 = LOAD i64 %i_slot
  %cmp = CMP_LT %i0, %n
  BR_COND %cmp, loop_body, exit

loop_body:
  %idx = MUL i64 %i0, 8          ; affine stride multiply
  %ptr = ADD ptr %arr, %idx
  %val = LOAD i64 %ptr
  %s0  = LOAD i64 %sum_slot
  %s1  = ADD i64 %s0, %val
  STORE i64 %s1, %sum_slot
  %i1  = ADD i64 %i0, 1
  STORE i64 %i1, %i_slot
  BR loop_hdr
```

**2. After `MirMem2RegPass` -> `NonSsaToSsaPass` -> `MirLoopRotatePass` -> `MirIndVarStrengthReducePass`:**
- `Mem2Reg` + `NonSsaToSsa` kill the stack traffic and turn `%sum` and `%i` into SSA `PHI`s.
- `LoopRotate` flips the loop to bottom-tested so there's only **1 branch per iteration** instead of 2, and creates a guaranteed preheader.
- `IVSR` replaces `MUL %i, 8` with a running pointer/offset `PHI` incremented by `+8` each iteration (using `FlexInt` so 32-bit sign/wrap math never breaks).

```mir
loop_body:
  %sum = PHI [0, preheader], [%s1, loop_body]
  %ptr = PHI [%arr, preheader], [%ptr_next, loop_body]
  %i   = PHI [0, preheader], [%i1, loop_body]
  %val = LOAD i64 %ptr
  %s1  = ADD i64 %sum, %val
  %ptr_next = ADD ptr %ptr, 8    ; no more MUL!
  %i1  = ADD i64 %i, 1
  %cmp = CMP_LT %i1, %n
  BR_COND %cmp, loop_body, exit
```

---

## Sub-Components

### 1. Core IR Data Model (`Block/`, `Function/`, `GlobalVar/`, `Instruction/`, `Operand/`, `Type/`, `Builder/`)
- `MirBuilderContext`: Owns the PMR arena, `MirTypeTable`, functions, and globals.
- `MirFunction` -> `MirBlock` (intrusive list) -> `MirInstruction` (intrusive list) -> `MirOperand` (`MirRegister`, `MirInteger`, `MirFloat`, `MirMemory`, `MirReference`, `MirVector`).
- `MirFunctionRegisterInfo`: Tracks virtual/physical register classes, def/use chains, and SSA vreg IDs.
- `MirFunctionStackFrame`: Tracks `ALLOC` objects, spill slots, outgoing arg area, and alignment.
- `MirDebugMetadata` (`Debug/MirDebugMetadata.h`): Sidecar holding `DebugCompileUnit` + `funcBindings`, `varBindings`, `globalBindings` so IR rewrites don't lose debug locations.

### 2. DSL-Generated IR Tables (`instructions.irdf`, `types.tyf`)
`EzDslCli` builds `MirInstructionSet`, `MirInstructionMetadata` (bitflags like `IsConditionalBranch`, `MayTrap`, `WritesMemory`, `IsTerminator`, `IsCommutative`), and `MirTypeTable` at compile time so opcode tables never drift.

### 3. `.mir` Text Parser (`Parser/`)
Lexy-based `MirParser` lets you write small `.mir` reproducers and unit tests directly without 100 lines of C++ builder boilerplate.

### 4. Analysis Passes (`MirPasses/Passes/`)
- **`CodeFlowAnalysisPass`**: Predecessors/successors, RPO, Cooper-Harvey-Kennedy immediate dominators, dominance frontiers, and natural loops. Cached between passes that preserve CFG shape.
- **`LivenessAnalysisPass`**: Backward dataflow over `DenseBitSet` computing per-block `liveIn`/`liveOut`.
- **`MirAliasAnalysisPass`**: Traces pointers back to underlying objects (`ALLOC`, `MirGlobalVar`, argument, unknown) + offset/size so GVN and LICM know when loads/stores can't alias.
- **`MirVerifierPass`**: Validates CFG edges, terminator placement, operand counts/types/widths, PHI predecessors, and SSA dominance.

### 5. Optimization & Transform Passes (`MirPasses/Passes/`)
- **`MirInlinerPass`**: Bottom-up call-graph inliner + dead internal function removal. Uses `-O1` (`25/100`) and `-O2` (`45/180/800`) budgets plus `IMirTargetTransformInfo` call costs.
- **`MirMem2RegPass`**: Promotes non-address-taken `ALLOC`s to vregs.
- **`NonSsaToSsaPass`**: Cytron et al. minimal PHI placement + dominator-tree renaming (with `m_hasUndefUse` guard so partially-initialized locals don't get corrupted).
- **`MirGvnPass`**: Dominator-tree scoped hash-based GVN + constant/copy propagation.
- **`MirLoopRotatePass`**: Top-tested -> bottom-tested loop rotation with guarded preheader.
- **`MirLicmPass`**: Hoists loop-invariant, trap-safe ops to preheaders. **Important invariant:** explicitly skips standalone rematerializable 32-bit immediate `MOV`s (checked via `IMirTargetTransformInfo`) — hoisting cheap immediates just stretches their live range across calls/loops and causes pointless spills!
- **`MirIndVarStrengthReducePass`**: Turns affine loop multiplies into running add-PHIs.
- **`MirPeepholePass`**: Algebraic identities (`x+0`, `x*1`, `x^x`), `FlexInt`/`FlexFloat` constant folding, target-guarded power-of-2 `SDIV`/`UDIV` -> shift reduction, and dead code cleanup.
- **`MirCfgSimplifyPass`**: Constant branch folding, single-pred block merging, empty trampoline bypass, unreachable block pruning.
- **`MirSsaDestructionPass`**: Lowers `PHI`s into parallel edge copies, breaking lost-copy and swap cycles with temp registers.

---

## Tests (`tests/EzMirTestSuite`)
20 GoogleTest binaries (`T_Block`, `T_CodeFlowPass`, `T_Function`, `T_GlobalVar`, `T_Instruction`, `T_LivenessAnalysis`, `T_MirAliasAnalysisPass`, `T_MirCfgSimplifyPass`, `T_MirExceptions`, `T_MirFunctionRegisterInfo`, `T_MirGvnPass`, `T_MirInlinerPass`, `T_MirLicmPass`, `T_MirParser`, `T_MirPeepholePass`, `T_MirRegisterDescriptor`, `T_MirTargetAbstractionRegression`, `T_MirVerifierPass`, `T_NonSsaToSsa`, `T_Operand`):

```bash
ctest --test-dir build -R "^T_(Block|CodeFlowPass|Function|GlobalVar|Instruction|LivenessAnalysis|Mir|NonSsaToSsa|Operand)" --output-on-failure
cmake -P CMake/CheckTargetAbstractionLint.cmake
```
