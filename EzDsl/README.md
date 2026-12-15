# EzDsl

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzDslCore`, `EzDslCli` (executable)

Meta-compiler and C++ code-generation toolkit driving EzPacker's IR definitions and target backends.

## What it does
Parses, semantically validates, and compiles declarative DSL files into C++ headers/sources at build time so adding a new instruction, register, calling convention, legalizer rule, or architecture requires minimal boilerplate.

### Supported DSL Dialects
- `.tyf` — Type definitions (`MirTypeTable` generation).
- `.irdf` — High-level MIR instruction definitions (`MirInstruction` metadata/opcodes).
- `.tdf` — Target descriptors (`TargetDesc`, `IMirTargetTransformInfo` hooks, libcall pools, subtargets/extensions).
- `.rdf` — Register files, banks, aliases, callee/caller-saved sets.
- `.tidf` — Target machine instructions & operands.
- `.edf` — Binary encoding tables.
- `.isdf` — Instruction selection patterns & matchers.
- `.lad` — Legalizer action matrices (`LEGAL`, `WIDENS`, `NARROW`, `LIBCALL`, `LOWER`).
- `.lrd` — Legalizer rewrite rules.
- `.ccdf` — Calling conventions (`SysV_AMD64`, `Win64`, `RV64_LP64D`, etc.).

## How it works
1. **Lexer/Parser** (Lexy-based AST builders in `Core/`).
2. **Sema Passes** (`SymbolTable` resolution, type/register/opcode validation, target-hook checks).
3. **Code Generators** (`CppMirTypeTableGenerator`, `CppMirInstructionGenerator`, `CppTargetDescGenerator`, `CppRegisterInfoGenerator`, `CppTargetInstructionGenerator`, `CppEncodingTableGenerator`, `CppInstructionSelectorGenerator`, `CppLegalizerGenerator`, `CppLegalizeRuleGenerator`, `CppCallingConvGenerator`).
4. **CLI Driver** (`EzDslCli`) invoked by CMake rules in `EzMir/CMakeLists.txt` and `EzTargets/*/CMakeLists.txt`.

## Tests
4 dedicated suites:
- `tests/EzDslLexerTestSuite` (8 tests): `T_CallingConvDefLang`, `T_InstructionSelectDefLang`, `T_IrInstructionDefLang`, `T_LegalizeActionDefLang`, `T_LegalizeRuleDefLang`, `T_TargetDescDefLang`, `T_TargetInstDefLang`, `T_TypeDefLang`.
- `tests/EzDslSemaTestSuite` (6 tests): `T_CallingConvDefLang`, `T_IrInstructionDefLang`, `T_LegalizeActionDefLang`, `T_TargetDescDefLang`, `T_TargetInstPass`, `T_TypeDefLang`.
- `tests/EzDslCodeGeneratorsTestSuite` (12 tests): `T_CodeGenerator`, `T_CppCallingConvGenerator`, `T_CppEncodingTableGenerator`, `T_CppInstructionSelectorGenerator`, `T_CppLegalizerGenerator`, `T_CppLegalizeRuleGenerator`, `T_CppMirInstructionGenerator`, `T_CppMirTypeTableGenerator`, `T_CppRegisterInfoGenerator`, `T_CppSourceEmitter`, `T_CppTargetDescGenerator`, `T_CppTargetInstructionGenerator`.
- `tests/EzDslCliTestSuite` (5 tests): `T_CommandLineParser`, `T_Driver`, `T_DriverLegalizeRules`, `T_EzMirIntegration`, `T_InfoDumper`.

```bash
ctest --test-dir build -R "DefLang|Cpp.*Generator|CppSourceEmitter|CodeGenerator|Driver|EzMirIntegration|InfoDumper|CommandLineParser" --output-on-failure
```
