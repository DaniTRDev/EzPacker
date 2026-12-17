# EzProtector

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzProtectorLib` (shared), `ez-protect` (CLI), `EzProtectorRuntimeProtected`

`EzProtector` is EzPacker's IR-level obfuscation, tiered bytecode virtualization, anti-tamper, and OS runtime hardening engine. Run it directly inside `ezc` with `--ezprot-profile <none|light|balanced|maximum>` or standalone via `ez-protect`.

---

## The Approach

Post-link binary packers are messy: they break DWARF/SEH unwind tables, trip AV heuristics, and have to be rewritten for every CPU and OS. Doing protection **inside `EzMir` before backend lowering** gives us full SSA/CFG/type info, keeps register allocation and unwind tables valid, works across targets, and is deterministic (driven by a seeded `DeterministicRng`). We even compile the 250k+ LOC `sqlite3.c` amalgamation under `--ezprot-profile light` and run 10,000 SQL queries on it in CI!

```mermaid
flowchart TD
    MIR["EzMir Module"] --> Plan["1. ObfuscationPlannerPass + HotLoopExclusionPass (keep hot inner loops fast)"]
    Plan --> Obf["2. MIR Obfuscation: MBA (linear/non-linear), CFF, BiOpaque, SVP Anti-DSE, Const/Str Encrypt"]
    Obf --> VM{"Virtualization enabled?"}
    VM -->|yes| VPlan["3. VirtualizationPlannerPass -> VmBytecodeEngine (Fast / Hardened / Ultra VM)"]
    VM -->|no| Int["4. IntegrityEngine (CRC32C / FNV-1a64 / SHA-256 guard networks) + SectionEncryption"]
    VPlan --> Int
    Int --> BE["EzTriple + EzTargets (Late AntiDisassemblyPass + Platform Hardening Hooks)"]
    BE --> RT["Link with EzProtectorRuntime (Win32 indirect syscalls/VEH or Linux anti-DBI)"]
```

---

## Preset Matrix (`ProtectionPolicy::fromPreset`)

Exact settings from `EzProtector/src/Core/ProtectionPolicy.cpp`:

| Feature / Knob | `none` | `light` | `balanced` | `maximum` (`max`) |
| :--- | :---: | :---: | :---: | :---: |
| **MBA Substitution (depth)** | Off | On (`depth=1`, non-linear) | On (`depth=2`, non-linear) | On (`depth=3`, non-linear, capped at 64 rewrites on small funcs) |
| **Instruction Mutation** | Off | 20% | 35% | 50% |
| **Const / String Encryption** | Off | Const only | Const + String | Const + String |
| **Control-Flow Flattening (CFF)** | Off | Off | 50% | 85% |
| **Opaque / Bi-Opaque Predicates** | Off | Off | On | On |
| **SVP Anti-DSE & Anti-Disasm** | Off | Off | Off | On (`svpLoopCount=3` + Anti-Disasm) |
| **Bytecode Virtualization** | Off | Off | `Fast` (Register VM, max 8 funcs) | `Ultra` (Hybrid VM, handler mutation, max 64 funcs) |
| **Integrity Guards** | Off | CRC32C `.text` (10% density) | CRC32C `.text`+`.rodata` (25%, guard net, `Trap`) | CRC32C `.text`+`.rodata` (`SilentCorrupt`) |
| **Memory & Import Hardening** | Off | Off | `StaticWxAcg`, prologue scan, indirect syscalls | + image remap, dead-func traps, IAT elimination, in-VM API dispatch |
| **Anti-Debug / Anti-DBI** | Off | Off | On (enterprise tolerance) | On |

> **Why the 64-rewrite cap on `mbaDepth=3`?** At depth 3, every MBA expansion produces new arithmetic ops that can expand again exponentially. On small functions this used to blow up compile time past 60s. Capping `MbaSubstitutionPass` at 64 rewrites keeps `maximum` heavily obfuscated while compiling in ~2.5s.

---

## Concrete Example: Linear MBA Rewrite
Before (`EzMir`):
```mir
%r = ADD i64 %x, %y
```
After `MbaSubstitutionPass` (`x + y == (x ^ y) + 2*(x & y)`, plus randomized linear/non-linear identities):
```mir
%t0 = XOR i64 %x, %y
%t1 = AND i64 %x, %y
%t2 = SHL i64 %t1, 1
%r  = ADD i64 %t0, %t2
```
Semantically identical for every 64-bit input, but breaks simple pattern-matching decompilers and feeds into non-linear polynomial MBA at higher depths.

---

## Sub-Components
1. **Policy & Pipeline (`Core/`, `Pipeline/`):** `ProtectionPolicy`, `DeterministicRng`, `ProtectionPipeline`, `ProtectionTelemetry`.
2. **MIR Obfuscation (`Mir/`):** `HotLoopExclusionPass`, `MbaSubstitutionPass` + `NonLinearMbaEngine`, `ControlFlowFlatteningPass`, `BiOpaquePredicatePass`, `SvpAntiDsePass`, `ConstantEncryptionPass`, `StringEncryptionPass`, `InstructionMutationPass`.
3. **Tiered Virtualizer (`Virtualizer/`):** `VirtualizationPlannerPass`, `VmBytecodeEngine`, `VmOpcodeTable` (per-build randomized opcodes, nested VM calls, `Fast`/`Hardened`/`Ultra` tiers).
4. **Integrity & Platform Hardening (`Integrity/`, `Target/`, `runtime/`):** `IntegrityEngine`, `SectionEncryptionPass`, `AntiDisassemblyPass`, freestanding C+ASM runtime (`EzProtectorRuntime.c`, `EzProtGuardNetwork.c`, `EzProtEnvAttest.c`, `EzProtTamperResponse.c`), Windows indirect syscalls / VEH memory vault / PEB import resolver (`runtime/win/`), and Linux ELF import / anti-DBI hardening (`runtime/linux/`). `EzProtectorRuntime.c` even self-protects under `--ezprot-profile light` (`EzProtectorRuntimeProtected`).

---

## Quick Usage & Tests
```bash
# Compile & protect with the balanced preset
ezc --hosted -O2 --ezprot-profile balanced app.c -o app_protected.obj

# Run all 10 unit suites + 4-profile E2E matrix + SQLite protected build
ctest --test-dir build -L EzProtector --output-on-failure
ctest --test-dir build -R "T_(Protection|MirObfuscation|NonLinearMba|VmBytecode|TieredVm|IntegrityAndVirtualizer|ProtectorRuntime|PlatformBackends|MemoryAndAntiHook)|SqliteAmalgamation_EzProtector" --output-on-failure
```
