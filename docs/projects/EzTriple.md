# EzTriple Subproject Documentation

[EzPacker Documentation Index](../index.md) > [Subprojects](EzTriple.md) > **EzTriple** | [Doxygen API Reference](../doxygen/index.html)

---

## 1. Overview & Architectural Role

`EzTriple` is the target-independent machine lowering engine of EzPacker. It sits between middle-end SSA MIR and the final binary code emitter. EzTriple executes the critical machine lowering and optimization pipeline that transforms abstract, target-agnostic MIR into concrete, hardware-mapped machine instructions:

1. **Legalization**: Decomposes unsupported types and opcodes via table-driven rewrite rules.
2. **ABI Lowering**: Translates procedural parameter and return tokens into hardware ABI calling convention registers and stack slots.
3. **Instruction Selection**: Replaces generic operations with target hardware instructions via Bottom-Up Maximal Munch pattern matching.
4. **Register Allocation**: Maps unbounded virtual registers to finite physical hardware registers using a Chaitin-Briggs graph-coloring algorithm, extended with conservative copy coalescing, affinity coloring, and redundant copy elimination.
5. **Frame Lowering**: Calculates stack frame layouts, replaces abstract frame objects with base-pointer/stack-pointer displacements, and emits target function prologues and epilogues (PEI).
6. **Target Machine Peephole Optimization**: Scans post-frame machine instructions to remove redundant physical moves, eliminate adjacent fall-through jumps, forward spill slots, and simplify zero-identity ALU operations.

```
+-------------------------------------------------------------------------------+
|                            EzTriple Pipeline Passes                           |
|                                                                               |
|  Generic SSA MIR                                                              |
|        |                                                                      |
|        v                                                                      |
|  +-------------------------------------+                                      |
|  |     MirLegalizerPass                | <-- LegalizerInfo (3-tier matrix)    |
|  | - WidenScalar, NarrowScalar         |                                      |
|  | - Lower, Libcall, Custom Handlers   |                                      |
|  +-------------------------------------+                                      |
|        |                                                                      |
|        v                                                                      |
|  +-------------------------------------+                                      |
|  |     MirAbiLowererPass               | <-- CallingConvDesc (SysV, Win64...) |
|  | - Lowers PUSH_ARG, POP_ARG, CALL    |                                      |
|  | - Lowers PUSH_RET, POP_RET, RET     |                                      |
|  +-------------------------------------+                                      |
|        |                                                                      |
|        v                                                                      |
|  +-------------------------------------+                                      |
|  |  MirInstructionSelectorPass         | <-- Pattern Decision Tree (.isf)     |
|  | - Bottom-Up Maximal Munch           |                                      |
|  | - AddressingModeMatcher & Folding   |                                      |
|  +-------------------------------------+                                      |
|        |                                                                      |
|        v                                                                      |
|  +-------------------------------------+                                      |
|  |  MirRegisterAllocatorPass           | <-- Register Classes & Banks (.tdesc)|
|  | - Chaitin-Briggs Graph Coloring     |                                      |
|  | - Conservative Coalescing (George)  |                                      |
|  | - Affinity Coloring & Copy Removal  |                                      |
|  +-------------------------------------+                                      |
|        |                                                                      |
|        v                                                                      |
|  +-------------------------------------+                                      |
|  |     MirFrameLowererPass             | <-- Target Stack Frame Layout        |
|  | - Prologue / Epilogue Insertion     |                                      |
|  | - ALLOC / DALLOC Lowering           |                                      |
|  +-------------------------------------+                                      |
|        |                                                                      |
|        v                                                                      |
|  +-------------------------------------+                                      |
|  |    MirTargetPeepholePass (-O1/-O2)  | <-- Machine Peephole Optimization    |
|  | - Redundant Move & Jump Elimination |                                      |
|  | - Spill/Reload Forwarding & Dead St.|                                      |
|  +-------------------------------------+                                      |
|        |                                                                      |
|        v                                                                      |
|  Lowered Machine Instructions (Ready for EzCodeEmitter)                       |
+-------------------------------------------------------------------------------+
```

---

## 2. The 5 Core Subsystems

### 2.1 The Legalizer (`include/Legalizer/`)

Hardware architectures do not natively support all possible integer bit-widths, vector dimensions, or high-level operations. The Legalizer transforms illegal operations into sequences of legal instructions.

