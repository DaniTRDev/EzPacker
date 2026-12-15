# EzProtector

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzProtectorLib` (shared), `ez-protect` (CLI), `EzProtectorRuntimeProtected`

Cross-platform MIR obfuscation, virtualization, anti-tamper, and runtime protection engine. Integrates directly into `ezc` via `--ezprot-profile <light|balanced|aggressive|ultra>` or standalone via `ez-protect`.

## What it does
- **MIR Obfuscation Passes:** Non-linear Mixed Boolean-Arithmetic (MBA), hardened Control-Flow Flattening (CFF), bi-opaque predicates, Symbolic Value Propagation (SVP) anti-DSE, constant/string encryption with polymorphic keystreams.
- **Tiered Virtualization Engine:** Compiles selected MIR functions into custom VM bytecode executed by the freestanding runtime (`Fast`, `Hardened`, and `Ultra` tiered VM interpreters with nested VM calls).
- **Integrity & Anti-Tamper:** CRC32C / FNV-1a64 / SHA-256 region verification, guard networks, tamper traps, buffer wiping.
- **Platform Hardening (`runtime/win/`, `runtime/linux/`):** Windows indirect syscalls, VEH memory vault/SSE page decryption, import resolution; Linux `rlimit`/memory hardening and anti-DBI checks.
- **Self-Protection:** `EzProtectorRuntime.c` itself can be compiled by `ezc --ezprot-profile light` (`EzProtectorRuntimeProtected` target).

## Quick Usage
```bash
# Compile & protect C code with the light profile
ezc --hosted -O2 --ezprot-profile light app.c -o app_protected.obj
```

## Tests
- `tests/EzProtectorTestSuite` (10 GoogleTest binaries):
  `T_ProtectionCore`, `T_ProtectionPipeline`, `T_MirObfuscation`, `T_NonLinearMbaAndObf`, `T_VmBytecodeEngine`, `T_TieredVmAndCia`, `T_IntegrityAndVirtualizer`, `T_ProtectorRuntime`, `T_PlatformBackends`, `T_MemoryAndAntiHook`.
- `SqliteAmalgamation_EzProtector`: Compiles the entire 250k+ LOC SQLite 3.54 amalgamation (`sqlite3.c`) with `ezc --hosted -O2 --ezprot-profile light`, links with GCC, and runs 10,000 SQLite verification iterations (~37–38 s).

```bash
ctest --test-dir build -R "T_(Protection|MirObfuscation|NonLinearMba|VmBytecode|TieredVm|IntegrityAndVirtualizer|ProtectorRuntime|PlatformBackends|MemoryAndAntiHook)|SqliteAmalgamation_EzProtector" --output-on-failure
```
