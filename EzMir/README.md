# EzMir

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzMir` (shared library)

Target-independent Machine Intermediate Representation (MIR), SSA framework, and middle-end optimization pipeline.

## Hard Architectural Rule
`EzMir` **must never** depend on `EzTriple`, `EzTargets`, or target-specific headers. All target properties flow through `IMirTargetTransformInfo` (`EzMir/include/Target/IMirTargetTransformInfo.h`), enforced by `cmake/CheckTargetAbstractionLint.cmake` (0 violations).

## What it does
- **IR Data Model:** `MirBuilderContext` (PMR arena-backed), `MirFunction`, `MirBlock`, `MirInstruction`, `MirOperand` (`MirRegister`, `MirInteger`, `MirFloat`, `MirMemory`, `MirReference`, `MirVector`), `MirGlobalVar`, `MirTypeTable`, `MirFunctionStackFrame`.
- **DSL-Generated Tables:** `instructions.irdf` and `types.tyf` generate opcode enums, flags (`IsConditionalBranch`, `MayTrap`, `WritesMemory`, etc.), and type tables at build time via `EzDslCli`.
- **Text Parser:** Lexy-based `.mir` parser (`MirParser`) for direct MIR compilation and unit tests.
- **Debug Sidecar:** `MirDebugMetadata` (`EzMir/include/Debug/MirDebugMetadata.h`) carrying `DebugCompileUnit` plus `funcBindings`, `varBindings`, and `globalBindings`.
- **Analysis Passes:**
  - `CodeFlowAnalysisPass` — CFG predecessors/successors, RPO, dominators, natural loops.
  - `LivenessAnalysisPass` — per-block live-in/live-out sets.
  - `MirAliasAnalysisPass` — stack/global/pointer alias queries.
  - `MirVerifierPass` — structural, operand-type, bit-width, and SSA invariants.
- **Transform & Optimization Passes:**
  - `MirInlinerPass` — module-level bottom-up call inlining + dead internal function elimination.
  - `MirMem2RegPass` — promotes non-address-taken `ALLOC` slots to SSA registers.
  - `NonSsaToSsaPass` — Cytron et al. PHI insertion + renaming (with `m_hasUndefUse` guard).
  - `MirGvnPass` — dominator-tree value numbering + constant/copy propagation.
  - `MirLicmPass` — trap-safe loop-invariant code motion (skips standalone rematerializable 32-bit imm `MOV`s to avoid register pressure).
  - `MirLoopRotatePass` — rotates loops into bottom-tested form with guarded preheaders.
  - `MirIndVarStrengthReducePass` — replaces loop-variant multiplies by induction variables with running pointer/int PHIs.
  - `MirPeepholePass` — algebraic identities, constant folding, power-of-2 `SDIV`/`UDIV` shift reduction, dead code cleanup.
  - `MirCfgSimplifyPass` — branch folding, empty-block bypass, unreachable block pruning.
  - `MirSsaDestructionPass` — parallel-copy PHI deconstruction before register allocation.

## Tests (`tests/EzMirTestSuite`)
20 GoogleTest binaries:
`T_Block`, `T_CodeFlowPass`, `T_Function`, `T_GlobalVar`, `T_Instruction`, `T_LivenessAnalysis`, `T_MirAliasAnalysisPass`, `T_MirCfgSimplifyPass`, `T_MirExceptions`, `T_MirFunctionRegisterInfo`, `T_MirGvnPass`, `T_MirInlinerPass`, `T_MirLicmPass`, `T_MirParser`, `T_MirPeepholePass`, `T_MirRegisterDescriptor`, `T_MirTargetAbstractionRegression`, `T_MirVerifierPass`, `T_NonSsaToSsa`, `T_Operand`.

```bash
ctest --test-dir build -R "^T_(Block|CodeFlowPass|Function|GlobalVar|Instruction|LivenessAnalysis|Mir|NonSsaToSsa|Operand)" --output-on-failure
cmake -P cmake/CheckTargetAbstractionLint.cmake
```