#### Legalization Action Kinds (`LegalizeQuery.h`)
```cpp
enum class LegalizeActionKind : uint8_t
{
    Legal = 0,    // Natively supported by hardware.
    WidenScalar,  // Promote to a wider legal type (e.g. i8 -> i32).
    NarrowScalar, // Split into smaller legal types (e.g. i128 -> 2x i64).
    Bitcast,      // Reinterpret bit pattern without conversion (e.g. f32 -> i32).
    Libcall,      // Lower into runtime helper call (e.g. __divdi3).
    Lower,        // Decompose into standard target MIR primitives.
    Custom,       // Target-defined C++ callback.
    Unsupported   // Rejected combination; emits a diagnostic error.
};
```

#### Legality Query & Response
Every instruction is queried against `LegalizerInfo` using exact descriptor structs:

```cpp
struct LegalityQuery
{
    MirInstructionOpCode m_opcode{ MirInstructionOpCode::INVALID };
    uint32_t m_flags{ 0 };
    size_t m_operandCount{ 0 };
    std::array<MirType *, 6> m_types{ nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
    std::array<uint8_t, 6> m_compactIds{ 0, 0, 0, 0, 0, 0 };
    std::array<ExpectedOperandType, 6> m_operandKinds{ ExpectedOperandType::None, ... };
    int64_t m_immValue{ 0 };
    bool m_hasImm{ false };
};

struct alignas(8) LegalityResponse
{
    LegalizeActionKind m_action{ LegalizeActionKind::Unsupported };
    uint8_t m_slot{ 0 };               // Target operand slot (0, 1, 2)
    uint8_t m_targetCompactId{ 0 };    // Destination compact type ID
    uint16_t m_handlerOrStringId{ 0 }; // Libcall symbol ID or custom callback index

    constexpr bool isLegal() const noexcept { return m_action == LegalizeActionKind::Legal; }
    constexpr bool isUnsupported() const noexcept { return m_action == LegalizeActionKind::Unsupported; }
};
```

#### 3-Tier Architecture
1. **Tier 1 (Dense Primary Matrix)**: An $O(1)$ lookup table indexing `[Opcode][CompactTypeID]` returning an immediate `LegalityResponse`.
2. **Tier 2 (Signature Matchers)**: Evaluates multi-operand operations with mismatched types (e.g., truncated loads, zero/sign extensions, conversions).
3. **Tier 3 (Declarative Rewrite Rules)**: Evaluates algebraic rules and strength-reduction rewrites generated from `.lrd` specifications.

---

### 2.2 ABI Lowerer (`include/AbiLowerer/`)

The ABI lowerer translates abstract procedural calls and argument passes into concrete machine registers and stack slots governed by `CallingConvDesc`:

- **Argument Token Binding**:
  - Replaces `PUSH_ARG` with moves into target argument registers (`rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9` on System V; `rcx`, `rdx`, `r8`, `r9` on Windows) or stack spill stores.
  - Replaces `CALL` with target machine calls (`CALL64r`, `CALL64m`, `CALL64p`).
  - Replaces `POP_RET` with moves out of target return registers (`rax`, `rdx`, `xmm0`).
- **Function Entry/Exit**:
  - Replaces `POP_ARG` + `END_ARG` at the entry block with moves from physical parameter registers into virtual registers.
  - Replaces `PUSH_RET` + `RET` with assignments to the target return registers followed by machine return instructions (`RET`).
- **Shadow Space & Red Zone**:
  - Allocates 32 bytes of shadow space (homing space) above the return address for Win64 ABI calls.
  - Accounts for the 128-byte System V AMD64 Red Zone under `%rsp`.

---

### 2.3 Instruction Selector (`include/InstructionSelector/`)

Transforms generic SSA opcodes into concrete machine instruction descriptors:

- **Bottom-Up Maximal Munch**:
  Traverses the instruction stream in reverse topological order within each basic block, matching the largest possible expression trees against pattern decision trees generated from `.isf` files.
