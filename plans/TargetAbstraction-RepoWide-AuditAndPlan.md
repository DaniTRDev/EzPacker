# Repo-Wide Target-Architecture Abstraction Audit & Plan

**Scope:** All target-agnostic layers across `EzCore`, `EzCodeEmitter`, `EzCompiler`, `EzDsl`, `EzProtector`, and `EzLinker`.
**Goal:** Identify every place where target-specific logic (x86-64, RISC-V 64, AArch64, ABI/register/relocation/debug encodings) leaks into target-agnostic code, and plan clean, data-driven or virtualized solutions without implementing them yet.
**Related Plan:** [`plans/EzTriple-NextPhase-ArchitectureAbstraction.md`](EzTriple-NextPhase-ArchitectureAbstraction.md) already covers `EzTriple` (Tiers A–C). Its **Phase 1a & 1b are complete**; **Phases 2–5 remain** and are tracked here under **Phase F**.

---

## Findings Catalog (by Layer)

### Layer 1 — Object Format Writers (`EzCodeEmitter`)

| # | Location | Smell / Broken Abstraction |
|---|---|---|
| L1.1 | `EzCodeEmitter/include/ObjectFormat/Elf64Writer.h:51, 64` & `EzCodeEmitter/src/ObjectFormat/Elf64Writer.cpp:94-160` | `Elf64Writer` defaults `m_machine` to `62` (`EM_X86_64`) and hardcodes `R_X86_64_*` / `R_RISCV_*` constants plus `if (machine == EM_RISCV)` relocation mapping inside the generic ELF64 writer. |
| L1.2 | `EzCodeEmitter/src/ObjectFormat/CoffWriter.cpp:70+` | Hardcodes `COFF_MACHINE_AMD64 = 0x8664` (`IMAGE_FILE_MACHINE_AMD64`) and `IMAGE_REL_AMD64_*` relocation types. |
| L1.3 | `EzCodeEmitter/include/Helpers.h:52-53` | Defaults `.text` section alignment to `16` and padding byte to `0x90` (x86 NOP) instead of querying the target/binary descriptor. |

### Layer 2 — Debug Info & Unwind/CFI (`EzCore`, `EzCodeEmitter`, `EzCompiler`)

| # | Location | Smell / Broken Abstraction |
|---|---|---|
| L2.1 | `EzCore/include/Debug/DebugInfo.h:232-310` & `EzCore/src/Debug/DebugInfo.cpp:247-330` | Closed `TargetArch` enum (`X86_64`, `RiscV64`, `AArch64`) coupled with hardcoded `mapX86_64ToDwarfReg`, `mapRiscV64ToDwarfReg`, `mapAArch64ToDwarfReg`, and `mapX86_64ToCodeViewReg` tables in `EzCore`. |
| L2.2 | `EzCodeEmitter/src/Debug/Dwarf5Emitter.cpp:337-347, 425, 618-687, 713, 1343-1344` | Repeated `arch == TargetArch::RiscV64 ? ... : ...` branches for SP register (`2` vs `7`), FP register (`6` vs `8`), DWARF register mapping, `minInstLen` (`2` vs `1`), and CIE `code_align` / `data_align` / `ret_addr_reg` (`16` RIP vs RISC-V `ra`). |
| L2.3 | `EzCodeEmitter/src/Debug/CodeViewEmitter.cpp:723-735` | Unconditionally calls `mapX86_64ToCodeViewReg` with hardcoded x86-64 register IDs (`5`, `4`). |
| L2.4 | `EzCompiler/src/EmissionEngine.cpp:1262-1360` | Binary ternary `isRiscV() ? RiscV64 : X86_64`, hardcoded `pointerSize = 8; isLittleEndian = true;`, and hardcoded per-arch CFI/unwind callee-saved register spill layouts (`ra`/`s0` `cfaOff -= 16` vs `rbp` `cfaOff -= 8`, plus `bank->getName().find("FPR")`). |
| L2.5 | `EzCompiler/src/CFrontend/CFrontendAdapter.cpp:376-378` & `EzCompiler/src/FrontendAdapter.cpp:165-167` | Duplicate binary ternary `isRiscV() ? RiscV64 : X86_64` for `compileUnit.arch`. |

