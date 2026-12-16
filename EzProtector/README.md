# EzProtector

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzProtectorLib` (shared), `ez-protect` (CLI), `EzProtectorRuntimeProtected`

Cross-platform MIR obfuscation, tiered bytecode virtualization, anti-tamper, and runtime hardening engine. Integrates directly into `ezc` via `--ezprot-profile <none|light|balanced|maximum>` or standalone via `ez-protect`.

## Problem It Solves
Post-link binary packers break debug/unwind tables, trigger fragile heuristic false positives, and only protect one architecture/OS. Operating inside `EzMir` before backend lowering lets `EzProtector` apply mathematically sound obfuscation, selective function virtualization, and integrity networks cleanly across targets while preserving compiler correctness (verified on 250k+ LOC `sqlite3.c`).

## Sub-Components

### 1. Core Policy, Determinism & Pipeline (`Core/`, `Pipeline/`)
- **Problem:** Obfuscation must be reproducible for debugging/CI, configurable by security-vs-performance budget, and composable without corrupting IR invariants.
- **How it works:**
  - `ProtectionPolicy` & `ProtectionContext`: Maps profile presets (`none`, `light`, `balanced`, `maximum`, `custom`) to per-pass budgets, VM tiers (`Fast`, `Hardened`, `Ultra`), seed values, and exclusion rules.
  - `DeterministicRng`: Seeded PRNG ensuring identical inputs + seed produce identical protected binaries.
  - `ProtectionPipeline` / `ProtectionPassRegistry` / `IProtectionPass` / `ProtectionPhase`: Orchestrates ordered protection phases and records metrics in `ProtectionTelemetry` + `ProtectionDebugInfo`.

### 2. MIR Obfuscation Passes (`Mir/`)
- **`ObfuscationPlannerPass` & `HotLoopExclusionPass`**: Profiles loop nests and marks hot inner loops to avoid catastrophic runtime slowdowns while still protecting surrounding logic.
- **`MbaSubstitutionPass` & `NonLinearMbaEngine`**: Replaces linear arithmetic/bitwise ops (`x + y`, `x ^ y`, `x - y`) with algebraically equivalent linear and polynomial non-linear Mixed Boolean-Arithmetic identities that defeat SMT/deobfuscator simplification.
- **`ControlFlowFlatteningPass`**: Converts structured basic-block graphs into a dispatcher switch loop with encrypted state transitions, hiding original CFG structure.
- **`BiOpaquePredicatePass`**: Injects number-theoretic opaque predicates (always-true/always-false under invariants) and bogus branches to confuse static disassemblers.
- **`SvpAntiDsePass`**: Symbolic Value Propagation anti-DSE (Dynamic Symbolic Execution) transforms that cause path/constraint explosion in symbolic solvers.
- **`ConstantEncryptionPass`, `StringEncryptionPass`, `InstructionMutationPass`**: Encrypts numeric immediates and global strings with polymorphic keystreams decrypted lazily at runtime, and mutates equivalent instruction sequences.

### 3. Tiered Virtualization Engine (`Virtualizer/`)
- **Problem:** High-value functions need stronger reverse-engineering resistance than native-code obfuscation alone, but running a full ultra-hardened VM on every function is too slow.
- **How it works:**
  - `VirtualizationPlannerPass`: Selects target functions and assigns a VM tier (`Fast`, `Hardened`, or `Ultra`) based on policy.
  - `VmBytecodeEngine` & `VmOpcodeTable`: Compiles selected `MirFunction`s into randomized, polymorphic VM bytecode streams with per-build shuffled opcodes and nested VM-call support, replacing the native body with a stub calling the runtime VM interpreter.

### 4. Integrity & Section Encryption (`Integrity/`)
- **Problem:** Attackers patch conditional jumps or dump decrypted code pages in memory.
- **How it works:**
  - `IntegrityEngine`: Generates CRC32C / FNV-1a64 / SHA-256 verification descriptors and overlapping guard networks that cross-check code regions at runtime.
  - `SectionEncryptionPass`: Encrypts designated code/data sections at build time for on-demand runtime decryption.

### 5. Target & Platform Hardening (`Target/`, `runtime/`)
- **Problem:** Reverse engineers attach debuggers, hook API imports, or run binaries under DBI frameworks (`Frida`/`Pin`/`DynamoRIO`).
- **How it works:**
  - `AntiDisassemblyPass` & `ITargetSecurityHooks`: Injects target-aware anti-disassembly sequences during late lowering.
  - `IPlatformBackend` (`WindowsPlatformBackend`, `LinuxPlatformBackend`, `PlatformBackendFactory`): Emits OS-specific metadata and runtime hooks.
  - Freestanding C + Assembly Runtime (`runtime/`): `EzProtectorRuntime.c`, `EzProtGuardNetwork.c`, `EzProtEnvAttest.c`, `EzProtTamperResponse.c` (tamper traps + buffer wiping), plus OS modules:
    - **Windows (`runtime/win/`):** Indirect syscalls (`EzProtWinSyscall.c` + `EzProtWinThunks.S`/`.asm`), VEH memory vault & SSE page decryption (`EzProtWinMemory.c`), custom PEB/export import resolution (`EzProtWinImports.c`), and integrity checks (`EzProtWinIntegrity.c`).
    - **Linux (`runtime/linux/`):** Custom ELF import resolution, `rlimit`/memory hardening, anti-DBI checks, and assembly thunks (`EzProtLinuxThunks.S`).
  - **Self-Protection:** `EzProtectorRuntime.c` itself builds under `ezc --ezprot-profile light` (`EzProtectorRuntimeProtected`).

## Quick Usage
```bash
# Compile & protect C code with the light profile
ezc --hosted -O2 --ezprot-profile light app.c -o app_protected.obj
```

## Tests
- `tests/EzProtectorTestSuite` (10 GoogleTest binaries):
  `T_ProtectionCore`, `T_ProtectionPipeline`, `T_MirObfuscation`, `T_NonLinearMbaAndObf`, `T_VmBytecodeEngine`, `T_TieredVmAndCia`, `T_IntegrityAndVirtualizer`, `T_ProtectorRuntime`, `T_PlatformBackends`, `T_MemoryAndAntiHook`.
- `EzCompilerEndToEnd_EzProtector_Profile_{none,light,balanced,maximum}`: Compiles, links, and executes `test_protector_matrix.c` across all 4 presets, verifying identical deterministic output (`-L EzProtector`).
- `SqliteAmalgamation_EzProtector`: Compiles the entire 250k+ LOC SQLite 3.54 amalgamation (`sqlite3.c`) with `ezc --hosted -O2 --ezprot-profile light`, links with GCC, and runs 10,000 SQLite verification iterations (~37–47 s).

```bash
ctest --test-dir build -R "T_(Protection|MirObfuscation|NonLinearMba|VmBytecode|TieredVm|IntegrityAndVirtualizer|ProtectorRuntime|PlatformBackends|MemoryAndAntiHook)|SqliteAmalgamation_EzProtector" --output-on-failure
```
