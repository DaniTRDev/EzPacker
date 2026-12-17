# EzProtector

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzProtectorLib` (shared), `ez-protect` (inspector CLI), `EzProtectorRuntime` (static), `EzProtectorPlatformSupport` (static), `EzProtectorRuntimeProtected`

`EzProtector` is EzPacker's deterministic IR-level obfuscation, tiered bytecode virtualization, integrity-guard, and OS runtime-hardening engine.

![EzProtector Architecture](../docs/assets/ezprotector-architecture.svg)

---

## Why Pre-Legalization IR Protection Beats Post-Link Binary Packing

Post-link binary packers rewrite already-linked machine bytes, frequently breaking Win64 SEH `.pdata`/`.xdata` or DWARF `.eh_frame` unwind metadata and requiring brittle per-OS PE/ELF binary surgery. `EzProtector` hooks directly into `EzCompiler::CompilationPipeline` **between Stage 1 (Middle-End SSA) and Stage 2 (Backend Legalization)**:
- Obfuscated expressions, flattened CFGs, and VM-invocation stubs pass normally through `EzTriple`'s legalizer, ABI lowerer, Chaitin-Briggs register allocator, and frame lowerer — preserving valid calling conventions and stack-unwind records across targets.
- Driven by `DeterministicRng` (default seed `0xE2707EC7`), identical inputs and seeds produce deterministic protected code.
- Scales to real-world codebases: CI compiles and executes 10,000 SQL queries on the 250k+ LOC **SQLite 3.54 amalgamation (`sqlite3.c`)** under `--ezprot-profile light -O2`.

---

## The 13 Kahn-Scheduled Protection Passes

`ProtectionPipeline` topologically schedules registered `IProtectionPass` instances by `(ProtectionPhase, registrationOrder)`:

| Phase | Pass ID | Class | Role |
| :--- | :--- | :--- | :--- |
| `PostSsaMir` | `mir.hot_loop_analyzer` | `HotLoopExclusionPass` | Identifies hot inner loops so heavy obfuscation skips latency-critical kernels. |
| `PostSsaMir` | `mir.obfuscation.planner` | `ObfuscationPlannerPass` | Assigns per-function transformation budgets from `ProtectionPolicy`. |
| `PostSsaMir` | `mir.string_encrypt` | `StringEncryptionPass` | Encrypts string literals in `.rodata` and injects polymorphic runtime decryptors. |
| `PostSsaMir` | `mir.const_encrypt` | `ConstantEncryptionPass` | Masks scalar immediates through runtime-derived state transformations. |
| `PostSsaMir` | `mir.mba` | `MbaSubstitutionPass` + `NonLinearMbaEngine` | Expands ALU/bitwise ops into linear & non-linear Mixed Boolean-Arithmetic identities (capped at 64 rewrites/fn at depth 3). |
| `PostSsaMir` | `mir.opaque` | `BiOpaquePredicatePass` | Injects number-theoretic opaque and bi-opaque branch predicates. |
| `PostSsaMir` | `mir.svp` | `SvpAntiDsePass` | Self-verifying opaque loops resisting symbolic/dynamic dead-store elimination. |
| `PostSsaMir` | `mir.cff` | `ControlFlowFlatteningPass` | Flattens basic blocks into a state-machine switch dispatcher. |
| `PostSsaMir` | `mir.inst_mutate` | `InstructionMutationPass` | Substitutes instructions with semantically equivalent ALU sequences. |
| `PreLoweringMir` | `virtualizer.planner` | `VirtualizationPlannerPass` + `VmBytecodeEngine` | Compiles eligible integer/void functions (`<= 8` int args, non-`main`, no symbol relocs) into encrypted VM bytecode (`VmOpcodeTable` 256-entry randomized bijection + rolling keystream) and replaces the MIR body with `__ezprot_vm_invoke`. |
| `PostEmitSection` | `section.anti_disasm`, `integrity.manifest`, `section.encrypt` | `AntiDisassemblyPass`, `IntegrityEngine`, `SectionEncryptionPass` | Post-emit section transforms (`executeOnSections` API). |

---

## Preset Matrix (`ProtectionPolicy::fromPreset`)

| Policy Field | `none` | `light` | `balanced` | `maximum` |
| :--- | :---: | :---: | :---: | :---: |
| **MBA Substitution** | Off | Depth `1` (non-linear) | Depth `2` (non-linear) | Depth `3` (non-linear, 64-cap) |
| **Instruction Mutation** | Off | `20%` | `35%` | `50%` |
| **Constant / String Encryption** | Off | Constant only | Constant + String | Constant + String |
| **Control-Flow Flattening (CFF)** | Off | Off | `50%` | `85%` |
| **Opaque & Bi-Opaque Predicates** | Off | Off | On | On |
| **SVP Anti-DSE & Anti-Disasm** | Off | Off | Off | On (`svpLoopCount = 3`) |
| **Bytecode Virtualizer** | Off | Off | `Fast` (32-bit Reg VM, max 8 fns) | `Ultra` (256-bit `VmValue` Hybrid VM + handler mutation, max 64 fns) |
| **Integrity & Guard Network** | Off | CRC32C `.text` (`10%`) | CRC32C `.text`+`.rodata` (`25%`, `Trap`) | Entangled guards (`75%`, `SilentCorrupt`) |
| **Memory, Imports & Anti-Debug** | Off | Off | `StaticWxAcg`, prologue scan, indirect syscalls, anti-DBI | + image remap, IAT elimination, in-VM API dispatch, VEH/single-step |

---

## Concrete MIR Example: MBA Rewrite

Input SSA `EzMir`:
```mir
%r = ADD i64 %x, %y;
```
After `MbaSubstitutionPass` (applying $x + y = (x \oplus y) + 2(x \land y)$ before recursive/non-linear mixing):
```mir
%t0 = XOR i64 %x, %y;
%t1 = AND i64 %x, %y;
%one = MOV i64 1;
%t2 = SHL i64 %t1, %one;
%r  = ADD i64 %t0, %t2;
```

---

## Two Ways to Interact with `EzProtector`

### 1. Compile & Link a Self-Protected Executable (`ezc --ezprot-profile`)
Passing `--ezprot-profile` to `ezc` runs `ProtectionPipeline` on your module, compiles all 5 C runtime sources (`EzProtectorRuntime.c`, `EzProtEnvAttest.c`, `EzProtGuardNetwork.c`, `EzProtTamperResponse.c`, `EzProtTelemetry.c`) under the **same** protection profile via `ProtectorRuntimeBuilder`, appends `EzProtectorPlatformSupport`, and invokes `ez-ld` to output a **linked executable**:

```bash
ezc --hosted -O2 --ezprot-profile balanced app.c -o app_protected.exe
```

### 2. Inspect Policies, Platform Probes & Topological Schedules (`ez-protect`)
`ez-protect` is a standalone inspection and planning CLI (it does not compile source files):

```bash
ez-protect --list-passes
ez-protect --describe-platform --target x86_64-pc-windows-msvc
ez-protect --profile maximum --seed 12345 --target x86_64-unknown-linux-gnu --plan
```

---

## Tests (`tests/EzProtectorTestSuite/` & E2E)

10 unit test suites + 4-profile E2E matrix + `SqliteAmalgamation_EzProtector`:

```bash
ctest --test-dir build -L EzProtector --output-on-failure
ctest --test-dir build -R "T_(Protection|MirObfuscation|NonLinearMba|VmBytecode|TieredVm|IntegrityAndVirtualizer|ProtectorRuntime|PlatformBackends|MemoryAndAntiHook)|SqliteAmalgamation_EzProtector" --output-on-failure
```