### Layer 3 — Compiler Driver & C Frontend (`EzCompiler`)

| # | Location | Smell / Broken Abstraction |
|---|---|---|
| L3.1 | `EzCompiler/src/EmissionEngine.cpp:1210-1218` | `m_ctx.getOptions().target.isRiscV() \|\| targetDesc->getName().find("riscv") != npos` gate to call `elfWriter->setMachine(243)`. |
| L3.2 | `EzCompiler/src/CFrontend/ChibiccWrapper.cpp:267-275` | Hardcoded `if (m_target.isRiscV64())` block that undefines `__amd64`/`__x86_64` and defines `__riscv`/`__riscv_xlen`. |
| L3.3 | `EzCompiler/src/TargetTriple.cpp:45-117` | Hardcoded `"x86_64"` host default (`#if defined(_WIN32)` etc.) and arch-specific `isX86_64()` / `isRiscV()` / `isRiscV64()` dispatch helpers. |
| L3.4 | `EzCompiler/src/Main.cpp:9-10, 26-27` | Hardcoded `#include`s and `registerTarget()` calls for `EzTargets::X86_64` and `EzTargets::RiscV64`. |

### Layer 4 — DSL Code Generator & Sema (`EzDsl`)

| # | Location | Smell / Broken Abstraction |
|---|---|---|
| L4.1 | `EzDsl/CodeGenerators/src/CodeGenerators/CppTargetDescGenerator.cpp:230-295, 393-413, 515-599` | `const bool isX86 = (m_targetName == "X86_64" \|\| ...)` branching 7+ times to emit `X86AddressingModeMatcher`, multiple calling conventions (`SysV_AMD64`, `Win64`), and ELF/COFF binary descriptors. |
| L4.2 | `EzDsl/Sema/src/Sema/Encoding/EncodingDialect.cpp:19` | Hardcoded `kDefaultDialectName = "x86_64"` fallback. |

### Layer 5 — Triple Duplication & Linker (`EzProtector`, `EzLinker`)

| # | Location | Smell / Broken Abstraction |
|---|---|---|
| L5.1 | `EzProtector/include/Target/TargetPlatformSpec.h` & `EzProtector/src/Target/TargetPlatformSpec.cpp:33-120` | Duplicates triple parsing and defines its own closed `TargetArch` enum (`X86_64`, `RiscV64`, `Arm64`). |
| L5.2 | `EzLinker/src/EzLinkerDriver.cpp:160` | Hardcoded `"x86_64-w64-mingw32"` library search path. |
| L5.3 | `EzLinker/runtime/EzExceptionRuntime.cpp:6, 86` | `#if defined(__x86_64__)` / `#elif defined(__riscv)` inline arch blocks (runtime target code — should be split into `runtime/arch/<arch>/` rather than `#if` chains in one file). |

### Layer 6 — `EzTriple` Passes & Generic ISel (Additional Findings Beyond `EzTriple-NextPhase-ArchitectureAbstraction.md`)

| # | Location | Smell / Broken Abstraction |
|---|---|---|
| L6.1 | `EzTriple/src/Passes/MirTargetPeepholePass.cpp:443-444` | Hardcoded `"ADDI64ri"` check in `tryEliminateSelfMove` (RISC-V specific). |
| L6.2 | `EzTriple/src/Passes/MirTargetPeepholePass.cpp:693` | Hardcoded `fName == "UCOMISS" \|\| fName == "UCOMISD"` float-compare NaN/PF=1 guard (x86-64 specific). |
| L6.3 | `EzTriple/src/Passes/MirTargetPeepholePass.cpp:1004` | Hardcoded `name == "MV" \|\| name == "LI" \|\| name == "LUI"` pure-move/imm whitelist (RISC-V specific). |
| L6.4 | `EzTriple/src/InstructionSelector/MirAddressingModeMatcher.cpp:89` | Hardcoded x86 SIB scale factors `(scaleVal == 1 \|\| scaleVal == 2 \|\| scaleVal == 4 \|\| scaleVal == 8)` in the generic `MirAddressingModeMatcher` base class. |

