# EzProtector: Target-Agnostic Security & Protection Engine

`EzProtector` is EzPacker's modular, cross-platform binary and IR security engine. It provides a target-agnostic protection pipeline capable of obfuscating SSA MIR, planning polymorphic VM virtualization, generating section integrity manifests, and coordinating OS-specific runtime defenses for both **Windows (PE/COFF)** and **Linux (ELF64)** targets.

---

## 1. Architecture & Dependency Layering

`EzProtectorLib` sits cleanly above `EzCore`, `EzMir`, and `EzCodeEmitter`, with **zero dependencies on `EzCompiler` or `EzTargets`**. This keeps the dependency DAG acyclic so both `ezc` and the standalone `ez-protect` CLI can consume it, and allows cross-targeting Windows and Linux binaries from either host OS.

```mermaid
flowchart TD
    EzMir["EzMir\n(SSA MIR, MirBuilderContext, MirFunction)"] --> EzProtector
    EzCodeEmitter["EzCodeEmitter\n(CodeSection, Elf64Writer, CoffWriter)"] --> EzProtector

    subgraph EzProtector["EzProtectorLib (Target-Agnostic Protection Engine)"]
        Core["Core/\nDeterministicRng, ProtectionPolicy,\nProtectionContext, ProtectionTelemetry"]
        Target["Target/\nTargetPlatformSpec, IPlatformBackend,\nWindowsPlatformBackend, LinuxPlatformBackend"]
        Pipeline["Pipeline/\nProtectionPhase, IProtectionPass,\nProtectionPassRegistry, ProtectionPipeline"]
        Integrity["Integrity/\nIntegrityEngine (CRC32C, FNV-1a-64),\nIntegrityManifestPass, SectionEncryptionPass"]
        Virt["Virtualizer/\nVmOpcodeTable, VmBytecodeEngine,\nVirtualizationPlannerPass"]
        MirPass["Mir/\nHotLoopExclusionPass, ObfuscationPlannerPass,\nNonLinearMbaEngine, MbaSubstitutionPass,\nConstantEncryptionPass, StringEncryptionPass,\nBiOpaquePredicatePass, SvpAntiDsePass,\nControlFlowFlatteningPass, InstructionMutationPass"]
        TargetPass["Target/\nAntiDisassemblyPass (CET-safe)"]
    end

    EzProtector --> CLI["ez-protect (CLI Driver)"]
    EzProtector --> Tests["EzProtectorTestSuite (GTest)"]
```

### Three-Layer Target-Agnostic Separation
1. **IR Layer (`PreSsaMir`, `PostSsaMir`, `PreLoweringMir`)**: Operates on `MirBuilderContext` and `MirFunction` before `EzTriple` lowering, making obfuscation and virtualization automatically portable across `x86_64` and `riscv64`.
2. **Section Layer (`PostEmitSection`)**: Operates on finalized `CodeSection` buffers (`.text`, `.rodata`/`.rdata`) to compute integrity digests and prepare encrypted/packed vaults (`.ezprot`).
3. **OS Backend Layer (`IPlatformBackend`)**: Encapsulates loader conventions (`VirtualProtect` vs `mprotect`, `.CRT$XCU` vs `.init_array`) and OS-specific anti-debug probes without `#ifdef` host lock-in.

---

## 2. Cutting-Edge Protection Feature Architecture

