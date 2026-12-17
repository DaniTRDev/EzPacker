# Target-Architecture Abstraction: Master Implementation Plan

**Scope:** Repo-wide removal of target-dependent code from target-agnostic layers (`EzCore`, `EzCodeEmitter`, `EzCompiler`, `EzDsl`, `EzMir`, `EzTriple`, `EzProtector`, `EzLinker`).
**Audit Reference:** [`plans/TargetAbstraction-RepoWide-AuditAndPlan.md`](TargetAbstraction-RepoWide-AuditAndPlan.md) and [`plans/EzTriple-NextPhase-ArchitectureAbstraction.md`](EzTriple-NextPhase-ArchitectureAbstraction.md) (Phase 1a & 1b complete).

---

## Master Execution Order & Status

| Workstream | Title | Status | Depends On | Primary Modules |
|---|---|---|---|---|
| **WS1** | Unified `TargetTriple` in `EzCore` | Done | — | `EzCore`, `EzCompiler`, `EzProtector`, `EzLinker` |
| **WS2** | Data-Driven Object Formats & Relocations | Done | — | `EzCodeEmitter`, `EzTriple`, `EzTargets`, `EzCompiler` |
| **WS3** | Target-Supplied Debug & Unwind Metadata | Done | WS1 | `EzCore`, `EzCodeEmitter`, `EzTriple`, `EzTargets`, `EzCompiler` |
| **WS4** | Data-Driven `EzDsl` Codegen | In Progress | — | `EzDsl`, `EzTargets` |
| **WS5** | `EzTriple` & `EzMir` Pass & ISel Cleanup | Done | WS4 (for 5b) | `EzMir`, `EzTriple`, `EzTargets`, `EzDsl` |
| **WS6** | Driver, C Frontend Macros & Regression Guards | Done | WS1, WS5 | `EzCompiler`, `EzLinker`, `tests` |

---

## Workstream 1 — Unified `TargetTriple` in `EzCore` (Foundation)

**Goal:** Eliminate duplicate triple parsers and hardcoded `"x86_64"` host defaults.

1. **Create `EzCore/include/TargetTriple.h` & `EzCore/src/TargetTriple.cpp`:**
   - Canonical `arch` / `vendor` / `os` / `abi` parsing and normalization.
   - Host-architecture detection via `#if defined(__x86_64__) || defined(_M_X64)` / `#elif defined(__riscv) && (__riscv_xlen == 64)` / `#elif defined(__aarch64__) || defined(_M_ARM64)` instead of hardcoded `"x86_64"`.
2. **Migrate `EzCompiler/include/TargetTriple.h` & `EzCompiler/src/TargetTriple.cpp`:**
   - Replace with a thin alias/wrapper over `EzCore::TargetTriple`.
3. **Migrate `EzProtector/include/Target/TargetPlatformSpec.h` & `EzProtector/src/Target/TargetPlatformSpec.cpp`:**
   - Replace duplicate triple parsing and closed `TargetArch` enum with `EzCore::TargetTriple`.
4. **Update `EzLinker/src/EzLinkerDriver.cpp:160`:**
   - Derive the MinGW sysroot tuple from `TargetTriple` instead of hardcoding `"x86_64-w64-mingw32"`.

**Verification:** `cmake --build build --config Debug` + `ctest --test-dir build --output-on-failure`.

---

## Workstream 2 — Data-Driven Object Formats & Relocations

**Goal:** Remove `EM_X86_64`, `EM_RISCV`, `COFF_MACHINE_AMD64`, `0x90` NOP padding, and relocation-type switches from `EzCodeEmitter` and `EzCompiler`.

1. **Extend `TargetBinaryDesc` (`EzTriple/include/Descriptors/TargetBinaryDesc.h`):**
   ```cpp
   virtual uint16_t getObjectMachineId() const { return 0; }
   virtual uint8_t getTextPadByte() const { return 0x00; }
   virtual uint32_t mapObjectRelocationType(RelocationType type) const;
   ```
2. **Implement overrides in `EzTargets/X86_64` and `EzTargets/RiscV64`:**
   - `X86_64`: `EM_X86_64 = 62`, `IMAGE_FILE_MACHINE_AMD64 = 0x8664`, `0x90`, `R_X86_64_*`, `IMAGE_REL_AMD64_*`.
   - `RiscV64`: `EM_RISCV = 243`, `0x00`, `R_RISCV_*`.
3. **Update `Elf64Writer` & `CoffWriter` (`EzCodeEmitter`):**
   - `Elf64Writer` (`EzCodeEmitter/include/ObjectFormat/Elf64Writer.h`, `EzCodeEmitter/src/ObjectFormat/Elf64Writer.cpp`): accept machine ID + relocation mapper callback/interface; remove `EM_X86_64` default and `if (machine == EM_RISCV)` branch.
   - `CoffWriter` (`EzCodeEmitter/src/ObjectFormat/CoffWriter.cpp`): accept machine ID + relocation mapper; remove `COFF_MACHINE_AMD64` and `IMAGE_REL_AMD64_*` hardcoding.
   - `EzCodeEmitter/include/Helpers.h:52-53`: pass `binDesc->getFunctionAlignment()` and `binDesc->getTextPadByte()`.