- **Addressing Mode Matcher (`MirAddressingModeMatcher.h` & `MirInstructionSelector`)**:
  Synthesizes complex addressing expressions into memory operands:
  ```text
  Effective Address = Base + (Index * Scale) + Displacement
  ```
  - `MirInstructionSelector::selectBlock()` resolves the active matcher via `resolveAddressingModeMatcher()` (per-worker override, `TargetDesc` singleton, or owned matcher registered via `setOwnedAddressingModeMatcher()`), invokes `onAddressingModeFolded()`, and erases dead intermediate arithmetic instructions to a fixed point.
  - `X86AddressingModeMatcher` folds `ADD`, `SUB`, `SHL` (shift `0..3`), `MUL`, and `IMUL` address trees into `[base + index*scale + disp32]` (`scale` in `{1, 2, 4, 8}`, excluding `RSP` (`regId == 4`) as index, signed 32-bit displacement).
- **Load-Folding Optimization**:
  Automatically folds memory loads into consuming ALU instructions (e.g., `ADD %dst, %src, (LOAD %addr)` -> `ADD64rm %dst, %src, %addr`) when the loaded value has a single user and no intervening memory store clobbers the address.
- **Context Preservation Pseudo-Instructions (`PUSH_REGS` & `POP_REGS`)**:
  - Defined in `instructions.irdf` as variadic control-flow pseudo-instructions with side effects to manage register stacking and context restoration.
  - **Dynamic Callee-Saved Register Lowering**: When emitted with zero operands (`PUSH_REGS;` or `POP_REGS;`), instruction selectors query the function's active calling convention descriptor (`CallingConvDesc::getAllCalleeSavedRegs()`) at lowering time rather than relying on hardcoded register lists.
  - **Explicit Operand Lowering**: When supplied with explicit register operands (`PUSH_REGS %r1, %r2, ...;`), the instruction selector emits target push/pop sequences in exact operand order (forward order for pushes, reverse order for pops).
  - Supported across `x86_64` (emits `PUSH64r`/`POP64r`) and `riscv64` (emits stack frame adjustments with `SD`/`LD`).

---

### 2.4 Register Allocator (`include/RegisterAllocator/`)

EzTriple decouples register allocation algorithms from `MirRegisterAllocatorPass` via `IRegisterAllocationStrategy` (`RegisterAllocationStrategy.h`) and `RegAllocStrategyKind`:
- **`LinearScanStrategy` (`RegAllocStrategyKind::LinearScan`, active at `-O0`)**: Fast O(N log N) single-pass linear-scan allocator for rapid unoptimized compilation.
- **`GraphColoringStrategy` (`RegAllocStrategyKind::GraphColoring`, active at `-O1`, `-O2`, `-Os`)**: Production **Chaitin-Briggs Graph-Coloring Register Allocator** (`MirRegisterAllocator.h`):

```
      +--------------------------------------------------+
      |   Build Dense Interference Graph (m_adjBits)     |
      |   (Nodes = VRegs, Edges = Concurrent Liveness)   |
      +--------------------------------------------------+
                                |
                                v
      +--------------------------------------------------+
      |       Calculate Spill Costs (m_spillCosts)       |
      |          (Loop depth & usage frequency)          |
      +--------------------------------------------------+
                                |
                                v
                 +----------------------------+
                 |  Can simplify node (deg < K)?
                 +----------------------------+
                   /                        \
           [Yes]  /                          \  [No]
                 v                            v
      +----------------------+     +----------------------+
      | Simplify: Push node  |     | Optimistic Spill:    |
      | to select stack      |     | Push lowest cost node|
      +----------------------+     +----------------------+
                 \                            /
                  \                          /
                   v                        v
             +------------------------------------+
             | Are all virtual registers removed? |
             +------------------------------------+
                               | [Yes]
                               v
      +--------------------------------------------------+
      | Select: Pop nodes from stack in reverse order    |
      | and assign valid physical color from class       |
      +--------------------------------------------------+
                               |
              +----------------+----------------+
              |                                 |
              v [Success]                       v [Spill Occurred]
     +-------------------+            +--------------------+
     |   RewriteColors   |            | Insert Spills/     |
     | (VRegs -> PRegs)  |            | Reloads & Recompute|
     +-------------------+            | Function Liveness  |
                                      +--------------------+
```

On intermediate spill iterations, `MirRegisterAllocatorPass::run()` invokes `LivenessAnalysisPass::recomputeForFunction(func, cfgResult)` using the cached `CodeFlowResult` (since spill rewriting does not alter CFG edges), avoiding module-wide CFG/liveness invalidation until the function's allocation completes.

