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
        MirPass["Mir/\nObfuscationPlannerPass, MbaSubstitutionPass,\nConstantEncryptionPass"]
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

- **Freestanding C11 Static Runtime (`EzProtectorRuntime`)**: Portable, zero-libc static library (`libEzProtectorRuntime.a` / `EzProtectorRuntime.lib`, and self-protected `libEzProtectorRuntime_protected.a` / `EzProtectorRuntime_protected.lib`) ([EzProtectorRuntime.h](file:///E:/Repos/EzPacker/EzProtector/runtime/EzProtectorRuntime.h), [EzProtectorRuntime.c](file:///E:/Repos/EzPacker/EzProtector/runtime/EzProtectorRuntime.c)) providing `__ezprot_vm_execute`, `__ezprot_crc32c`, `__ezprot_fnv1a64`, `__ezprot_verify_region`, `__ezprot_apply_keystream`, `__ezprot_decrypt_string`, `__ezprot_wipe_buffer`, and `__ezprot_tamper_trap`. Embedded as a static library via `ez-ld --ezprot`.

## 4. Building & Testing

```bash
# Build EzProtectorLib and ez-protect
cmake --build <build-dir> --target EzProtector -j8

# Run EzProtector GTest suite
ctest --test-dir <build-dir> -R "T_ProtectionCore|T_PlatformBackends|T_ProtectionPipeline|T_IntegrityAndVirtualizer|T_MirObfuscation|T_VmBytecodeEngine" --output-on-failure
```
