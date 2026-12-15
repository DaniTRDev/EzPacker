# EzTriple

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzTriple` (shared library)

Target-generic backend lowering framework bridging `EzMir` to concrete CPU architectures in `EzTargets`.

## What it does
- **Target Descriptor Base:** `TargetDesc`, `TargetTransformInfoAdapter` (bridges DSL-generated `TargetDesc` + `LegalizerInfo` to `EzMir`'s `IMirTargetTransformInfo`), `TargetExtensionSet`, `LibcallRegistry`.
- **Legalization (`MirLegalizerPass`):** Queries target `LegalizerInfo` action tables (`LEGAL`, `WIDENS`, `NARROW`, `LIBCALL`, `LOWER`) and rewrites illegal types/opcodes.
- **ABI & Calling Convention Lowering (`CallingConvPass` / `MirAbiLowerer`):** Lowers `CALL`, `RET`, incoming args, variadic `va_list` save areas, and struct returns according to the active `CallingConvDesc`.
- **Instruction Selection (`MirInstructionSelectorPass`):** Pattern-matches legalized MIR onto target opcodes using DSL-generated matchers.
- **Register Coalescing (`MirRegisterCoalescerPass`):** Eliminates redundant register-to-register `MOV`s prior to allocation.
- **Register Allocation (`MirRegisterAllocatorPass`):** PMR-arena-backed `LinearScanStrategy` with bitmask scratch-register tracking, live-interval splitting, and spill-slot insertion.
- **Target Peephole (`MirTargetPeepholePass`):** Post-ISel / post-RA target cleanup (redundant moves, load/store folding).
- **Frame Lowering (`MirFrameLowererPass`):** Stack frame layout, callee-saved register spills, prologue/epilogue synthesis, dynamic stack allocation (`DALLOC`), and unwind metadata.

## Tests (`tests/EzTripleTestSuite`)
13 GoogleTest binaries:
`T_LibcallRegistry`, `T_MirAbiLowerer`, `T_MirFrameLowerer`, `T_MirInstructionSelector`, `T_MirLegalizer`, `T_MirRegisterAllocator`, `T_MirRegisterCoalescer`, `T_MirTargetPeepholePass`, `T_RiscV64RelocationResolver`, `T_RiscV64TargetDesc`, `T_TargetExtensionSet`, `T_X86_64RelocationResolver`, `T_X86_64TargetDesc`.

```bash
ctest --test-dir build -R "^T_(LibcallRegistry|MirAbiLowerer|MirFrameLowerer|MirInstructionSelector|MirLegalizer|MirRegisterAllocator|MirRegisterCoalescer|MirTargetPeepholePass|RiscV64RelocationResolver|RiscV64TargetDesc|TargetExtensionSet|X86_64RelocationResolver|X86_64TargetDesc)$" --output-on-failure
```
