# EzDsl

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzDslLexer`, `EzDslSema`, `EzDslCodeGenerators`, `EzDslCliLib`, `EzDslCli` (executable)

`EzDsl` is EzPacker's build-time declarative meta-compiler. Where LLVM TableGen funnels everything through one untyped record-expansion macro language, `EzDsl` defines **8 strongly-typed domain dialects** (plus **2 embedded sub-grammars**) parsed via `foonathan::lexy`, semantically cross-checked before code emission, and lowered through **10 specialized C++20 code generators**.

![EzDsl Meta-Compiler Matrix](../docs/assets/dsl-codegen-matrix.svg)

---

## Dialect-to-Generator Matrix (8 Dialects -> 10 C++ Generators)

Note that `.tdesc` and `.idf` each drive **two** generators because `.tdesc` embeds register-bank definitions and `.idf` embeds binary `ENCODING` blocks:

| # | `LanguageDialect` | File Ext | `EzDslCli` Flag / `GeneratorKind` | C++ Emitter Class | Generated Output |
| :-: | :--- | :--- | :--- | :--- | :--- |
| 1 | `TypeDef` | `.tyf` | *(auto)* / `TypeTable` | `CppMirTypeTableGenerator` | `MirTypeTable.{h,cpp}` |
| 2 | `IrInstDef` | `.irdf` | *(auto)* / `Instructions` | `CppMirInstructionGenerator` | `MirInstructionSetDefs.h` |
| 3 | `TargetDesc` *(embeds `RegisterDefLang`)* | `.tdesc` | `--emit-registers` / `RegisterInfo` | `CppRegisterInfoGenerator` | `<T>RegisterInfo.h` |
| 4 | `TargetDesc` | `.tdesc` | `--emit-target-desc` / `TargetDesc` | `CppTargetDescGenerator` | `<T>TargetDesc.{h,cpp}` *(auto-feeds TTI)* |
| 5 | `CallingConv` | `.ezcc`, `.ccd` | `--emit-calling-conv` / `CallingConv` | `CppCallingConvGenerator` | `<T>CallingConvDesc.{h,cpp}` |
| 6 | `TargetInstDef` | `.idf` | `--emit-target-instructions` / `TargetInstructions` | `CppTargetInstructionGenerator` | `<T>TargetInstructionTable.{h,cpp}` |
| 7 | `TargetInstDef` *(embeds `EncodingDefLang`)* | `.idf` | `--emit-target-encodings` / `TargetEncodings` | `CppEncodingTableGenerator` + target `EncodingCodegenBackend` | `<T>EncodingTable.h` |
| 8 | `LegalizeAction` | `.lad` | *(auto)* / `Legalizer` | `CppLegalizerGenerator` | `<T>LegalizerActionTable.{h,cpp}` |
| 9 | `LegalizeRule` | `.lrd` | `--emit-rules` (`--rules`) / `Rules` | `CppLegalizeRuleGenerator` | `<T>LegalizerRules.{h,cpp}` |
| 10 | `InstructionSelect` | `.isf` | `--emit-instruction-selector` / `InstructionSelector` | `CppInstructionSelectorGenerator` | `<T>InstructionSelector.{h,cpp}` |

---

## Real Verbatim DSL Snippets (from `EzTargets/RiscV64/targets/riscv64/`)

### 1. Target Instruction + Embedded Binary Encoding (`riscv64_instructions.idf`)
```text
target_inst ADD64rr(GPR64:dst OUT, GPR64:src1 IN, GPR64:src2 IN) {
    MNEMONIC("add");
    FLAGS(IsCommutative);
    ENCODING {
        form: r_type;
        opcode: [0x33];
        funct3: 0x0;
        funct7: 0x00;
        operands { dst => rd; src1 => rs1; src2 => rs2; };
    };
};
```

### 2. Legalizer Action Matrix (`riscv64_legalize.lad`) & Strength Rule (`riscv64_rules.lrd`)
```text
// riscv64_legalize.lad
type_set GPR_SCALARS = (i8, i16, i32, i64);

action SELECT {
    LEGAL(GPR_SCALARS, ptr, f32, f64);
    WIDENS(i1, i8, i16) >> i32;
};

// riscv64_rules.lrd
rule SDivPow2_64 {
    match { SDIV i64:$dst, i64:$lhs, imm(i64):$c; };
    when  { isPowTwo($c); isPositiveConst($c); };
    emit  { SAR i64:$dst, i64:$lhs, log2Pow2($c); };
};
```

### 3. Cost-Ranked Instruction Selection Pattern (`riscv64_patterns.isf`)
```text
pattern Select_ADD64ri [cost = 1] {
    match  { ADD i64:$dst, i64:$src1, imm(i64):$imm; };
    when   { isSimm12($imm); };
    select { ADDI64ri GPR64:$dst, GPR64:$src1, $imm; };
};
```

---

## Internal Architecture

1. **`EzDsl/Lexer/` (`EzDslLexer`):** `foonathan::lexy` scanner/parser grammars producing strongly-typed AST nodes annotated with `EzCore::SourceReference` byte spans.
2. **`EzDsl/Sema/` (`EzDslSema`):** Scoped `SymbolTable` and per-dialect semantic passes (`TypePass`, `IrInstructionPass`, `TargetDescPass`, `TargetInstPass`, `InstructionSelectPass`, `LegalizeActionPass`, `LegalizeRulePass`, `CallingConvPass`) plus target-registered `EncodingDialect` validators (`EzTargetsX86_64Dsl`, `EzTargetsRiscV64Dsl`).
3. **`EzDsl/CodeGenerators/` (`EzDslCodeGenerators`):** `CppSourceEmitter` and the 10 generator backends supporting paired `.h`/`.cpp`, `--header-only`, or `--source-only` CMake outputs.
4. **`EzDsl/Cli/` (`EzDslCliLib` + `EzDslCli`):** Build-time driver and `InfoDumper` (`--dump-info`, `--dump-ast`, `--dump-symbols`, `--dump-files`, `--check-only`, `--dry-run`, `--format text|json`).

---

## Tests (31 CTest Targets across 4 Suites)

- `tests/EzDslLexerTestSuite` (8 targets)
- `tests/EzDslSemaTestSuite` (6 targets)
- `tests/EzDslCodeGeneratorsTestSuite` (12 targets)
- `tests/EzDslCliTestSuite` (5 targets, PID-isolated temp directories for parallel `-j` runs)

```bash
ctest --test-dir build -R "DefLang|TargetInstPass|Cpp.*Generator|CppSourceEmitter|CodeGenerator|Driver|EzMirIntegration|InfoDumper|CommandLineParser" --output-on-failure
```
