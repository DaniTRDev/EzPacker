#ifndef EZPROTECTOR_VIRTUALIZER_VM_BYTECODE_ENGINE_H
#define EZPROTECTOR_VIRTUALIZER_VM_BYTECODE_ENGINE_H

#include "Core/ProtectionDebugInfo.h"
#include "Core/ProtectionPolicy.h"
#include "EzProtectorCommon.h"
#include "Virtualizer/VmOpcodeTable.h"
#include <array>
#include <bit>

class MirBuilderContext;
class MirFunction;

namespace EzProtector
{

/**
 * Unified 256-bit-capable VM value supporting 8/16/32/64-bit integers,
 * IEEE-754 floats (f32/f64), pointers, and SIMD vectors.
 */
struct EZPROTECTOR_API VmValue
{
    std::array<uint64_t, 4> lanes{ 0, 0, 0, 0 };
    uint16_t bitWidth{ 64 };
    uint8_t laneCount{ 1 };
    bool isFloat{ false };

    static VmValue fromU64(uint64_t v, uint16_t bits = 64) noexcept
    {
        VmValue val;
        val.lanes[0] = v;
        val.bitWidth = bits;
        val.laneCount = 1;
        val.isFloat = false;
        return val;
    }

    static VmValue fromF32(float f) noexcept
    {
        VmValue val;
        val.lanes[0] = static_cast<uint64_t>(std::bit_cast<uint32_t>(f));
        val.bitWidth = 32;
        val.laneCount = 1;
        val.isFloat = true;
        return val;
    }

    static VmValue fromF64(double d) noexcept
    {
        VmValue val;
        val.lanes[0] = std::bit_cast<uint64_t>(d);
        val.bitWidth = 64;
        val.laneCount = 1;
        val.isFloat = true;
        return val;
    }

    uint64_t asU64() const noexcept { return lanes[0]; }
    float asF32() const noexcept { return std::bit_cast<float>(static_cast<uint32_t>(lanes[0] & 0xFFFFFFFFULL)); }
    double asF64() const noexcept { return std::bit_cast<double>(lanes[0]); }
};

/**
 * Controls bytecode-level MBA, constant encryption, opaque predicates, and handler mutation
 * applied inside the virtualized bytecode stream.
 */
struct EZPROTECTOR_API VmCompileOptions
{
    bool enableMba{ false };
    uint32_t mbaDepth{ 1 };
    bool enableConstantEncryption{ false };
    bool enableOpaquePredicates{ false };
    bool enableHandlerMutation{ false };
    bool enableDebugInfo{ false };
    uint64_t seed{ 0xE2707EC7ULL };

    static VmCompileOptions fromPolicy(const ProtectionPolicy &policy, uint64_t derivedSeed) noexcept
    {
        VmCompileOptions opts;
        opts.enableMba = policy.obfuscation.enableMba;
        opts.mbaDepth = policy.obfuscation.mbaDepth;
        opts.enableConstantEncryption = policy.obfuscation.enableConstantEncryption;
        opts.enableOpaquePredicates = policy.obfuscation.enableOpaquePredicates;
        opts.enableHandlerMutation = policy.virtualization.enableHandlerMutation;
        opts.enableDebugInfo = policy.enableDebugInfo;
        opts.seed = derivedSeed;
        return opts;
    }
};

/**
 * Exception payload and RTTI metadata raised inside a virtualized function.
 */
struct VmExceptionPayload
{
    VmValue payload;
    uint64_t rttiTypeId{ 0 };
    uint32_t throwPc{ 0 };
};

/**
 * Host environment callbacks for virtualized CALL, SYSCALL, and uncaught exceptions.
 */
struct VmExecutionEnv
{
    using HostCallFn = std::function<VmValue(std::span<const VmValue>)>;
    std::unordered_map<std::string, HostCallFn> hostFunctions;
    std::function<VmValue(const VmValue &)> syscallHandler;
    std::function<void(const VmExceptionPayload &)> uncaughtExceptionHandler;
};

/**
 * Self-contained, integrity-sealed polymorphic VM bytecode module for a virtualized function.
 */
struct VmBytecodeModule
{
    std::string functionName;
    VmProfile vmProfile{ VmProfile::Fast };
    VmArchitectureKind vmKind{ VmArchitectureKind::StackBased };
    std::optional<VmOpcodeTable> opcodeTable;
    uint32_t paramCount{ 0 };
    uint32_t localSlotCount{ 0 };
    uint64_t rollingKeySeed{ 0 };
    uint32_t bytecodeCrc32c{ 0 };
    std::vector<std::string> symbolTable;
    std::vector<uint8_t> encryptedBytecode;
    bool hasObfuscatedBytecode{ false };
    size_t mbaExpansions{ 0 };
    size_t encryptedConstants{ 0 };
    size_t opaquePredicates{ 0 };
    std::vector<VmDebugMapping> debugMappings;

    /**
     * Finds the originating MIR block/instruction for a given VM bytecode PC.
     */
    std::optional<VmDebugMapping> lookupDebugMapping(uint32_t vmPc) const;
};

/**
 * Compiles arbitrary HighLevel MIR functions (multi-block CFGs, PHI, FP, memory,
 * exceptions, calls, and SIMD) into whitened, integrity-sealed polymorphic VM bytecode
 * with integrated MBA, constant encryption, and opaque predicates.
 */
class EZPROTECTOR_API VmBytecodeCompiler
{
  public:
    static std::optional<VmBytecodeModule> compile(const MirFunction &fn,
                                                   const VmOpcodeTable &table,
                                                   std::string &errorOut);

    static std::optional<VmBytecodeModule> compile(const MirFunction &fn,
                                                   const VmOpcodeTable &table,
                                                   const VmCompileOptions &options,
                                                   std::string &errorOut,
                                                   const MirBuilderContext *mirCtx = nullptr);
};

/**
 * Portable reference interpreter executing VmBytecodeModule with pre-execution
 * CRC32C integrity verification and rolling keystream unwhitening.
 */
class EZPROTECTOR_API VmInterpreter
{
  public:
    static bool execute(const VmBytecodeModule &mod,
                        const VmOpcodeTable &table,
                        std::span<const uint64_t> args,
                        uint64_t &resultOut,
                        std::string &errorOut);

    static bool execute(const VmBytecodeModule &mod,
                        const VmOpcodeTable &table,
                        std::span<const VmValue> args,
                        VmValue &resultOut,
                        std::string &errorOut,
                        const VmExecutionEnv &env = {});
};

} // namespace EzProtector

#endif // EZPROTECTOR_VIRTUALIZER_VM_BYTECODE_ENGINE_H
