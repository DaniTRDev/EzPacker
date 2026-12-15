# EzMir

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzMir` (shared library)

Target-independent Machine Intermediate Representation (MIR), SSA framework, and middle-end optimization pipeline.

## Hard Architectural Rule
`EzMir` **must never** depend on `EzTriple`, `EzTargets`, or target-specific headers. All target properties (pointer size, legal integer widths, addressing-mode foldability, division/shift legality, rematerialization costs) flow through `IMirTargetTransformInfo` (`EzMir/include/Target/IMirTargetTransformInfo.h`), enforced by `cmake/CheckTargetAbstractionLint.cmake` (0 violations).

## Sub-Components

### 1. Core IR Data Model (`Block/`, `Function/`, `GlobalVar/`, `Instruction/`, `Operand/`, `Type/`, `Builder/`)
- **Problem:** Middle-end passes and backend lowering both operate on the same IR; it must represent high-level SSA values, stack slots, globals, exception edges, and (after ISel) physical registers and target opcodes without rebuilding a second IR.
- **How it works:**
  - `MirBuilderContext`: Owns the PMR arena, type table, and `MirFunction`/`MirGlobalVar` storage.
  - `MirFunction` -> `MirBlock` (intrusive list) -> `MirInstruction` (intrusive list) -> `MirOperand` (`MirRegister`, `MirInteger`, `MirFloat`, `MirMemory`, `MirReference`, `MirVector`).
  - `MirFunctionRegisterInfo`: Tracks virtual/physical register classes, def/use links, and SSA virtual register allocation.
  - `MirFunctionStackFrame`: Tracks `ALLOC` stack objects, spill slots, outgoing call-argument area, and alignment.
  - `CallingConvDesc` / `CallLoweringState` / `ArgumentLocationDesc`: Target-neutral ABI metadata consumed by `EzTriple`.
  - `MirDebugMetadata` (`Debug/MirDebugMetadata.h`): Sidecar holding `DebugCompileUnit` plus `funcBindings`, `varBindings`, and `globalBindings` so IR transforms don't break debug info.

### 2. DSL-Generated IR Tables (`instructions.irdf`, `types.tyf`)
- **Problem:** Hand-maintaining opcode enums, instruction property bitflags (`IsConditionalBranch`, `MayTrap`, `WritesMemory`, `IsTerminator`, `IsCommutative`), and string printers causes silent drift whenever an opcode is added.
- **How it works:** `EzDslCli` compiles `instructions.irdf` and `types.tyf` at build time into C++ headers defining `MirInstructionSet`, `MirInstructionMetadata`, and `MirTypeTable`.

### 3. `.mir` Text Parser (`Parser/`)
- **Problem:** Writing C++ builder boilerplate for every unit test or compiler-explorer reproducer is slow and brittle.
- **How it works:** Lexy-based parser (`MirParser`) parses human-readable `.mir` text (functions, blocks, types, globals, SSA instructions, target opcodes) directly into a `MirBuilderContext`.

### 4. Target Transform Interface (`Target/IMirTargetTransformInfo.h`)
- **Problem:** Middle-end passes (Peephole, IVSR, LICM, Inliner) need target cost/legality answers (e.g., is `i64` shift legal? can `base + idx*scale + disp` fold into one addressing mode? is a 32-bit immediate cheap to rematerialize?) without hardcoding x86_64 assumptions that break RISC-V or ARM32.
- **How it works:** Pure virtual interface implemented by `EzTriple`'s `TargetTransformInfoAdapter` using DSL-generated `.tdf` + `.lad` data.

### 5. Analysis Passes (`MirPasses/Passes/`)
- **`CodeFlowAnalysisPass`**: Computes CFG predecessors/successors, Reverse Post-Order (RPO), Cooper-Harvey-Kennedy immediate dominators + dominator tree, dominance frontiers, and natural loop nests. Problem solved: gives every opt pass fast, cached CFG/loop structure.
- **`LivenessAnalysisPass`**: Iterative backward dataflow over `DenseBitSet` computing per-block `liveIn`/`liveOut` sets. Problem solved: drives dead-code pruning, coalescing, and linear-scan live intervals.
- **`MirAliasAnalysisPass`**: Classifies pointers by underlying object (`ALLOC` stack slot, `MirGlobalVar`, argument, unknown) and offset/size. Problem solved: lets GVN/LICM prove loads/stores don't alias before hoisting or forwarding.
- **`MirVerifierPass`**: Checks CFG integrity, terminator placement, operand counts/types/bit-widths, PHI predecessor matching, and SSA dominance. Problem solved: catches miscompilations immediately at the pass that introduced them.

### 6. Optimization & Transform Passes (`MirPasses/Passes/`)
- **`MirInlinerPass`**: Module-level bottom-up call-graph inliner + dead internal function elimination. Problem solved: eliminates call overhead and exposes cross-function constant folding; uses `-O1` (`25/100`) and `-O2` (`45/180/800`) instruction budgets plus `IMirTargetTransformInfo` call-cost heuristics.
- **`MirMem2RegPass`**: Promotes non-address-taken `ALLOC` stack slots into SSA virtual registers. Problem solved: frontends emit stack `ALLOC`/`LOAD`/`STORE` for every local variable; promoting them eliminates memory traffic and unlocks SSA optimizations.
- **`NonSsaToSsaPass`**: Cytron et al. minimal PHI placement at dominance frontiers + dominator-tree variable renaming (with `m_hasUndefUse` guard to avoid corrupting partially-initialized variables). Problem solved: converts non-SSA MIR into strict SSA form.
- **`MirGvnPass`**: Dominator-tree scoped hash-based Global Value Numbering + constant/copy propagation. Problem solved: eliminates redundant computations across basic blocks in a single dominator walk.
- **`MirLoopRotatePass`**: Converts top-tested `while`/`for` loops into bottom-tested `do-while` loops with a guarded preheader. Problem solved: turns 2 branches/iteration into 1 and guarantees a dominating preheader where LICM can safely hoist invariants.
- **`MirLicmPass`**: Hoists loop-invariant, trap-safe instructions into loop preheaders while respecting `MirAliasAnalysisPass` and `IMirTargetTransformInfo` (explicitly skips standalone rematerializable 32-bit immediate `MOV`s to avoid spilling across calls/loops). Problem solved: removes redundant work from inner loops without inflating register pressure.
- **`MirIndVarStrengthReducePass`**: Detects affine induction variables (`i * stride + base`) and replaces multiplies with running add-PHIs (using `FlexInt` for 32-bit MSB-safe stride math). Problem solved: replaces expensive loop-body `IMUL`s with cheap `ADD`s.
- **`MirPeepholePass`**: Local algebraic simplifications (`x+0`, `x*1`, `x^x`, double negations), `FlexInt`/`FlexFloat` constant folding, target-guarded power-of-2 `SDIV`/`UDIV` shift reduction, and dead instruction removal. Problem solved: cleans up redundant operations left behind by lowering and prior passes.
- **`MirCfgSimplifyPass`**: Folds constant conditional branches, merges single-predecessor blocks, bypasses empty trampoline blocks, and prunes unreachable blocks. Problem solved: compacts CFG and removes dead paths after inlining/GVN.
- **`MirSsaDestructionPass`**: Replaces `PHI` nodes with parallel copies on predecessor edges (resolving lost-copy and swap cycles with temporary registers). Problem solved: backends and linear-scan RA operate on conventional non-SSA registers.

## Tests (`tests/EzMirTestSuite`)
20 GoogleTest binaries:
`T_Block`, `T_CodeFlowPass`, `T_Function`, `T_GlobalVar`, `T_Instruction`, `T_LivenessAnalysis`, `T_MirAliasAnalysisPass`, `T_MirCfgSimplifyPass`, `T_MirExceptions`, `T_MirFunctionRegisterInfo`, `T_MirGvnPass`, `T_MirInlinerPass`, `T_MirLicmPass`, `T_MirParser`, `T_MirPeepholePass`, `T_MirRegisterDescriptor`, `T_MirTargetAbstractionRegression`, `T_MirVerifierPass`, `T_NonSsaToSsa`, `T_Operand`.

```bash
ctest --test-dir build -R "^T_(Block|CodeFlowPass|Function|GlobalVar|Instruction|LivenessAnalysis|Mir|NonSsaToSsa|Operand)" --output-on-failure
cmake -P cmake/CheckTargetAbstractionLint.cmake
```