#### Working Context (`RegisterAllocatorCtx`)
`RegisterAllocatorCtx` separates persistent cross-iteration state (`m_persistentAlloc`: `m_spilledRegs`, `m_unspillableRegs`, `m_reservedRegs`, `m_allocatedRegs`) from ephemeral per-iteration state (`ScratchState` on `m_scratchAlloc`: `m_idToReg`, `m_regToId`, `m_adjBits` backed by `DenseBitSet` or `m_sparseEdges` above `SparseGraphThreshold = 1024`, `m_adjList`, `m_leader`, `m_coalescedAway`, `m_degree`, `m_removed`, `m_reservedDense`, `m_unspillableDense`, `m_selectStack`, `m_affinity`, `m_classColorLimits`, `m_spillCosts`). `MirRegisterAllocatorPass::run()` creates an iteration-scoped `std::pmr::monotonic_buffer_resource` per spill iteration (`beginIteration` / `endIteration`), reclaiming 100% of scratch memory after each iteration while keeping `m_contexts[func]` valid:

```cpp
struct RegisterAllocatorCtx
{
    struct ScratchState
    {
        std::pmr::vector<MirRegisterRef> m_idToReg;
        std::pmr::unordered_map<MirRegisterRef, uint32_t> m_regToId;
        std::pmr::vector<DenseBitSet> m_adjBits;
        std::pmr::vector<std::pmr::vector<uint32_t>> m_adjList;
        std::pmr::vector<uint32_t> m_degree;
        std::pmr::vector<uint32_t> m_leader;
        DenseBitSet m_removed;
        DenseBitSet m_coalescedAway;
        DenseBitSet m_reservedDense;
        DenseBitSet m_unspillableDense;
        std::pmr::vector<uint32_t> m_selectStack;
        std::pmr::vector<std::pmr::vector<uint32_t>> m_affinity;
        std::pmr::vector<size_t> m_classColorLimits;
        std::pmr::unordered_map<MirRegisterRef, double> m_spillCosts;
        bool m_spillCostsValid{ false };
    };

    MirBuilderContext *m_ctx;
    MirFunction *m_targetFunction;
    TargetDesc *m_targetDesc;
    const CodeFlowResult *m_cfg{ nullptr };
    std::pmr::memory_resource *m_persistentAlloc;
    std::pmr::memory_resource *m_scratchAlloc;

    std::pmr::unordered_set<MirRegisterRef> m_reservedRegs;
    std::pmr::unordered_map<MirRegisterRef, MirRegisterRef> m_allocatedRegs;
    std::pmr::unordered_map<MirRegisterRef, StackFrameObject *> m_spilledRegs;
    std::pmr::unordered_set<MirRegisterRef> m_unspillableRegs;
    bool m_coalescingEnabled{ true };
    std::optional<ScratchState> m_scratch;
};
```

#### Abstract Allocator Class (`MirRegisterAllocator`)
```cpp
class MirRegisterAllocator
{
public:
    virtual ~MirRegisterAllocator() = default;

    bool buildInterferenceGraph(LivenessResult *liveness, RegisterAllocatorCtx *ctx);
    void evaluateInterferenceGraphDegree(RegisterAllocatorCtx *ctx);
    bool coalesce(RegisterAllocatorCtx *ctx);
    bool simplify(RegisterAllocatorCtx *ctx);
    bool selectColors(RegisterAllocatorCtx *ctx);
    void rewriteColors(RegisterAllocatorCtx *ctx);
    void eliminateRedundantCopies(RegisterAllocatorCtx *ctx);

protected:
    double calculateSpillCost(MirRegisterRef node, RegisterAllocatorCtx *ctx);
    void rewriteSpilledRegisters(const std::pmr::unordered_set<MirRegisterRef> &spilledNodes, RegisterAllocatorCtx *ctx);
```

