# EzTriple

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzTriple` (shared library)

`EzTriple` is the shared backend lowering engine that sits between target-agnostic `EzMir` and concrete CPUs in `EzTargets`.

---

## The Approach

Every CPU backend needs the same 9 hard compiler passes: signature legalization, instruction legalization, calling-convention lowering, instruction selection, copy coalescing, register allocation, post-RA peephole, block layout, and stack-frame synthesis. Writing all of that from scratch for `x86_64`, `riscv64`, and future `arm32`/`aarch64` would be a maintenance nightmare.

So `EzTriple` owns the shared algorithms once and drives them off DSL-generated `TargetDesc` tables. Targets only override the thin hooks where the hardware actually differs (like x86 SIB addressing or RISC-V non-leaf `ra` save/restore).

```mermaid
flowchart TD
    In["Generic MIR (post-SSA destruction)"] --> Sig["1. MirFunctionSignatureLegalizerPass"]
    Sig --> Leg["2. MirLegalizerPass (.lad matrix + .lrd rules + LibcallRegistry)"]
    Leg --> ABI["3. MirAbiLowererPass (Win64 / SysV / LP64D reg & stack args)"]
    ABI --> ISel["4. MirInstructionSelectorPass (.isdf patterns + AddressingModeMatcher)"]
    ISel --> Coal["5. MirRegisterCoalescer (kill redundant MOVs)"]
    Coal --> RA["6. MirRegisterAllocatorPass (PMR Linear Scan + spills)"]
    RA --> TPeep["7. MirTargetPeepholePass (clean up MOV r,r & RA artifacts)"]
    TPeep --> Layout["8. MirBlockLayoutPass (hot fall-through ordering)"]
    Layout --> Frame["9. MirFrameLowererPass (SP/FP offsets, prologue/epilogue, unwind)"]
    Frame --> Emit["Hand off to EzTargets Encoder + EzCodeEmitter"]
```

---

## How `TargetLibcallRegistry` Connects to `EzLinker` / `EzMusl` / `EzStd.mir`

People often wonder why `TargetLibcallRegistry` lives here while `EzMusl`, `EzExceptionRuntime`, and `EzStd.mir` live in `EzLinker`/`EzMusl`. It's a clean compile-time vs link-time split:

```mermaid
flowchart LR
    Op["Illegal MIR Op (e.g. i128 SDIV, bulk MEMCPY)"] --> Leg["LegalizeLibcallAction"]
    Leg --> Reg["TargetLibcallRegistry (metadata only: maps kind + ABI -> symbol name)"]
    Reg --> Call["Emits MIR CALL @__divti3 / @memcpy"]
    Call --> Link{"Link time (ez-ld)"}
    Link -->|Hosted| Musl["libEzMusl.a / compiler-rt"]
    Link -->|Freestanding| Std["EzStd.mir (pure-MIR memcpy/memset/memmove/memcmp/bzero)"]
    Link -->|TRY/THROW/CATCH| Exc["libEzExceptionRuntime.a (SjLj unwind)"]
