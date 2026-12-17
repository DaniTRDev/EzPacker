# EzDsl

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzDslLexer`, `EzDslSema`, `EzDslCodeGenerators`, `EzDslCli` (executable)

`EzDsl` is EzPacker's meta-compiler (same job as LLVM TableGen, except instead of one untyped macro language, it's split into 10 small strongly-typed dialects).

---

## The Approach

Anyone who's worked on a multi-target compiler knows the pain of hand-maintaining register alias tables, binary bit-encodings, calling conventions, legalizer matrices, and ISel matchers in raw C++. You add one instruction and forget to update two switch statements, and it fails silently at runtime.

With `EzDsl`, you write compact declarative files per target and let `EzDslCli` validate cross-file references at build time and spit out constexpr C++ tables + matcher code into `build/<Subproject>/generated/`. Even better: `CppTargetDescGenerator` reads the target's `.tdf` and `.lad` files and **automatically wires `IMirTargetTransformInfo`**, so when you add a new architecture (say ARM32), the middle-end optimizer immediately knows what types/ops are legal without you hand-coding a separate TTI class.

```mermaid
flowchart LR
    subgraph Inputs["10 DSL Dialects"]
        D1[".tyf / .irdf (MIR types & ops)"]
        D2[".tdf / .rdf / .ccdf (Target, Regs, ABI)"]
        D3[".tidf / .edf (Target Ops & Bit Encodings)"]
        D4[".lad / .lrd / .isdf (Legalizer & ISel Patterns)"]
    end
    Inputs --> Lex["EzDslLexer (Lexy grammars -> Typed ASTs)"]
    Lex --> Sema["EzDslSema (SymbolTable + 9 validation passes)"]
    Sema --> Gen["EzDslCodeGenerators (10 C++ emitters)"]
    Gen --> Out["build/.../generated/*.h & *.cpp"]
    Out --> TTI["Auto-wired TargetDesc + IMirTargetTransformInfo"]
```

---

## The 10 Dialects at a Glance

| Ext | Dialect | What it defines | Generated C++ |
| :--- | :--- | :--- | :--- |
| `.tyf` | TypeDef | Core MIR types (`i8`..`i128`, `f32`/`f64`, vectors) | `MirTypeTable` |
| `.irdf` | IrInstructionDef | Generic MIR opcodes + property flags | `MirInstructionSetDefs` |
| `.tdf` | TargetDescDef | Target metadata, ISA extensions, libcall pools, TTI hooks | `*TargetDesc` + TTI wiring |
| `.rdf` | RegisterDef | Register files, banks, sub-reg aliases, caller/callee-saved | `*RegisterInfo` |
| `.tidf` | TargetInstDef | Machine instructions and operand constraints | `*TargetInstDefs` |
| `.edf` | EncodingDef | Bit-level encodings (x86 REX/ModRM/VEX, RISC-V R/I/S/B/U/J) | `*EncodingTable` |
| `.isdf` | InstructionSelectDef | Pattern-matching trees mapping MIR -> machine ops | `*InstructionSelector` |
| `.lad` | LegalizeActionDef | Legality matrix (`LEGAL`, `WIDENS`, `NARROW`, `LIBCALL`, `LOWER`) | `*LegalizerInfo` |
| `.lrd` | LegalizeRuleDef | Declarative rewrite rules for illegal MIR ops | `*LegalizeRules` |
| `.ccdf` | CallingConvDef | ABI arg/return register & stack rules (`Win64`, `SysV`, `LP64D`) | `*CallingConv` |

---

## Concrete Examples

**Legalizer action rule (`.lad`):** Tells `EzTriple` how to handle operations the CPU can't do natively (and feeds `IMirTargetTransformInfo` automatically):
```text
// Example concept from target legalizer specs
action SDIV {
  i8, i16 -> WIDENS i32;
  i32, i64 -> LEGAL;
  i128 -> LIBCALL;
}
```

**Instruction selection pattern (`.isdf`):** Maps a legalized generic MIR instruction directly to a target machine instruction:
```text
// Example concept from RISC-V ISel patterns (riscv64_patterns.isf)
pattern (IDIV GPR64:$rs1, GPR64:$rs2) -> (RV_DIV $rs1, $rs2);
pattern (DIV  GPR64:$rs1, GPR64:$rs2) -> (RV_DIVU $rs1, $rs2);
```

---

## Sub-Components

1. **Lexer & Parser (`EzDsl/Lexer/`):** Built on Lexy (`Parser/*DefLang.h`, `Ast/*DefLangAst.h`). Separating the 10 grammars means syntax errors fail cleanly with exact file/line spans instead of exploding inside generated C++.
2. **Semantic Analyzer (`EzDsl/Sema/`):** `SymbolTable` + `Scope` + ordered `SemaPasses/` (`TypePass`, `IrInstructionPass`, `TargetDescPass`, `TargetInstPass`, `InstructionSelectPass`, `LegalizeActionPass`, `LegalizeRulePass`, `CallingConvPass`, `EncodingDialect`). Catches undefined register classes, mismatched operand bit-widths, and bad encoding bitfields before a single line of C++ is written.
3. **C++ Code Generators (`EzDsl/CodeGenerators/`):** `CppSourceEmitter` + `EncodingCodegenBackend` + 10 specialized generators. Emits clean, fast-to-compile constexpr tables and switch matchers.
4. **CLI Driver (`EzDsl/Cli/`):** `EzDslCli` (`CommandLineOptions`, `Driver`, `InfoDumper`) invoked automatically by CMake custom commands in `EzMir/CMakeLists.txt` and `EzTargets/*/CMakeLists.txt`.

---

## Tests (31 CTest Targets across 4 Suites)
- `tests/EzDslLexerTestSuite` (8): `T_CallingConvDefLang`, `T_InstructionSelectDefLang`, `T_IrInstructionDefLang`, `T_LegalizeActionDefLang`, `T_LegalizeRuleDefLang`, `T_TargetDescDefLang`, `T_TargetInstDefLang`, `T_TypeDefLang`.
- `tests/EzDslSemaTestSuite` (6): `T_CallingConvDefLang`, `T_IrInstructionDefLang`, `T_LegalizeActionDefLang`, `T_TargetDescDefLang`, `T_TargetInstPass`, `T_TypeDefLang`.
- `tests/EzDslCodeGeneratorsTestSuite` (12): `T_CodeGenerator`, `T_CppCallingConvGenerator`, `T_CppEncodingTableGenerator`, `T_CppInstructionSelectorGenerator`, `T_CppLegalizerGenerator`, `T_CppLegalizeRuleGenerator`, `T_CppMirInstructionGenerator`, `T_CppMirTypeTableGenerator`, `T_CppRegisterInfoGenerator`, `T_CppSourceEmitter`, `T_CppTargetDescGenerator`, `T_CppTargetInstructionGenerator`.
- `tests/EzDslCliTestSuite` (5): `T_CommandLineParser`, `T_Driver`, `T_DriverLegalizeRules`, `T_EzMirIntegration`, `T_InfoDumper` (temp dirs isolated by PID for safe `-j` parallel runs).

```bash
ctest --test-dir build -R "DefLang|Cpp.*Generator|CppSourceEmitter|CodeGenerator|Driver|EzMirIntegration|InfoDumper|CommandLineParser" --output-on-failure
```