#### Conservative Coalescing, Loop-Depth Weighting & Rematerialization
When coalescing is enabled (`m_coalescingEnabled = true`, active at `-O1`, `-O2`, `-Os`):
1. **Loop-Priority Coalescing** (`coalesce`):
   - Collects move and two-address (`m_coalesceSrc`) candidates tagged with their block's `loopDepth` from `RegisterAllocatorCtx::m_cfg` and stably sorts candidates by descending `loopDepth` so inner-loop moves are coalesced first.
   - **George's Criterion (Virtual into Physical)**: Merges virtual register `u` into physical register `v` if every neighbor `t` of `u` either already interferes with `v` or has low degree (`deg(t) < K`). Guarantees the physical node's simplification degree does not increase unsafely.
   - **Briggs' Criterion (Virtual into Virtual)**: Merges non-interfering virtual registers `u` and `v` if the combined node has fewer than `K` neighbors of significant degree (`≥ K`). Evaluated in linear-scan passes using zero-allocation `DenseBitSet::copyOr` bitwise unions and symmetric `m_adjBits`/`m_adjList` updates.
   - **Two-Address Constraint Preservation**: Automatically coalesces destination registers with first source operands (`m_coalesceSrc`) for destructive operations (e.g. x86-64 ALU instructions).
2. **Deterministic Caller-Saved-First Color Selection** (`selectColors`):
   - Records affinity preferences between copy-related register pairs in `m_affinity`, prioritizing the copy partner's physical register when legal.
   - Iterates class registers sorted deterministically by `m_id` and prefers caller-saved registers (`CallingConvDesc::getAllCallerSavedRegs()`) before falling back to callee-saved registers.
3. **Loop-Depth Weighted Spill Costs & Cross-Block Rematerialization** (`calculateSpillCost`, `rewriteSpilledRegisters`, `LinearScanStrategy`):
   - `calculateSpillCost()` (deferred until `lowDegreeQueue` is exhausted) and `LinearScanStrategy::allocate()` weight each def/use by `10^min(depth, 4)` using `RegisterAllocatorCtx::m_cfg` (`CodeFlowResult::getLoopDepth()`).
   - Single-def (`defCount == 1`) rematerializable virtual registers whose defining instruction reads zero virtual registers (`isRematerializable()`) receive a `0.5x` spill-cost discount and are re-emitted directly before each use via `reMaterialize()` instead of allocating stack spill slots.
4. **Redundant Copy Elimination** (`eliminateRedundantCopies`):
   - Executed after `rewriteColors()`. Scans all basic blocks and erases machine move instructions (`MOV64rr`, etc.) whose destination and source resolve to the exact same physical register.

```cpp
    // Target-specific pure virtual hooks
    virtual bool isInstructionDAlloc(MirInstruction *instr) = 0;
    virtual std::optional<uint32_t> getDAllocScratchRegId() const { return std::nullopt; }
    virtual bool isRematerializable(MirRegister *vreg, MirInstruction *definingInst) = 0;
    virtual MirInstruction *emitReload(RegisterAllocatorCtx *ctx,
                                       MirBlock *block,
                                       IntrusiveLinkedList<MirInstruction>::iterator it,
                                       SourceReference *srcRef,
                                       MirRegister *dstReg,
                                       StackFrameObject *spillSlot) = 0;
    virtual MirInstruction *emitSpill(RegisterAllocatorCtx *ctx,
                                      MirBlock *block,
                                      IntrusiveLinkedList<MirInstruction>::iterator it,
                                      SourceReference *srcRef,
                                      StackFrameObject *spillSlot,
                                      MirRegister *srcReg) = 0;
    virtual MirInstruction *reMaterialize(RegisterAllocatorCtx *ctx,
                                          MirBlock *block,
                                          IntrusiveLinkedList<MirInstruction>::iterator it,
                                          SourceReference *srcRef,
                                          MirRegister *dstReg,
                                          MirInstruction *defInst) = 0;
};

---
### 2.5 Frame Lowerer (`include/FrameLowerer/`)

The Frame Lowerer executes Prologue/Epilogue Insertion (PEI) and resolves abstract stack offsets:

```cpp
struct FrameLowererCtx
{
    MirBuilderContext *m_ctx;
    MirFunction *m_targetFunc;
    TargetDesc *m_targetDesc;
    IntrusiveLinkedList<MirInstruction>::iterator m_allocIt;
};

class MirFrameLowerer
{
public:
    virtual ~MirFrameLowerer() = default;

