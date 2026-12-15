# EzTargets

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzTargetsX86_64`, `EzTargetsX86_64Registration`, `EzTargetsRiscV64`, `EzTargetsRiscV64Registration`

Concrete CPU architecture backends generated from `EzDsl` specs plus target-specific lowering, frame, relocation, and binary encoding hooks.

## Supported Architectures
### `X86_64/` (`x86_64`)
- **ABIs:** System V AMD64 (Linux ELF64) and Microsoft x64 / Win64 (Windows PE/COFF).
- **ISA Coverage:** Full GPR64/32/16/8 scalar, SSE/SSE2/AVX 128/256-bit vector lowering, BMI/shift/div/imul, RIP-relative globals, dynamic stack allocation (`DALLOC`), DWARF5 & CodeView unwind metadata.
- **DSL Sources:** `x86_64.tdf`, `.rdf`, `.tidf`, `.edf`, `.isdf`, `.lad`, `.lrd`, `.ccdf` compiled by `EzDslCli` into `build/EzTargets/X86_64/generated/`.

### `RiscV64/` (`riscv64`)
- **ABI:** LP64D (Linux ELF64).
- **ISA Coverage:** RV64I/M/A/F/D/C, Bitmanip (`Zba`/`Zbb`/`Zbc`/`Zbs`), 128/256-bit RVV 1.0 vector lowering, PC-relative relocations (`R_RISCV_PCREL_HI20`/`LO12`, `R_RISCV_CALL_PLT`), DWARF5 register mapping.
- **DSL Sources:** `riscv64.tdf` + companion DSL specs compiled into `build/EzTargets/RiscV64/generated/`.

## Adding a New Target
1. Create `EzTargets/<Arch>/` with `.tdf`, `.rdf`, `.tidf`, `.edf`, `.isdf`, `.lad`, `.lrd`, `.ccdf`.
2. Wire `EzDslCli` generation in `EzTargets/<Arch>/CMakeLists.txt` — `TargetDesc` and `IMirTargetTransformInfo` hooks are generated automatically from your `.tdf` + `.lad`.
3. Implement `FrameLowerer`, `RelocationResolver`, `CodeEmitter`, and `Registration` entry point.
4. Register the new target in `EzTargets/CMakeLists.txt` and `EzCompiler`.
5. Run `cmake -P cmake/CheckTargetAbstractionLint.cmake` to ensure zero target leaks into `EzMir`.

## Tests
- `EzTripleTestSuite`: `T_X86_64TargetDesc`, `T_X86_64RelocationResolver`, `T_RiscV64TargetDesc`, `T_RiscV64RelocationResolver`, `T_TargetExtensionSet`.
- `EzCodeEmitterTestSuite`: `T_X86_64Encoding`, `T_X86_64CodeEmitter`, `T_RiscV64Encoding`, `T_RiscV64CodeEmitter`.
- `EzCompilerEndToEndTests`: Win64 + SysV runtime tests, ELF validator, and `T_DebugInfoEmission` (x86_64 + riscv64).

```bash
ctest --test-dir build -R "X86_64|RiscV64" --output-on-failure
```