1. **Mixed Boolean-Arithmetic (MBA) & Algebraic Obfuscation (`MbaSubstitutionPass`)**: Replaces linear arithmetic/bitwise MIR operations (`ADD`, `SUB`, `XOR`, `AND`, `OR`) with semantically equivalent, configurable-depth (`mbaDepth`) nonlinear identities driven by `DeterministicRng::deriveSubRng(fnName)`.
2. **Control-Flow Flattening (CFF) & Contextual Opaque Predicates**: Transforms structured CFGs into state-machine dispatchers keyed by encrypted state variables, guarded by data-dependent opaque predicates.
3. **Constant & String Encryption (`ConstantEncryptionPass`)**: Splits immediate integer `MOV` constants into masked/encoded runtime expressions (`c ^ k` / `c - k`) to hide magic constants from static analysis.
4. **Target-Agnostic Polymorphic Code Virtualizer (`VmOpcodeTable` + `VmBytecodeCompiler` + `VmInterpreter`)**:
   - Generates a per-build bijective 8-bit opcode permutation over `VmCanonicalOp` (`PushImm`, `LoadLocal`, `StoreLocal`, `Add`, `Sub`, `Xor`, `And`, `Or`, `Not`, `Shl`, `Cmp`, `Jump`, `JumpIfZero`, `CallNative`, `CheckIntegrity`, `Ret`, `Trap`) plus a 64-bit rolling key seed.
   - Compiles straight-line integer MIR (including MBA-obfuscated and constant-encrypted MIR) into whitened, CRC32C-sealed bytecode executed by the portable `VmInterpreter`.
5. **Self-Checksumming & Integrity Manifests (`IntegrityEngine` + `IntegrityManifestPass`)**:
   - Classifies `CodeSection`s strictly via `SectionType` and `SectionFlags` (zero section-name string matching).
   - Computes Castagnoli **CRC32C** (`0x82F63B78`) and **FNV-1a-64** (`0x100000001b3`) digests and verifies them via `IntegrityEngine::verifyManifest`.
6. **Cross-Platform Anti-Debug, Anti-Dump & Runtime Protection Matrix**:

| Capability | Windows (`WindowsPlatformBackend`) | Linux (`LinuxPlatformBackend`) |
| :--- | :--- | :--- |
| **Binary Format** | PE/COFF (`.text`, `.rdata`) | ELF64 (`.text`, `.rodata`) |
| **Memory Protection API** | `VirtualProtect` | `mprotect` |
| **Early Init Hook** | `.CRT$XCU` | `.init_array` |
| **Protected Vault Section** | `.ezprot` | `.ezprot` |
| **Anti-Debug Probes** | `win.peb.being_debugged`, `win.peb.nt_global_flag`, `win.nt.debug_port`, `win.hw_breakpoints`, `win.timing.rdtsc` | `linux.proc.tracer_pid`, `linux.syscall.ptrace_traceme`, `linux.env.ld_preload`, `linux.auxv.at_secure`, `linux.timing.monotonic` |

7. **Code Section Packing / Stream Encryption (`SectionEncryptionPass`)**: Classifies sections via `SectionType`/`SectionFlags` and encrypts finalized code/rodata sections in-place with a deterministic XOR keystream (`applyKeystream`), ready for `.CRT$XCU` (Windows) or `.init_array` (Linux) runtime unpacking via `VirtualProtect` / `mprotect`.

---

## 3. CLI Usage (`ez-protect`)

```bash
# List all registered protection passes and their pipeline phases
ez-protect --list-passes

# Inspect Windows or Linux platform capabilities from either host OS
ez-protect --describe-platform --target x86_64-pc-windows-msvc
ez-protect --describe-platform --target x86_64-unknown-linux-gnu

# Validate a policy preset and print the topologically sorted execution plan
ez-protect --plan --profile maximum --seed 123456
```

---

