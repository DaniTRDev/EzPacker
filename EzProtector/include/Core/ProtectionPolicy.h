#ifndef EZPROTECTOR_CORE_PROTECTION_POLICY_H
#define EZPROTECTOR_CORE_PROTECTION_POLICY_H

#include "EzProtectorCommon.h"

namespace EzProtector
{

/**
 * Overall protection strength preset.
 */
enum class ProtectionLevel : uint8_t
{
    None,
    Light,
    Balanced,
    Maximum,
    Custom
};

/**
 * Digest algorithm used for code/data integrity verification.
 */
enum class ChecksumAlgorithm : uint8_t
{
    Crc32c,
    Fnv1a64,
    SHA256
};

/**
 * Runtime response executed when an integrity check detects tampering.
 */
enum class TamperAction : uint8_t
{
    Trap,
    ExitFailure,
    SilentCorrupt,
    InvokeCallback
};

/**
 * Target-agnostic virtual machine execution model for virtualized functions.
 */
enum class VmArchitectureKind : uint8_t
{
    StackBased,
    RegisterBased,
    Hybrid
};

/**
 * Tiered VM profile controlling performance vs. semantic hardness (REQ-VM-01).
 */
enum class VmProfile : uint8_t
{
    Fast,
    Hardened,
    Ultra
};

/**
 * Memory protection profile separating W^X/ACG-compliant defaults from opt-in VEH page crypto.
 */
enum class MemoryProtectionProfile : uint8_t
{
    StaticWxAcg,
    OptInVehPageCrypto
};

/**
 * Configuration for MIR-level code obfuscation passes.
 */
struct ObfuscationConfig
{
    bool enableMba{ false };
    uint32_t mbaDepth{ 1 };
    bool enableNonLinearMba{ true };
    uint32_t mbaPolyDegree{ 2 };
    bool enablePermutationPoly{ true };
    bool enableMixedWidthMba{ true };
    bool enableControlFlowFlattening{ false };
    double cffProbability{ 0.5 };
    bool enableOpaquePredicates{ false };
    bool enableBiOpaquePredicates{ false };
    bool enableSvpAntiDse{ false };
    uint32_t svpLoopCount{ 3 };
    bool enableInstructionMutation{ false };
    double mutationRate{ 0.35 };
    bool enableAntiDisassembly{ false };
    bool enforceCetCompatibility{ true };
    bool enableConstantEncryption{ false };
    bool enableStringEncryption{ false };
};

/**
 * Configuration for polymorphic code virtualization.
 */
struct VirtualizationConfig
{
    bool enabled{ false };
    VmProfile vmProfile{ VmProfile::Fast };
    VmArchitectureKind vmKind{ VmArchitectureKind::RegisterBased };
    bool randomizeOpcodes{ true };
    bool enableHandlerMutation{ false };
    bool enablePerFunctionOpcodeTables{ true };
    bool enableSuperinstructions{ true };
    uint32_t nestingDepth{ 1 };
    bool preVirtualizationObfuscation{ false };
    uint32_t maxLoopDepthForVirtualization{ 0 };
    bool useHardwareCsprngSeed{ false };
    uint32_t maxVirtualizedFunctions{ 16 };
};

/**
 * Configuration for memory hardening, anti-dumping, and polymorphic state SDK (REQ-MEM-01..05).
 */
struct MemoryHardeningConfig
{
    MemoryProtectionProfile profile{ MemoryProtectionProfile::StaticWxAcg };
    bool strictAcg{ true };
    bool enableImageRemap{ false };
    bool enableZeroResidentTraps{ false };
    bool enableDeadFunctionTraps{ false };
    bool enableAntiDumpHygiene{ false };
    bool enablePolymorphicStateSdk{ false };
    uint32_t vehReencryptIntervalMs{ 250 };
};

/**
 * Configuration for import protection, prologue scanning, and syscall provenance (REQ-IMP-01..03).
 */
struct ImportHardeningConfig
{
    bool enableIatElimination{ false };
    bool enableInVmApiDispatch{ false };
    bool enablePrologueScan{ false };
    bool enableNtdllTextCrossCheck{ false };
    bool enableSyscallProvenance{ false };
    bool enableIndirectSyscalls{ false };
};

/**
 * Configuration for section/region integrity checking and anti-tamper guards.
 */
struct IntegrityConfig
{
    bool enabled{ false };
    ChecksumAlgorithm algorithm{ ChecksumAlgorithm::Crc32c };
    TamperAction tamperAction{ TamperAction::Trap };
    bool protectTextSection{ true };
    bool protectRodataSection{ false };
    bool enableSectionEncryption{ false };
    double guardDensity{ 0.25 };
    bool enableGuardNetwork{ false };
    bool enableRepairingGuards{ false };
    bool enablePeNormalization{ false };
    bool enableVtableAuditing{ false };
    bool enableCodeEntangledIntegrity{ false };
    bool enableStackAuditing{ false };
    bool enableVehCallerAudit{ false };
    bool enableSingleStepProbe{ false };
    bool enableDelayedTamperResponse{ false };
    bool enableExternalTelemetry{ false };
};

/**
 * Configuration for OS-specific anti-debug, anti-DBI, and environment attestation (REQ-ENV-01..02).
 */
struct AntiDebugConfig
{
    bool enabled{ false };
    bool enableDebuggerPresenceCheck{ false };
    bool enableTimingCheck{ false };
    bool enableAntiDump{ false };
    bool enableImportHiding{ false };
    bool enableDbiDetection{ false };
    bool enterpriseToleranceMode{ true };
    uint32_t tamperScoreThreshold{ 70 };
};

/**
 * Per-symbol wildcard rule overriding global protection settings.
 */
struct SymbolProtectionRule
{
    std::string pattern;
    std::optional<ProtectionLevel> overrideLevel;
    bool virtualize{ false };
    bool exclude{ false };
};

/**
 * Declarative policy controlling all EzProtector transformations, virtualization,
 * integrity checks, and anti-debug probes for a build.
 */
struct EZPROTECTOR_API ProtectionPolicy
{
    ProtectionLevel level{ ProtectionLevel::Balanced };
    uint64_t seed{ 0xE2707EC7ULL };
    bool enableDebugInfo{ false };
    ObfuscationConfig obfuscation{};
    VirtualizationConfig virtualization{};
    MemoryHardeningConfig memory{};
    ImportHardeningConfig imports{};
    IntegrityConfig integrity{};
    AntiDebugConfig antiDebug{};
    std::vector<SymbolProtectionRule> rules{};

    /**
     * Builds a policy populated with recommended defaults for the given preset level.
     */
    static ProtectionPolicy fromPreset(ProtectionLevel level, uint64_t seed = 0xE2707EC7ULL);

    /**
     * Parses a preset name ("none", "light", "balanced", "maximum").
     */
    static std::optional<ProtectionLevel> parseLevel(std::string_view name) noexcept;

    /**
     * Returns true if the given symbol matches a wildcard pattern supporting '*' globs.
     */
    static bool matchesWildcard(std::string_view pattern, std::string_view symbol) noexcept;

    /**
     * Returns true if any rule matches the symbol.
     */
    bool matchesSymbol(std::string_view symbol) const noexcept;

    /**
     * Resolves the first matching SymbolProtectionRule for a symbol, if any.
     */
    std::optional<SymbolProtectionRule> resolveRuleForSymbol(std::string_view symbol) const;

    /**
     * Validates configuration bounds and returns false if any errors are found.
     */
    bool validate(std::vector<std::string> &errors) const;
};

} // namespace EzProtector

#endif // EZPROTECTOR_CORE_PROTECTION_POLICY_H