> **Note (`EzMir/src/MirPasses/Passes` audit result):** All 9 generic MIR passes (`CodeFlowAnalysisPass`, `LivenessAnalysisPass`, `MirAliasAnalysisPass`, `MirCfgSimplifyPass`, `MirGvnPass`, `MirLicmPass`, `MirPeepholePass`, `MirVerifierPass`, `NonSsaToSsaPass`) were audited and are target-agnostic — they query `inst->getTargetDesc()->getTargetFlags()` rather than target/opcode names. The only `EzMir` target assumption is the `{16}` default variadic overflow offset in `EzMir/include/Function/MirFunction.h:32` (already tracked in `EzTriple` Phase 3).

---

## Phased Solution Plan

Each phase is independently shippable and testable.

### Phase A — Unified `TargetTriple` in `EzCore`
- **Fixes:** L3.3, L5.1
- **Design:**
  - Move canonical `TargetTriple` parsing and representation into `EzCore`.
  - Replace `EzCompiler/TargetTriple` and `EzProtector/TargetPlatformSpec` arch parsing with `EzCore::TargetTriple`.
  - Detect host architecture via `#if defined(__x86_64__) || defined(_M_X64)` / `#elif defined(__riscv)` / `#elif defined(__aarch64__)` instead of hardcoding `"x86_64"`.

### Phase B — Data-Driven Object Format & Relocation Hooks
- **Fixes:** L1.1, L1.2, L1.3, L3.1
- **Design:**
  - Add `getElfMachine()`, `getCoffMachine()`, `getTextAlignment()`, and `getTextPadByte()` to `TargetBinaryDesc` (or `TargetDesc`).
  - Add `mapElfRelocation(...)` / `mapCoffRelocation(...)` to `TargetRelocationResolver`.
  - Make `Elf64Writer` and `CoffWriter` consume these hooks; remove `EM_RISCV` / `COFF_MACHINE_AMD64` / `0x90` defaults from generic writers.
  - Delete the `isRiscV()` / `find("riscv")` gate in `EzCompiler/src/EmissionEngine.cpp:1210-1218`.

### Phase C — Target-Supplied Debug & Unwind Metadata
- **Fixes:** L2.1, L2.2, L2.3, L2.4, L2.5
- **Design:**
  - Introduce `TargetDebugDesc` (or virtual hooks on `TargetDesc` + `MirFrameLowerer::populateUnwindSavedRegs(...)`) supplying:
    - DWARF & CodeView register ID mappings
    - SP, FP, and return-address DWARF register IDs
    - `minInstLen`, CIE `code_align` / `data_align`, `pointerSize`, and `isLittleEndian`
    - Callee-saved register spill offsets for CFI/unwind generation
  - Remove `TargetArch` branches from `Dwarf5Emitter.cpp`, `CodeViewEmitter.cpp`, `EmissionEngine.cpp`, `CFrontendAdapter.cpp`, `FrontendAdapter.cpp`, and `DebugInfo.cpp`.

### Phase D — Data-Driven `CppTargetDescGenerator` in `EzDsl`
- **Fixes:** L4.1, L4.2
- **Design:**
  - Extend `.tdesc` grammar and Sema to declare `calling_conventions: [...]`, `object_formats: [...]`, and optional `addressing_mode_matcher: "..."`.
  - Delete all `isX86` branches in `CppTargetDescGenerator.cpp`.
  - Require an explicit dialect or manifest-driven default in `EncodingDialect.cpp` instead of `kDefaultDialectName = "x86_64"`.