- **Cross-Platform Static & OS Runtime (`EzProtectorRuntime`)**:
  - **Freestanding Core (`EzProtectorRuntime.h/.c`)**: Portable C11 library (`libEzProtectorRuntime.a` / `EzProtectorRuntime.lib` and self-protected `libEzProtectorRuntime_protected.a`) providing `__ezprot_vm_execute_fast` (32-bit register bytecode), `__ezprot_vm_execute_hardened` (with `EZPROT_OP_CHECK_INTEGRITY` code-entangled folding, `EZPROT_OP_CALL_NATIVE`, `EZPROT_OP_VM_NESTED_CALL`), `__ezprot_crc32c`, `__ezprot_fnv1a64`, `__ezprot_sha256`, `__ezprot_decrypt_string_poly`, `__ezprot_wipe_buffer`, and `__ezprot_tamper_trap`.
  - **SDK & Platform Abstraction (`EzProtectorSdk.h`, `EzProtectorPlatform.h`)**: 16-variant polymorphic pointer/state encryption (`__ezprot_obf_store` / `__ezprot_obf_load`), `EZPROT_DECRYPT_ON_EXECUTE_BEGIN/END`, `EzProtAttestationReport` telemetry hooks, and injectable `EzProtPlatformOps` vtable for deterministic CI testing.
  - **Windows OS Runtime (`runtime/win/`)**: `EzProtWinThunks.S` (GAS) / `EzProtWinThunks.asm` (MASM) CET-safe indirect syscall trampoline (`jmp r11` to `ntdll` `syscall; ret` gadget), `ProcessInstrumentationCallback` thunk (`jmp r10`), and register-wipe hard abort; `EzProtWinSyscall.c` (`ntdll`/`win32u` catalog & 4-verdict classifier); `EzProtWinImports.c` (`PEB.Ldr` FNV-64 resolver & 7-pattern prologue scanner); `EzProtWinMemory.c` (opt-in VEH SSE2 `_mm_sub_epi8` page crypto, `QueryWorkingSetEx` zero-resident traps, `PEB` entropy key); `EzProtWinIntegrity.c` (`RtlVirtualUnwind` stack audit & `0x23FF` spoofing gadget detection).
  - **Linux OS Runtime (`runtime/linux/`)**: `EzProtLinuxThunks.S` (register-wipe hard abort), `EzProtLinuxImports.c` (7-pattern prologue scanner & `LD_PRELOAD` audit), `EzProtLinuxMemory.c` (`prctl(PR_SET_DUMPABLE, 0)`, `RLIMIT_CORE=0`, `mincore()` zero-resident traps, `getauxval(AT_RANDOM)` entropy key), `EzProtLinuxIntegrity.c` (`/proc/self/status` `TracerPid` & spoofing gadget detection).
  - **Cross-Platform Integrity & Attestation**: `EzProtGuardNetwork.c` (interlocking guards, opt-in repairing guards, C++ vtable CRC, 4 KB sliding-window PE/ELF normalizer), `EzProtTamperResponse.c` (covert split-encoded taint state), `EzProtTelemetry.c`, and `EzProtEnvAttest.c` (enterprise-tolerant weighted risk scoring).

## 4. Protected SQLite 3.54.1 Amalgamation Verification

`ezc --hosted -O1 --ezprot-profile light` was verified against the full **SQLite 3.54.1** amalgamation (`sqlite3.c`, ~250k lines), linked against `EzProtectorRuntime` (`libEzProtectorRuntime.a`), and executed via both `tests/SqliteTestHarness/sqlite_harness_driver.c` and `build/sqlite/sqlite_rt_bench.c`:
- **`sqlite_harness_prot_light`:** `[PASS] SQLite 3.54.1 (3054001, kw=147) | iters=100000 | sink=200000 | time=69.20 ms` (exit code 0)
- **`rt_bench_ezc_prot_light`:** `SQLite 3.54.1 (3054001, kw=147) | iters=200000 | sink=400000 | time=116.26 ms` (`sqlite3_ezc_prot_light.o` = 2.2 MB, executable = 1.9 MB)

## 5. Building & Testing

```bash
# Build EzProtectorLib, ez-protect, and EzProtectorRuntime
cmake --build <build-dir> --target EzProtector EzProtectorRuntime -j8

# Run all 10 EzProtector GTest suites
ctest --test-dir <build-dir> -R "T_Prot|T_Platform|T_Integrity|T_MirObf|T_VmBytecode|T_TieredVm|T_NonLinearMba|T_MemoryAndAntiHook" --output-on-failure
```
