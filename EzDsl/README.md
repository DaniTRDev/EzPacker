# EzDsl

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzDslLexer`, `EzDslSema`, `EzDslCodeGenerators`, `EzDslCli` (executable)

Meta-compiler and C++ code-generation toolkit driving EzPacker's IR definitions and target backends (analogous to LLVM TableGen, but split into 10 strongly-typed dialects).

## Problem It Solves
Hand-writing instruction enums, register alias tables, calling-convention rules, legalizer matrices, ISel pattern matchers, and binary encoders for multiple CPUs (`x86_64`, `riscv64`, future `arm32`/`aarch64`) produces tens of thousands of lines of error-prone boilerplate that silently drift out of sync. `EzDsl` turns compact declarative specs into verified C++ at build time.

## Sub-Components

### 1. Lexer & Parser (`EzDsl/Lexer/`)
- **Problem:** Each compiler domain (registers, binary encodings, ISel trees, legalizer rules, calling conventions) has distinct syntax needs; stuffing them into one untyped macro language hides syntax errors until C++ compile time.
- **How it works:** Built on Lexy (`Parser/*DefLang.h`, `Ast/*DefLangAst.h`, `ParseContext.h`). Each of the 10 dialects has a dedicated grammar and typed AST:
  - `.tyf` — Type definitions (`MirTypeTable`).
  - `.irdf` — Target-agnostic MIR opcodes and flags.
  - `.tdf` — Target descriptors, subtarget extensions, libcall pools, and `IMirTargetTransformInfo` hooks.
  - `.rdf` — Register files, banks, sub-register aliases, caller/callee-saved sets.
  - `.tidf` — Target machine instructions and operand constraints.
  - `.edf` — Binary instruction encoding bit-fields (x86 ModRM/REX/VEX, RISC-V R/I/S/B/U/J formats).
  - `.isdf` — Tree/DAG instruction selection patterns and matchers.
  - `.lad` — Legalizer action matrices (`LEGAL`, `WIDENS`, `NARROW`, `LIBCALL`, `LOWER`).
  - `.lrd` — Declarative legalizer rewrite rules.
  - `.ccdf` — Calling conventions (`SysV_AMD64`, `Win64`, `RV64_LP64D`).

### 2. Semantic Analyzer (`EzDsl/Sema/`)
- **Problem:** Cross-file references (e.g., an `.isdf` pattern referencing a `.tidf` opcode, a `.rdf` register bank, and a `.tyf` type) must be validated before codegen so typos fail with exact DSL source spans rather than cryptic generated-C++ compiler errors.
- **How it works:**
  - `SymbolTable` + `Scope` + typed symbol records (`Sema/Symbols/*Symbols.h`): Resolves cross-dialect names and validates types, bit-widths, register classes, and encoding field sizes.
  - `SemaPasses/` (`TypePass`, `IrInstructionPass`, `TargetDescPass`, `TargetInstPass`, `InstructionSelectPass`, `LegalizeActionPass`, `LegalizeRulePass`, `CallingConvPass`, `EncodingDialect`): Runs ordered validation passes per dialect and collects diagnostics via `EzCore::DiagnosticCollector`.

### 3. C++ Code Generators (`EzDsl/CodeGenerators/`)
- **Problem:** Generated C++ must be fast to compile, zero-overhead at runtime (constexpr tables, switch/matcher dispatch), and cleanly formatted.
- **How it works:**
  - `CppSourceEmitter`: Indentation-aware header/source writer with include guards and namespace management.
  - `EncodingCodegenBackend`: Translates `.edf` bit-layout specs into compact encoder tables.
  - 10 specialized generators (`CppMirTypeTableGenerator`, `CppMirInstructionGenerator`, `CppTargetDescGenerator`, `CppRegisterInfoGenerator`, `CppTargetInstructionGenerator`, `CppEncodingTableGenerator`, `CppInstructionSelectorGenerator`, `CppLegalizerGenerator`, `CppLegalizeRuleGenerator`, `CppCallingConvGenerator`): Emit self-contained `.h`/`.cpp` pairs into `build/<Subproject>/generated/`. Notably, `CppTargetDescGenerator` automatically wires `.tdf` + `.lad` data into `IMirTargetTransformInfo` queries.

### 4. CLI Driver (`EzDsl/Cli/`)
- **Problem:** CMake custom commands need a single deterministic invocation to parse a target's DSL graph, dump debug info when diagnosing rules, and emit C++ files only when inputs change.
- **How it works:** `CommandLineOptions`, `Driver`, and `InfoDumper` orchestrate multi-file loading, sema validation, and generator dispatch. Invoked automatically by `EzMir/CMakeLists.txt` and `EzTargets/*/CMakeLists.txt`.

## Tests
4 dedicated suites (31 CTest targets):
- `tests/EzDslLexerTestSuite` (8): `T_CallingConvDefLang`, `T_InstructionSelectDefLang`, `T_IrInstructionDefLang`, `T_LegalizeActionDefLang`, `T_LegalizeRuleDefLang`, `T_TargetDescDefLang`, `T_TargetInstDefLang`, `T_TypeDefLang`.
- `tests/EzDslSemaTestSuite` (6): `T_CallingConvDefLang`, `T_IrInstructionDefLang`, `T_LegalizeActionDefLang`, `T_TargetDescDefLang`, `T_TargetInstPass`, `T_TypeDefLang`.
- `tests/EzDslCodeGeneratorsTestSuite` (12): `T_CodeGenerator`, `T_CppCallingConvGenerator`, `T_CppEncodingTableGenerator`, `T_CppInstructionSelectorGenerator`, `T_CppLegalizerGenerator`, `T_CppLegalizeRuleGenerator`, `T_CppMirInstructionGenerator`, `T_CppMirTypeTableGenerator`, `T_CppRegisterInfoGenerator`, `T_CppSourceEmitter`, `T_CppTargetDescGenerator`, `T_CppTargetInstructionGenerator`.
- `tests/EzDslCliTestSuite` (5): `T_CommandLineParser`, `T_Driver`, `T_DriverLegalizeRules`, `T_EzMirIntegration`, `T_InfoDumper`.

```bash
ctest --test-dir build -R "DefLang|Cpp.*Generator|CppSourceEmitter|CodeGenerator|Driver|EzMirIntegration|InfoDumper|CommandLineParser" --output-on-failure
```
