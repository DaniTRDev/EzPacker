Implement the entire architecture described. Follow this exact workflow and set of engineering constraints:

### 1. Multi-Agent Architecture & Design Phase
- Spawn and coordinate specialized sub-agents (e.g., *VM & Compiler Obfuscation Architect*, *OS Internals & Memory Hardening Engineer*, *Runtime Integrity & Anti-Hooking Specialist*, and *Cross-Platform QA & Build Engineer*) to debate trade-offs, resolve platform conflicts, and design the complete system architecture before writing production code.
- Produce a clear implementation plan and module breakdown once the agents reach consensus, then proceed directly with the implementation.

### 2. Core Engineering & Cross-Platform Constraints
- **Platform Abstraction (Windows & Linux):** Strictly decouple platform-agnostic core logic (e.g., IR transformations, MBA/CFF passes, VM bytecode generation, cryptographic primitives, hash resolution logic) from OS-specific backends (PE vs. ELF parsing, VEH/SEH vs. POSIX signals, `Nt*` APIs vs. `prctl`/`mmap`).
- **Embedded Runtime Library:** Any runtime stubs, VM interpreters, VEH/signal handlers, or integrity guards that must be injected or linked into the protected target binary must be built using the project's dedicated runtime library rather than ad-hoc inline blobs.
- **Exceptions & Debug Info Compatibility:** Preserve native exception handling (Windows x64 `.pdata` / `UNWIND_INFO` / SEH and Linux `.eh_frame` / DWARF unwinding) and debug symbol/metadata compatibility across all transformation, flattening, and virtualization passes so protected binaries do not break legitimate stack unwinding or crash diagnostics.
- **Hardware & OS Security Compliance:** Strictly honor the non-functional constraints in `@ProtectorPlan.md` (no ROP/shadow-stack violations under CET, W^X / ACG compatibility for default profiles, indirect syscalls instead of raw private-memory syscalls).

### 3. Testing & Verification
- Write comprehensive unit, integration, and adversarial tests covering both **Windows** and **Linux**.
- Verify that protected test binaries execute properly, preserve exception propagation (`try/catch`, SEH, signals), pass integrity checks, and accurately detect simulated tampering/hooking without false positives.

### 4. Git Workflow
- Create a dedicated feature branch for this implementation.
- Make clean, atomic commits with descriptive messages after completing each discrete milestone or step.
- Once all tests pass on both platforms, open a Pull Request summarizing the architecture, design decisions, and test coverage.

### 5. Requisites
Here's the complete list of requisites that need to be added:

## 1. Virtualization Architecture (Tiered VM Profiles)

* **REQ-VM-01 (Tiered VM Profiles):** Implement at least two configurable virtual machine profiles based on criticality and execution cost:

  * **Fast Profile (Low Overhead):** Lightweight direct-threaded engine (reference: FALCON TINY / baseline XuanJia) for moderately frequent logic (*warm logic*), avoiding 1% and 0.1% low frametime spikes.

  * **Hardened Profile:** Semantically complex or nested VMs strictly restricted to licensing, cryptography, and core proprietary routines.

* **REQ-VM-02 (Global Virtualization Exclusion):** Prohibit blanket virtualization over performance-critical loops through profiling analysis or explicit compiler pipeline annotations.

* **REQ-VM-03 (Resistance to CIA Attacks):** Avoid fixed, deterministic per-build native-to-virtual mappings to prevent adversaries with access to the virtualizer from extracting equivalence rules via probe binaries (*Chosen-Instruction Attacks*).

* **REQ-VM-04 (Pre-Virtualization Chaining):** Support a combined mode ("Ultra" style) that executes static obfuscation passes prior to translating code into VM bytecode, ensuring that devirtualization yields still-obfuscated logic.

## 2. Static, Algebraic, and Path-Oriented Obfuscation

* **REQ-OBF-01 (Instruction Mutation and CPU Profiling):**

  * Implement substitution with equivalent native sequences, reordering of independent operations, and controlled register swaps to defeat static signatures (IDA FLIRT, PEiD+KANAL) with minimal overhead.

  * Incorporate performance regression testing against modern pipelines and microcode updates (e.g., 13th/14th Gen Intel Core, microcode `0x12F`).