4. **Update `EzCompiler/src/EmissionEngine.cpp:1210-1218`:**
   - Delete `m_ctx.getOptions().target.isRiscV()` / `targetDesc->getName().find("riscv")` gate; pass `binDesc->getObjectMachineId()`.

**Verification:** Full build + CTest (including object emission & E2E tests).

---

## Workstream 3 — Target-Supplied Debug & Unwind Metadata

**Goal:** Remove `TargetArch` enum branches and hardcoded DWARF/CodeView/CFI register IDs from `EzCore`, `EzCodeEmitter`, and `EzCompiler`.

1. **Define `TargetDebugInfo` (`EzCore/include/Debug/TargetDebugInfo.h`):**
   - Fields: `pointerSize`, `isLittleEndian`, `minInstLen`, `cieCodeAlign`, `cieDataAlign`, `dwarfSpReg`, `dwarfFpReg`, `dwarfReturnAddrReg`.
   - Callbacks/virtuals: `mapDwarfReg(uint32_t regId, bool isFpr)` and `mapCodeViewReg(uint32_t regId, bool isFpr, uint32_t byteSize)`.
2. **Add hooks to `TargetDesc` & `MirFrameLowerer`:**
   - `TargetDesc`: `virtual const TargetDebugInfo &getDebugInfo() const`
   - `MirFrameLowerer`:
     ```cpp
     virtual void populateUnwindSavedRegs(const MirFunction *func, bool hasFp,
                                          int64_t totalFrameSize,
                                          std::vector<EzCore::Debug::DebugSavedReg> &out) const;
     ```
3. **Implement in `EzTargets/X86_64` and `EzTargets/RiscV64`.**
4. **Clean up consumers:**
   - `EzCodeEmitter/src/Debug/Dwarf5Emitter.cpp`: read `TargetDebugInfo` instead of `arch == TargetArch::RiscV64 ? ... : ...`.
   - `EzCodeEmitter/src/Debug/CodeViewEmitter.cpp:723-735`: use `TargetDebugInfo::mapCodeViewReg(...)` instead of `mapX86_64ToCodeViewReg(useFp ? 5 : 4, ...)`.
   - `EzCompiler/src/EmissionEngine.cpp:1262-1360`: delegate unwind saved-reg population to `MirFrameLowerer::populateUnwindSavedRegs(...)`; read `pointerSize` and `isLittleEndian` from `TargetDebugInfo`.
   - `EzCompiler/src/CFrontend/CFrontendAdapter.cpp:376-378` & `EzCompiler/src/FrontendAdapter.cpp:165-167`: remove `isRiscV() ? RiscV64 : X86_64` ternaries.
   - `EzCore/src/Debug/DebugInfo.cpp:247-330`: deprecate/remove hardcoded `mapX86_64ToDwarfReg` / `mapRiscV64ToDwarfReg` / `mapAArch64ToDwarfReg` / `mapX86_64ToCodeViewReg` dispatch.

**Verification:** Full build + CTest (including DebugInfo tests).

---

## Workstream 4 — Data-Driven `EzDsl` Codegen

**Goal:** Eliminate `isX86` branching in `CppTargetDescGenerator.cpp` and `"x86_64"` default in `EncodingDialect.cpp`.

1. **Extend `.tdesc` grammar & Sema (`EzDsl/Lexer`, `EzDsl/Sema`):**
   - Support `calling_conventions: [...]`, `object_formats: [...]`, and optional `addressing_mode_matcher: "..."`.
2. **Update `EzTargets/X86_64/x86_64.tdesc` and `EzTargets/RiscV64/riscv64.tdesc`** to declare these properties explicitly.
3. **Update `EzDsl/CodeGenerators/src/CodeGenerators/CppTargetDescGenerator.cpp`:**
   - Delete all `const bool isX86 = ...` branches (lines 230–295, 393–413, 515–599) and emit purely from the parsed `.tdesc` declarations.
4. **Update `EzDsl/Sema/src/Sema/Encoding/EncodingDialect.cpp:19`:**
   - Remove hardcoded `kDefaultDialectName = "x86_64"`; require explicit dialect or manifest-driven selection.

**Verification:** Rebuild `EzDsl`, regenerate `EzTargets` headers/sources, and run CTest.

---

## Workstream 5 — `EzTriple` & `EzMir` Pass & ISel Cleanup

**Goal:** Unify `EzTriple` Phases 2–5 with Layer 6 (`MirAddressingModeMatcher` & `MirTargetPeepholePass` fixes).

- **5a. Move `X86AddressingModeMatcher` out of `EzTriple`:**
  - Move `X86AddressingModeMatcher` from `EzTriple/include/InstructionSelector/MirAddressingModeMatcher.h` + `.cpp` into `EzTargets/X86_64/include/InstructionSelector/X86AddressingModeMatcher.h` + `.cpp`.
  - Keep only the pure abstract `MirAddressingModeMatcher` interface in `EzTriple`.