    virtual void calculateFrameLayout(FrameLowererCtx &ctx);
    virtual void insertPrologue(FrameLowererCtx &ctx) = 0;
    virtual void insertEpilogue(FrameLowererCtx &ctx) = 0;
    virtual bool lowerAlloc(FrameLowererCtx &ctx) = 0;
    virtual bool lowerDAlloc(FrameLowererCtx &ctx) = 0;
    virtual void lowerStackObjectReferences(FrameLowererCtx &ctx);
};
```

#### Lowering Sequence
1. **`lowerAlloc`**: Lowers static stack allocations (`ALLOC`) into stack frame object slots.
2. **`lowerDAlloc`**: Lowers dynamic stack allocations (`DALLOC`) by emitting 16-byte aligned stack pointer decrements (using the target's `getDAllocScratchRegId()` scratch register, which both `MirRegisterAllocator` and `LinearScanStrategy` interfere with live values across `DALLOC`) and forcing frame pointer reservation (`m_hasDynamicAllocs = true` pre-scanned before `hasFramePointer()`). `MirInstructionSelector` leaves `ALLOC`/`DALLOC` unselected for `MirFrameLowerer` while assigning default GPR classes to their virtual register operands.
3. **`calculateFrameLayout`**: Computes cumulative stack size, pads to satisfy target alignment (e.g. 16 bytes), and assigns concrete base-pointer or stack-pointer offsets to each `StackFrameObject`.
4. **`lowerStackObjectReferences`**: Replaces abstract stack object references with concrete `MirMemory` operands `[rbp - offset]` or `[rsp + offset]`.
5. **`insertPrologue`**: Emits target instructions setting up the frame pointer (`push rbp; mov rbp, rsp`), allocating stack space (`sub rsp, FrameSize`), and preserving callee-saved registers.
6. **`insertEpilogue`**: Emits target instructions restoring callee-saved registers, collapsing the stack frame (`mov rsp, rbp; pop rbp` or `add rsp, FrameSize`), and emitting the machine return (`ret`).

---

### 2.6 Target Machine Peephole Optimizer (`include/Passes/MirTargetPeepholePass.h`)

The `MirTargetPeepholePass` operates directly on concrete target machine instructions post-frame lowering (`MirFrameLowererPass`), executing when optimization is enabled (`-O1`, `-O2`, `-Os`). It eliminates machine-level redundancies introduced by instruction selection, register allocation, and spill/reload insertion:

1. **Redundant Physical Move Elimination**:
   - Self-moves: `MOV64rr %r, %r` $\to$ erased.
   - Reciprocal copies: `MOV64rr %r1, %r2; MOV64rr %r2, %r1` $\to$ second copy erased.
2. **Adjacent Fall-Through Jump Elimination**:
   - Erases unconditional machine branches (e.g. `JMP label`) where the target basic block is the immediate sequential fall-through successor (`block->getNext()`).
3. **Machine ALU Zero-Identities**:
   - Simplifies zero-effect arithmetic instructions such as `ADD64ri %r, %r, 0` or `SUB64ri %r, %r, 0` by removing the instruction entirely.
4. **Spill/Reload Forwarding**:
   - Scans consecutive instructions for a store to a stack frame displacement followed by a load from the same stack displacement into another register (`MOV [rsp+disp], %r1; MOV %r2, [rsp+disp]`).
   - Rewrites the reload into a direct register-to-register copy (`MOV %r2, %r1`), eliminating an unnecessary memory load.
5. **Redundant Consecutive Reload Elimination**:
   - Identifies consecutive reloads from the same stack offset into the same register without intervening clobbers and erases the redundant reload.
6. **Dead Store Elimination**:
   - Erases consecutive stores to the same stack slot before any intervening load, call, or memory barrier instruction.

---

### 2.7 Runtime Libcall Subsystem (`include/Libcall/`)

EzTriple provides a unified, target-configurable runtime library call (`libcall`) subsystem supporting both low-level compiler runtime routines (`compiler-rt` / `libgcc`) and standard C runtime library routines (`libc` / `libm`):

- **Libcall Kinds (`LibcallKind.h`)**:
  - Strongly-typed `LibcallKind` enum encompassing:
    - **Integer Arithmetic**: Multi-word / wide integer division, modulo, and multiplication (e.g., `__divdi3`, `__udivdi3`, `__divti3`, `__multi3`).
    - **Bitwise & Counting**: Population count, leading/trailing zero counts (`__popcountdi2`, `__clzsi2`, `__ctzsi2`).
    - **Floating-Point Operations**: Soft-float arithmetic (`__addsf3`, `__subdf3`, `__divdf3`, `__divtf3`), comparisons (`__lesf2`, `__gtdf2`), and type conversions (`__fixsfdi`, `__floatdisf`, `__truncdfsf2`, `__extendhfsf2`).
    - **Memory Routines**: Standard memory operations (`memcpy`, `memmove`, `memset`, `memcmp`).
    - **Math Functions**: Standard transcendental and math routines (`sin`, `cos`, `pow`, `exp`, `log`, `sqrt`, `fma`).
    - **Stack Probing**: Architecture/OS specific stack checking (`__chkstk`, `___chkstk_ms`).
    - **Exception Handling**: Standard setjmp/longjmp runtime helper routines:
      - Unwind Management: `__ez_try_enter`, `__ez_try_leave`, `__ez_throw`, `__ez_get_top_frame`.
      - Catch Filtering: `__ez_catch_matches`, `__ez_get_current_exception`, `__ez_get_current_rtti`.
      - Canonical Defaults: `__ez_get_default_rtti`, `__ez_get_default_payload`.
      - Reflection Helpers: `__ez_get_rtti_type_name`, `__ez_get_rtti_type_id`.
  - Provider classification via `LibcallProvider`: `CompilerRt`, `Crt`, `EzRuntime`, or `TargetCustom`.
  - CRT flavor management via `CrtFlavor`: `Gnu`, `Msvc`, `Musl`, `Darwin`, and `Freestanding`. Enables seamless target adaptation between GNU glibc/libgcc, MSVC CRT, Musl libc, and bare-metal environments.

- **Libcall Signatures (`LibcallSignature.h`)**:
  - First-class ABI signatures defining return types, argument types, calling convention, and purity/side-effect attributes (`isPure`, `hasNoSideEffects`).
  - Allows the legalizer and ABI lowerer to synthesize correct call sequences directly into virtual registers without needing high-level frontend declarations.

- **Target Libcall Registry (`TargetLibcallRegistry.h`)**:
  - Per-target registry maintaining the active symbol names and signatures for all supported libcalls:

    ```cpp
    TargetLibcallRegistry registry(&allocator);
    registry.initDefaults(CrtFlavor::Gnu); // Populate standard GNU/compiler-rt symbols
    registry.setLibcallName(LibcallKind::DivI64, "__custom_div64"); // Target-specific override
    ```

  - Queryable via `getLibcallName(LibcallKind)`, `getLibcallSignature(LibcallKind)`, and `hasLibcall(LibcallKind)`.

#### Legalizer Integration (`LegalizeLibcallAction.h`)
- Lowers unsupported generic MIR operations (e.g. 128-bit integer division or soft-float arithmetic) into formal function call sequences to the registered runtime symbol.

---

## 3. Target Descriptors (`include/Descriptors/`)

### 3.1 `TargetDesc` (`Descriptors/TargetDesc.h`)

The abstract CPU architecture descriptor:
- `virtual const char *getName() const = 0`
- `virtual MirFrameLowerer *getFrameLowerer() = 0`
- `virtual MirInstructionSelector *getInstructionSelector() = 0`
- `virtual MirAddressingModeMatcher *getAddressingModeMatcher()`
- `virtual MirRegisterClass *getGprClass()`
- `virtual MirLegalizer *getLegalizer() = 0`
- `virtual LegalizerInfo *getLegalizerInfo() = 0`
- `virtual MirRegisterAllocator *getRegisterAllocator() = 0`
- **Per-Worker Factory Methods** (returning fresh, isolated instances for parallel per-function passes, used with `MirLegalizerPass::setLegalizer()`, `MirInstructionSelectorPass::setInstructionSelector()` / `setAddressingModeMatcher()`, `MirRegisterAllocatorPass::setRegisterAllocator()`, and `MirFrameLowererPass::setFrameLowerer()`):
  - `virtual std::unique_ptr<MirInstructionSelector> createInstructionSelector()`
  - `virtual std::unique_ptr<MirAddressingModeMatcher> createAddressingModeMatcher()`
  - `virtual std::unique_ptr<MirLegalizer> createLegalizer()`
  - `virtual std::unique_ptr<MirFrameLowerer> createFrameLowerer()`
  - `virtual std::unique_ptr<MirRegisterAllocator> createRegisterAllocator()`
- `virtual MirType *getMemOperandDisplacementType() = 0`
- `virtual MirRegisterRef getInstructionPtrReg() const = 0`
- `virtual size_t getStackSlotSize() const = 0`
- `virtual void initialize() = 0`
- `virtual std::string_view getLibcallStr(uint8_t symId) = 0`
- `virtual std::string_view getLibcallStr(LibcallKind kind)`
- `virtual TargetLibcallRegistry *getLibcallRegistry()`
- `virtual const std::pmr::vector<TargetBinaryDesc *> &getAvailableBinaryDescriptors() = 0`
- `virtual const std::pmr::vector<CallingConvDesc *> &getAvailableCallingConventions() = 0`
- `virtual std::unique_ptr<GenericCodeEmitter> createCodeEmitter() = 0`

### 3.2 `TargetBinaryDesc` (`Descriptors/TargetBinaryDesc.h`)

The abstract OS and object-file format descriptor:
- `virtual bool isLittleEndian() const = 0`
- `virtual bool isPositionIndependent() const = 0`
- `virtual const char *getName() const = 0`
- `virtual CodeSection *getSection(SectionType type) = 0`
- `virtual TargetObjectFormat getObjectFormat() const = 0` (`ELF`, `COFF`, `MachO`)
- `virtual size_t getFunctionAlignment() const = 0`
- `virtual void initialize() = 0`
- `virtual const std::pmr::unordered_map<SectionType, CodeSection *> &getSections() const = 0`

---

## 4. Header & Class Index

| Component | Header Location | Key Classes / Structs |
|---|---|---|
| Legalizer | `EzTriple/include/Legalizer/LegalityQuery.h` | `LegalizeActionKind`, `LegalityQuery`, `LegalityResponse` |
| Legalizer | `EzTriple/include/Legalizer/LegalizerInfo.h` | `LegalizerInfo` |
| Legalizer | `EzTriple/include/Legalizer/MirLegalizer.h` | `MirLegalizer` |
| Legalizer | `EzTriple/include/Legalizer/Actions/LegalizeLibcallAction.h` | `LegalizeLibcallAction` |
| Libcall | `EzTriple/include/Libcall/LibcallKind.h` | `LibcallKind`, `LibcallProvider`, `CrtFlavor` |
| Libcall | `EzTriple/include/Libcall/LibcallSignature.h` | `LibcallSignature` |
| Libcall | `EzTriple/include/Libcall/TargetLibcallRegistry.h` | `TargetLibcallRegistry` |
| ABI Lowerer | `EzTriple/include/AbiLowerer/MirAbiLowerer.h` | `MirAbiLowerer` |
| Instruction Selector | `EzTriple/include/InstructionSelector/MirInstructionSelector.h` | `MirInstructionSelector` |
| Instruction Selector | `EzTriple/include/InstructionSelector/MirAddressingModeMatcher.h` | `MirAddressingModeMatcher` |
| Register Allocator | `EzTriple/include/RegisterAllocator/MirRegisterAllocator.h` | `MirRegisterAllocator`, `RegisterAllocatorCtx` |
| Frame Lowerer | `EzTriple/include/FrameLowerer/MirFrameLowerer.h` | `MirFrameLowerer`, `FrameLowererCtx` |
| Descriptors | `EzTriple/include/Descriptors/TargetDesc.h` | `TargetDesc` |
| Descriptors | `EzTriple/include/Descriptors/TargetBinaryDesc.h` | `TargetBinaryDesc`, `TargetObjectFormat` |
| Descriptors | `EzTriple/include/Descriptors/TargetRelocationResolver.h` | `TargetRelocationResolver` |
| Passes | `EzTriple/include/Passes/MirLegalizerPass.h` | `MirLegalizerPass` |
| Passes | `EzTriple/include/Passes/MirAbiLowererPass.h` | `MirAbiLowererPass` |
| Passes | `EzTriple/include/Passes/MirInstructionSelectorPass.h` | `MirInstructionSelectorPass` |
| Passes | `EzTriple/include/Passes/MirRegisterAllocatorPass.h` | `MirRegisterAllocatorPass` |
| Passes | `EzTriple/include/Passes/MirFrameLowererPass.h` | `MirFrameLowererPass` |
| Passes | `EzTriple/include/Passes/MirTargetPeepholePass.h` | `MirTargetPeepholePass` |