### Phase E — Target-Supplied C Preprocessor Macros & Driver/Linker Cleanup
- **Fixes:** L3.2, L3.4, L5.2, L5.3
- **Design:**
  - Add `TargetDesc::getPredefinedCMacros()` and consume it in `ChibiccWrapper.cpp` instead of `if (m_target.isRiscV64())`.
  - Derive the MinGW sysroot tuple from `TargetTriple` in `EzLinkerDriver.cpp`.
  - Optionally auto-register enabled `EzTargets` via a CMake-generated `registerAllTargets()` header for `EzCompiler/src/Main.cpp`.
  - Split `EzLinker/runtime/EzExceptionRuntime.cpp` into `runtime/arch/<arch>/` files.

### Phase F — Complete `EzTriple` Phases 2–5
- **Fixes:** Remaining `EzTriple` / `EzMir` / `X86_64FrameLowerer` items
- **Design:** Execute Phases 2–5 from [`plans/EzTriple-NextPhase-ArchitectureAbstraction.md`](EzTriple-NextPhase-ArchitectureAbstraction.md):
  - **Phase 2:** Typed `MirRegisterBankKind` & `MirRegisterClass::getWidthBits()`, `IsMove` flag.
  - **Phase 3:** Extend `CallingConvDesc` (`getArgumentRegisters()`, `computeVariadicMetadata()`, wire `getRedZoneSize()`).
  - **Phase 4:** Architectural concept hooks on `TargetDesc` (`getHardwiredZeroRegister()`, `getArchitecturallyProtectedRegs()`, `INVERTIBLE_WITH`).
  - **Phase 5:** Regression guard mocks + CTest lint step.
  - **Additional L6 fixes:**
    - Replace `"ADDI64ri"` (L6.1) and `"MV"`/`"LI"`/`"LUI"` (L6.3) with descriptor flags (`IsMove`, `IsPureImmediate` / `IsZeroIdentity`).
    - Replace `"UCOMISS"`/`"UCOMISD"` (L6.2) with a descriptor flag (e.g., `MirInstructionFlags::SetsUnorderedFloatFlags`).
    - Virtualize `MirAddressingModeMatcher::isValidScaleFactor(int64_t)` (L6.4) so each target declares its legal scale factors instead of hardcoding `{1, 2, 4, 8}`.

---

## Resume Tracker & Verification Protocol

| Phase | Title | Status | Depends On | Primary Modules |
|---|---|---|---|---|
| **A** | Unified `TargetTriple` in `EzCore` | Not Started | — | `EzCore`, `EzCompiler`, `EzProtector` |
| **B** | Data-Driven Object Format & Relocation Hooks | Not Started | — | `EzCodeEmitter`, `EzMir`, `EzTargets`, `EzCompiler` |
| **C** | Target-Supplied Debug & Unwind Metadata | Not Started | Phase A | `EzCore`, `EzCodeEmitter`, `EzCompiler`, `EzTargets` |
| **D** | Data-Driven `CppTargetDescGenerator` in `EzDsl` | Not Started | — | `EzDsl`, `EzTargets` |
| **E** | Target-Supplied C Macros & Driver/Linker Cleanup | Not Started | Phase A | `EzCompiler`, `EzLinker`, `EzTargets` |
| **F** | Complete `EzTriple` Phases 2–5 | Not Started | — | `EzMir`, `EzTriple`, `EzTargets`, `EzDsl` |

### Verification Protocol (Per Phase)
1. Full CMake build (`cmake --build build --config Debug` or active preset) with zero new warnings.
2. Run `ctest --test-dir build --output-on-failure` and confirm zero regressions against baseline.
3. Add/run target-agnostic regression tests (e.g., mock target/CC with non-standard names) to verify no string-matching or arch-enum dispatch remains.

### Re-plan If
- Any phase requires breaking changes to public `EzCore` / `EzMir` ABI consumed by external tools.
- `TargetBinaryDesc` or `TargetRelocationResolver` ownership/lifetime conflicts with `DriverContext::m_sessionArena`.
- A new target (e.g., `AArch64`) is added mid-flight and exposes additional assumptions in `EzMusl` or `EzProtector`.