- **5b. Typed Register Banks/Classes (`EzMir` + `EzDsl`):**
  - Add `enum class MirRegisterBankKind : uint8_t { Unknown, GPR, FPR, VR, CCR };` to `MirRegisterBank` and `size_t getWidthBits() const` to `MirRegisterClass` (populated by `.tdesc` codegen).
  - Replace all `find("FPR")` / `find("GPR")` / width-by-suffix parsing in `MirTargetPeepholePass`, `MirAbiLowerer`, `MirRegisterAllocator`, and `RegisterAllocationStrategy`.
- **5c. Descriptor Flags for Peephole (`EzMir` + `.idf` + `EzTriple`):**
  - Add to `MirInstructionFlags` (`EzMir/include/Instruction/MirInstructionMetadata.h`):
    - `IsPureImmediate = 1 << 17` (replaces `"LI"` / `"LUI"` in `MirTargetPeepholePass.cpp:1004`)
    - `SetsUnorderedFloatFlags = 1 << 18` (replaces `"UCOMISS"` / `"UCOMISD"` in `MirTargetPeepholePass.cpp:693`)
    - `ZeroesUpperBits = 1 << 19` (replaces `"MOV32rr"` exclusions in `MirTargetPeepholePass.cpp:477, 508`)
  - Declare `IsMove` on RISC-V `MV` (removes `"MV"` fallback), handle `ADDI64ri` self-move/zero-identity via flags (`MirTargetPeepholePass.cpp:443-444`), and add `INVERTIBLE_WITH(...)` in `.idf` (replaces `BEQ`/`BNE`/`JE`/`JNE` table in `MirTargetPeepholePass.cpp:649-664`).
  - Replace `memWidthBytes()` string parsing with `MirMemory` operand type width.
- **5d. `CallingConvDesc` & `TargetDesc` Hooks:**
  - Add `getArgumentRegisters()` and `computeVariadicMetadata(...)` to `CallingConvDesc` (generated from `.ezcc`), removing `"Win64"` / `"SysV_AMD64"` string gates and hardcoded hwId sets in `MirRegisterAllocator.cpp`, `MirAbiLowerer.cpp`, `MirFunction.h:32`, and `X86_64FrameLowerer.cpp`.
  - Add `getHardwiredZeroRegister()` and `getArchitecturallyProtectedRegs()` to `TargetDesc`, removing `"zero"` / `"rsp"/"rbp"/"sp"/"s0"/"fp"` in `MirTargetPeepholePass.cpp:459, 603, 1054-1056`.

**Verification:** Full build + CTest (all `EzMir`, `EzTriple`, and 47 E2E compiler tests).

---

## Workstream 6 — Driver, C Frontend Macros & Regression Guards

**Goal:** Remove remaining target hardcoding in `EzCompiler` / `EzLinker` and lock in target-agnosticism with automated checks.

1. **Target-supplied C preprocessor macros:**
   - Add `virtual std::vector<std::pair<std::string_view, std::string_view>> getPredefinedCMacros() const` to `TargetDesc`.
   - Consume it in `EzCompiler/src/CFrontend/ChibiccWrapper.cpp:267-275` instead of `if (m_target.isRiscV64())`.
2. **CMake-generated target registration:**
   - Generate `EzTargetsRegistration.h` (`registerAllTargets()`) from enabled targets in `EzTargets/CMakeLists.txt` and call it from `EzCompiler/src/Main.cpp`.
3. **Runtime arch split:**
   - Split `EzLinker/runtime/EzExceptionRuntime.cpp` into `runtime/arch/<arch>/` files.
4. **Regression guards:**
   - Add renamed mock target/CC (`"MockArchClone"`, `"MockWin64Clone"`) in `EzTripleTestSuite` to catch any reintroduced name-based dispatch.
   - Add a CTest lint step scanning target-agnostic `src/` directories for forbidden arch/ABI/register literal comparisons.

**Verification:** Full build + full CTest suite including the new lint test.

---

## Risks & Open Decisions for Review

1. **`EzCore::TargetTriple` scope:** Should `EzCompiler::TargetTriple` be a `using TargetTriple = EzCore::TargetTriple;` alias or replaced directly at all call sites? (Alias minimizes diff; direct replacement is cleaner.) REPPLY: Direct replacement.
2. **`TargetBinaryDesc` vs `TargetRelocationResolver`:** Relocation mapping (`mapObjectRelocationType`) can live on `TargetBinaryDesc` or `TargetRelocationResolver`. `TargetBinaryDesc` is already passed to `EmissionEngine` for object format selection, making it the natural home. REPPLY: Move it to TargetBinaryDesc.
3. **`EncodingDialect.cpp` default:** Removing `kDefaultDialectName = "x86_64"` requires every `.enc` / `.tdesc` file to specify its dialect explicitly; we should verify all existing DSL files declare one before flipping the default. REPPLY: Okay, verifiy it.