```

- `TargetLibcallRegistry` **never** emits function bodies — it only tells the legalizer what symbol name and signature to call for the active ABI.
- The actual machine code for those symbols gets linked in later by `ez-ld`.

---

## Sub-Components & Concrete Walkthrough

### 1. Target Descriptors & TTI Bridge (`Descriptors/`)
- `TargetDesc`: Holds register info, target instruction tables, legalizer matrices, calling conventions, and binary descriptors.
- `TargetTransformInfoAdapter`: Implements `EzMir::IMirTargetTransformInfo` by querying DSL-generated `TargetDesc` + `LegalizerInfo`, keeping `EzMir` 100% target-free.
- `TargetExtensionSet`: Bitset of enabled ISA features (`SSE2`, `AVX2`, `BMI2`, `RVV`, `Zba`/`Zbb`).
- `TargetBinaryDesc` / `TargetRelocationResolver`: Bridges ELF64 vs PE-COFF object conventions and relocation kinds.

### 2. Legalizer (`Legalizer/`)
- `MirFunctionSignatureLegalizerPass` + `MirLegalizerPass`: Worklist-driven rewriter querying `.lad` actions (`LEGAL`, `WIDENS`, `NARROW`, `LIBCALL`, `LOWER`) and applying `.lrd` rewrite rules until every op and type is native to the target.
- **Example:** On `x86_64`, `i128 SDIV` isn't a native instruction, so `LegalizeLibcallAction` rewrites `%q = SDIV i128 %a, %b` into a `CALL` to the ABI's libcall symbol from `TargetLibcallRegistry`.

### 3. ABI Lowering (`AbiLowerer/`)
- `MirAbiLowererPass`: Walks `.ccdf` calling-convention tables (`Win64`: 4 GPR/XMM args + 32-byte shadow space; `SysV`: 6 GPR + 8 XMM args; `LP64D`: 8 GPR + 8 FP args). Also lowers `VA_START`/`VA_ARG` and hidden `__sret` pointers for structs `> 8` bytes.

### 4. Instruction Selection (`InstructionSelector/`)
- `MirInstructionSelectorPass` + `MirAddressingModeMatcher`: Bottom-up `.isdf` matcher. On x86_64, `X86AddressingModeMatcher` folds `ADD`/`SHL`/constant displacements right into a single `[base + idx*scale + disp]` memory operand instead of emitting 3 separate address instructions.

### 5. Coalescer & Linear-Scan Register Allocator (`RegisterAllocator/`)
- Why Linear Scan instead of Chaitin-Briggs graph coloring? Graph coloring blows up compile time on big functions (like SQLite's VM loop). A PMR-arena-backed Linear Scan allocator with pre-RA copy coalescing, bitmask scratch-register tracking, and interval splitting runs in near-linear time while still producing tight code.
- Respects caller-saved clobbers across `CALL`, fixed-register constraints (x86 `RAX`/`RDX` for `DIV`, `RCX` for shifts), sub-register aliasing, and target-reserved regs (like RISC-V `x1`/`ra`).

### 6. Post-RA Cleanup, Block Layout & Frame Lowering (`Passes/`, `FrameLowerer/`)
- **`MirTargetPeepholePass`**: Kills `MOV r, r` self-copies and trivial spill/reload pairs left by RA.
- **`MirBlockLayoutPass`**: Reorders basic blocks so hot loop/branch edges fall through without unconditional `JMP`s.
- **`MirFrameLowererPass`**: Computes final aligned stack size, replaces abstract `StackFrameObject` indices with concrete `SP`/`FP + offset` operands, lowers `DALLOC` (`alloca`/VLAs), and delegates prologue/epilogue + unwind info (`.pdata`/`.xdata` or `.eh_frame`) to the target.

---

## Tests (`tests/EzTripleTestSuite`)
13 GoogleTest binaries:
`T_LibcallRegistry`, `T_MirAbiLowerer`, `T_MirFrameLowerer`, `T_MirInstructionSelector`, `T_MirLegalizer`, `T_MirRegisterAllocator`, `T_MirRegisterCoalescer`, `T_MirTargetPeepholePass`, `T_RiscV64RelocationResolver`, `T_RiscV64TargetDesc`, `T_TargetExtensionSet`, `T_X86_64RelocationResolver`, `T_X86_64TargetDesc`.

```bash
ctest --test-dir build -R "^T_(LibcallRegistry|MirAbiLowerer|MirFrameLowerer|MirInstructionSelector|MirLegalizer|MirRegisterAllocator|MirRegisterCoalescer|MirTargetPeepholePass|RiscV64RelocationResolver|RiscV64TargetDesc|TargetExtensionSet|X86_64RelocationResolver|X86_64TargetDesc)$" --output-on-failure
```
