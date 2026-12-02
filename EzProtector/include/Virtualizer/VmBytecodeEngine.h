#ifndef EZPROTECTOR_VIRTUALIZER_VM_BYTECODE_ENGINE_H
#define EZPROTECTOR_VIRTUALIZER_VM_BYTECODE_ENGINE_H

#include "Core/ProtectionPolicy.h"
#include "EzProtectorCommon.h"
#include "Virtualizer/VmOpcodeTable.h"

class MirFunction;

namespace EzProtector
{

/**
 * Self-contained, integrity-sealed polymorphic VM bytecode module for a virtualized function.
 */
struct VmBytecodeModule
{
    std::string functionName;
    VmArchitectureKind vmKind{ VmArchitectureKind::StackBased };
    uint32_t paramCount{ 0 };
    uint32_t localSlotCount{ 0 };
    uint64_t rollingKeySeed{ 0 };
    uint32_t bytecodeCrc32c{ 0 };
    std::vector<uint8_t> encryptedBytecode;
};

/**
 * Compiles straight-line integer MIR functions (including MBA-obfuscated and
 * constant-encrypted MIR) into whitened, integrity-sealed polymorphic VM bytecode.
 */
class EZPROTECTOR_API VmBytecodeCompiler
{
  public:
    /**
     * Compiles fn into a VmBytecodeModule using the given VmOpcodeTable.
     * Returns std::nullopt and populates errorOut if fn uses unsupported blocks or opcodes.
     */
    static std::optional<VmBytecodeModule> compile(const MirFunction &fn,
                                                   const VmOpcodeTable &table,
                                                   std::string &errorOut);
};

/**
 * Portable reference interpreter executing VmBytecodeModule with pre-execution
 * CRC32C integrity verification and rolling keystream unwhitening.
 */
class EZPROTECTOR_API VmInterpreter
{
  public:
    /**
     * Verifies integrity, decodes, and executes mod with the given arguments.
     * Returns false and populates errorOut on tamper detection or invalid bytecode.
     */
    static bool execute(const VmBytecodeModule &mod,
                        const VmOpcodeTable &table,
                        std::span<const uint64_t> args,
                        uint64_t &resultOut,
                        std::string &errorOut);
};

} // namespace EzProtector

#endif // EZPROTECTOR_VIRTUALIZER_VM_BYTECODE_ENGINE_H