* **REQ-OBF-02 (High-Diversity Non-Linear MBA Engine):**

  * Eliminate hardcoded linear MBA substitution rules (vulnerable to MBA-Blast, SiMBA, GAMBA, and GreySynth).

  * Generate polynomial (non-linear) MBA expressions by multiplying Boolean terms (e.g., `(x & y) * (x | y)`), combined with permutation polynomials over modular Lipschitz integers and mixed-width cast-interleaved conversions.

  * Apply recursive term rewriting or equality saturation (Loki / SaMBA style), maximizing DAG depth, operator alternation, and per-handler uniqueness.

* **REQ-OBF-03 (Hardened CFF and Bi-Opaque Predicates):**

  * Replace plain dispatcher switch constants in Control Flow Flattening (CFF) with branchless algebraic or chaos-based state transitions, alongside encrypted indirect jumps and calls.

  * Replace static opaque predicates with symbolic bi-opaque predicates relying on symbolic memory indexing or floating-point invariants (resilient against Angr, Triton, BAP, and LLM deobfuscation) with near-zero overhead.

* **REQ-OBF-04 (Path-Oriented Anti-DSE Defense):** Integrate Single-Value Path (SVP) explosion by inserting $k$ lightweight `for` loops whose bounds depend on distinct input bytes and recompute live program values, expanding the symbolic search space by $2^{8k}$ with negligible runtime or binary-size impact.

* **REQ-OBF-05 (Anti-Disassembly and ROP Exclusion):**

  * Support junk-byte insertion, opaque jump targets, and exception/signal-mediated control transfers.

  * **Mandatory Constraint:** Exclude any ROP-chain-based obfuscation or return-address manipulation to maintain compatibility with Intel CET and AMD Shadow Stacks.

* **REQ-OBF-06 (Per-String Polymorphic Encryption):** Eliminate global string tables decrypted at startup. Encrypt each sensitive literal independently using distinct PRNG/xorshift seeds or dynamically generated constructor functions; decrypt ephemerally onto the stack and zero-wipe immediately after use.

## 3. Memory Protection, Anti-Dumping, and On-Demand Decryption

* **REQ-MEM-01 (Execution-Only Page Encryption via VEH — Opt-In Profile):**

  * Implement three isolated memory allocations: (1) execution address space initialized as `PAGE_NOACCESS`, (2) temporary R/W scratch buffer filled with `0xCC`, and (3) encrypted page store.

  * Register a priority Vectored Exception Handler (VEH) that intercepts `EXCEPTION_ACCESS_VIOLATION` exclusively on execution faults (ignoring read/write attempts from dumpers), runs integrity checks, decrypts the page using vectorized SSE routines (64-byte blocks, `_mm_sub_epi8`, and per-page keys) into the scratch buffer, briefly transitions the target to RWX to copy, locks it to `PAGE_EXECUTE_READ` (RX), and resumes execution.

  * Run a background timer to periodically re-encrypt idle pages and revert them to `PAGE_NOACCESS`.

  * Provide optional support for macro/block-bounded decryption (*Decrypt_On_Execute* style).

  * **ACG Compatibility:** Expose this feature as an opt-in profile separate from the static `W^X` and Windows Arbitrary Code Guard (ACG)-compliant profile.

* **REQ-MEM-02 (Immutable Image Self-Remapping — Windows):** During early initialization, create an anonymous section (`NtCreateSection` with `SEC_COMMIT | SEC_NO_CHANGE` / `0x400000`), copy the code image, unmap the original PE view (`NtUnmapViewOfSection`), and remap at the exact original base address (`NtMapViewOfSection` with `PAGE_EXECUTE_READ`). Always deploy paired with runtime integrity guards.

