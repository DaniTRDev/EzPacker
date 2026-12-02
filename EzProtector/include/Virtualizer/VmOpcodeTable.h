#ifndef EZPROTECTOR_VIRTUALIZER_VM_OPCODE_TABLE_H
#define EZPROTECTOR_VIRTUALIZER_VM_OPCODE_TABLE_H

#include "Core/DeterministicRng.h"
#include "EzProtectorCommon.h"
#include <array>

namespace EzProtector
{

/**
 * Target-agnostic canonical virtual machine instructions lowered from MIR.
 */
enum class VmCanonicalOp : uint8_t
{
    Nop = 0,
    PushImm,
    LoadLocal,
    StoreLocal,
    Add,
    Sub,
    Xor,
    And,
    Or,
    Not,
    Shl,
    Cmp,
    Jump,
    JumpIfZero,
    CallNative,
    CheckIntegrity,
    Ret,
    Trap,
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

  private:
    std::array<uint8_t, kOpCount> m_encodeMap{};
    std::array<std::optional<VmCanonicalOp>, 256> m_decodeMap{};
    uint64_t m_rollingKeySeed{ 0 };
};

} // namespace EzProtector

#endif // EZPROTECTOR_VIRTUALIZER_VM_OPCODE_TABLE_H
