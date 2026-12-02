#ifndef EZPROTECTOR_VIRTUALIZER_VM_OPCODE_TABLE_H
#define EZPROTECTOR_VIRTUALIZER_VM_OPCODE_TABLE_H

#include "Core/DeterministicRng.h"
#include "EzProtectorCommon.h"
#include <array>

namespace EzProtector
{

/**
 * Target-agnostic canonical virtual machine instructions covering the full HighLevel MIR ISA.
 */
enum class VmCanonicalOp : uint8_t
{
    // Core / Stack / SSA
    Nop = 0,
    PushImm,
    LoadLocal,
    StoreLocal,
    Dup,
    Pop,
    SetPrevBlock,
    PhiSelect,
    Select,
    MergeValues,
    UnmergeValues,

    // Memory & Stack Frame
    Alloc,
    Dalloc,
    Load,
    Store,
    PushMem,
    PopMem,
    MovAddr,

    // Integer Arithmetic
    Add,
    Sub,
    Mul,
    Imul,
    Div,
    Idiv,
    Rem,
    Irem,
    Uaddo,
    Uadde,
    Usubo,
    Usube,
    Umulh,
    Smulh,

    // Floating-Point Arithmetic
    Fadd,
    Fsub,
    Fmul,
    Fdiv,

    // Bitwise
    And,
    Or,
    Xor,
    Not,
    Shl,
    Shr,
    Sar,

    // Comparisons
    CmpEq,
    CmpNe,
    CmpSlt,
    CmpSle,
    CmpSgt,
    CmpSge,
    CmpUlt,
    CmpUle,
    CmpUgt,
    CmpUge,
    Fcmp,

    // Control Flow & Exceptions
    Jump,
    JumpIfZero,
    JumpIfNonZero,
    CallNative,
    Ret,
    TryEnter,
    TryLeave,
    CatchLand,
    ThrowExc,

    // Type Casting & Conversions
    Trunc,
    Zext,
    Sext,
    FpExt,
    FpTrunc,
    SiToFp,
    FpToSi,
    Bitcast,

    // System & Security
    Syscall,
    Halt,
    CheckIntegrity,
    Trap,

    // Vector / SIMD
    Vadd,
    Vsub,
    Vmul,
    Vdiv,
    Vneg,
    Vand,
    Vor,
    Vxor,
    Vnot,
    Vandn,
    Vmin,
    Vmax,
    Vhadd,
    Vhsub,
    Vload,
    Vstore,
    Vshuffle,
    Vextract,
    Vinsert,
    Vbroadcast,

    Count
};

/**
 * Polymorphic per-build bijective mapping between canonical VM operations
 * and randomized 8-bit bytecode opcodes.
 */
class EZPROTECTOR_API VmOpcodeTable
{
  public:
    static constexpr size_t kOpCount = static_cast<size_t>(VmCanonicalOp::Count);

    /**
     * Generates a deterministic opcode bijection using the supplied RNG.
     * When randomize is false, assigns identity opcodes [0 .. kOpCount-1].
     */
    static VmOpcodeTable generate(DeterministicRng &rng, bool randomize = true);

    /**
     * Encodes a canonical VM operation into its 8-bit bytecode opcode.
     */
    uint8_t encode(VmCanonicalOp op) const noexcept;

    /**
     * Decodes an 8-bit bytecode opcode back to its canonical VM operation, if mapped.
     */
    std::optional<VmCanonicalOp> decode(uint8_t byteOpcode) const noexcept;

    /**
     * Returns the per-table rolling key seed used for bytecode stream whitening.
     */
    uint64_t getRollingKeySeed() const noexcept { return m_rollingKeySeed; }

    /**
     * Exports a 256-entry decode table mapping randomized byte opcodes to
     * canonical uint8_t opcode IDs (or 0xFF for unmapped slots) for EzProtectorRuntime.
     */
    void exportDecodeTable(std::array<uint8_t, 256> &out) const noexcept;

  private:
    std::array<uint8_t, kOpCount> m_encodeMap{};
    std::array<std::optional<VmCanonicalOp>, 256> m_decodeMap{};
    uint64_t m_rollingKeySeed{ 0 };
};

} // namespace EzProtector

#endif // EZPROTECTOR_VIRTUALIZER_VM_OPCODE_TABLE_H