* **REQ-MEM-03 (Zero-Resident Trap Pages):**

  * Reserve and commit decoy pages (`VirtualAlloc` with `MEM_COMMIT | MEM_RESERVE`, `PAGE_READWRITE`) without ever touching them (`VirtualAttributes.Valid == 0`).

  * Periodically query their state via `QueryWorkingSetEx` (`NtQueryVirtualMemory`, class 4) to detect memory scanners when `Valid` flips to `1`.

  * Complement with unreachable `PAGE_NOACCESS` dead-function traps to break linear signature scanners.

* **REQ-MEM-04 (Polymorphic Pointer and State Encryption SDK):** Provide SDK primitives that keep critical pointers and license flags encrypted in the heap and decrypt them ephemerally on the stack or in registers immediately before dereference, dynamically selecting among multiple encryption variants (e.g., 16) keyed off per-process runtime state (bit-rotated, byteswapped derivation of the PEB address).

* **REQ-MEM-05 (Cross-Platform Anti-Dumping Hygiene):**

  * **Windows:** Strip or obscure non-essential PE header fields, block `.DMP` crash dump captures, maintain an internal whitelist of valid executable pages, and strip execute permissions from unauthorized `MEM_PRIVATE` regions.

  * **Linux:** Invoke `prctl(PR_SET_DUMPABLE, 0)` and strip ELF section headers (`.shstrtab`, `.comment`) and symbol tables.

## 4. Import Protection, API Resolution, and Anti-Hooking

* **REQ-IMP-01 (IAT Elimination and Emulation-Resistant Dispatch):**

  * **Windows:** Minimize or eliminate the PE Import Directory (supporting the Windows API-set schema). Prohibit standalone algebraic stubs; combine compile-time hash-based resolution over `PEB.Ldr` (e.g., FNV-64) with in-VM API dispatch to block reconstruction via emulation (Unicorn) or algebraic reduction.

  * **Linux:** Statically link sensitive routines (e.g., against `musl`) or resolve symbols dynamically to eliminate PLT/GOT entries and neutralize `LD_PRELOAD` and `ltrace`.

* **REQ-IMP-02 (Prologue Scanning and Module Verification):**

  * Inspect the first 8 to 16 bytes of critical APIs (`NtOpenFile`, `LoadLibraryExW`, `NtGetContextThread`, `NtQuerySystemInformation`, `NtClose`, `IsDebuggerPresent`) for 7 detour patterns (hooks: `0xE9` relative jmp, `jmp [rip+0]`, `push rax; movabs rax, ...; ret`, `push imm; ret`, `call 0x0`, etc.).

  * Verify that resolved function pointers fall within the owning module's base-to-end address range and, where policy permits, cross-check in-memory `ntdll.dll` `.text` pages against clean on-disk or `KnownDlls` copies.

* **REQ-IMP-03 (Syscall Provenance and Indirect Syscalls):**

  * Register `ProcessInstrumentationCallback` (`NtSetInformationProcess`, class `0x28` / 40) pointing to a thunk inside image-backed or CFG-registered code.

  * Build a live runtime catalog of all `mov eax, imm32; syscall` stubs in `ntdll.dll` and `win32u.dll`.

  * Inside a pure-assembly thunk, correlate the return address in `R10` (for `SegCs == 0x33`) against `NtQueryInformationThread(ThreadLastSystemCall)` to classify into four verdicts: *Clean*, *Raw direct syscall*, *Syscall-return mismatch*, or *Unknown syscall*.

  * **Thunk Discipline:** Preserve all registers and flags (`pushfq`, `rax`–`r15`), implement anti-recursion guards hardened against TEB manipulation, and prohibit heap allocations or WinAPI calls on the hot path.

  * **Protector's Own Queries:** Execute indirect syscalls by jumping to verified `syscall` gadgets inside `ntdll.dll` (emitting raw `syscall` instructions from private memory is prohibited to avoid EDR evasion alerts).

## 5. Runtime Integrity, Self-Checking, and Stealthy Tamper Response

* **REQ-INT-01 (Interlocking Guard Network and PE Normalization):**

  * Weave a distributed mesh of small, obfuscated, overlapping guards across application and protector code that verify both target code and peer guards; support optional repairing guards (overwriting altered code from encrypted copies).

  * Store only distributed cryptographic digests or masked hashes (maintaining an unencrypted shadow copy in RAM is prohibited).

  * Implement **PE Image Normalization** in a scratch buffer prior to computing CRC32/SHA-256 over read-only executable sections, normalizing ASLR relocations, bound imports, timestamps, and header checksums.

  * Add CRC auditing over critical C++ interface vtables (e.g., DirectX 12 `ID3D12CommandQueue` / `Present`).

* **REQ-INT-02 (Code-Entangled Integrity):** Eliminate explicit boolean verdicts in critical checks. Design VM handlers that read raw instruction bytes from sensitive routines and fold them arithmetically into branch target calculations or decryption constants, naturally derailing control flow upon any `0xCC` breakpoint or inline patch.

* **REQ-INT-03 (Stack Auditing and Caller Provenance):**

  * **Full Call-Stack Unwinding:** Walk active frames via `RtlLookupFunctionEntry`, `RtlVirtualUnwind`, and `GetCurrentThreadStackLimits`, verifying valid stack boundaries and ensuring every return frame belongs to a signed, image-backed module (`MEM_IMAGE`).

  * **VEH Caller Auditing:** On critical internal functions, query the caller's address via `NtQueryVirtualMemory`, flagging query failures, uncommitted pages (`State != MEM_COMMIT`), unbacked executable regions (`Type != MEM_IMAGE` with `RegionSize > 0x2000`), and return-address spoofing gadgets (e.g., `0x23FF` / `jmp qword ptr [rbx]`).

  * **Single-Instruction Probing (`EFLAGS.TF`):** On select low-frequency routines, set `EFLAGS.TF` from a priority VEH to single-step exactly one instruction past return and validate the resulting `RIP` without re-arming `TF`.

* **REQ-INT-04 (Delayed and Probabilistic Tamper Response):**

  * Prohibit explicit detection messages or direct `ExitProcess` calls at the detection site.

  * Spatially and temporally decouple detection, covert state corruption (via encoded flags), and final failure (subtle corruption of internal pointers, accumulators, or cryptographic parameters).

  * Where immediate abort is required, wipe all general-purpose registers, `RSP`, and `RBP` before jumping to address `0x0` to prevent crash dumps from leaking execution context.

* **REQ-INT-05 (External Defense Interface Against Hypervisors):** Since Ring 3 self-hashing is vulnerable to Split-TLB / EPT split-view attacks (e.g., HyperDbg), expose telemetry and hooks to combine local integrity checks with timing checks, attestation, or server-side verification.

## 6. Anti-Debugging, Anti-DBI, and Environment Attestation

* **REQ-ENV-01 (Detection Coverage):** Detect interactive debuggers (x64dbg, WinDbg), Dynamic Binary Instrumentation (DBI) engines (Intel Pin, DynamoRIO, Valgrind, Frida), and hostile runtime environments.

* **REQ-ENV-02 (Enterprise Tolerance):** Design environment checks and attestation to minimize false positives on legitimate enterprise machines. *(Note: the provided excerpt only includes the introduction to Pillar 6; the remainder of the section is required to specify concrete mechanisms).*

## Matrix of Non-Functional Constraints and Critical Exclusions

| Area | Mandatory Requirement / Exclusion | Technical Rationale |
| :--- | :--- | :--- |
| **Performance** | No virtualization in hot loops; profile mutations on modern CPUs | Avoid 1% / 0.1% low frametime drops and microcode penalties (`0x12F`) |
| **Hardware** | ROP and return-address manipulation prohibited | Immediate hardware fault under Intel CET and AMD Shadow Stacks |
| **OS Security** | VEH page decryption allowed only as an opt-in profile | Dynamic `VirtualProtect` transitions violate Windows ACG / `W^X` |
| **EDR** | Direct syscalls from private memory prohibited | Avoid evasion false positives in enterprise EDRs (use indirect syscalls) |
| **Resilience** | Fixed linear MBA, standalone IAT stubs, and cleartext shadow copies prohibited | Vulnerable to modern simplifiers, Unicorn emulation, and simultaneous patching |