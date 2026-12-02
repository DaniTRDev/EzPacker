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
    Fnv1a64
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
 * Configuration for MIR-level code obfuscation passes.
 */
struct ObfuscationConfig
{
    bool enableMba{ false };
    uint32_t mbaDepth{ 1 };
    bool enableControlFlowFlattening{ false };
    double cffProbability{ 0.5 };
    bool enableOpaquePredicates{ false };
    bool enableConstantEncryption{ false };
    bool enableStringEncryption{ false };
};

/**
 * Configuration for polymorphic code virtualization.
 */
struct VirtualizationConfig
{
    bool enabled{ false };
    VmArchitectureKind vmKind{ VmArchitectureKind::RegisterBased };
    bool randomizeOpcodes{ true };
    bool enableHandlerMutation{ false };
    uint32_t maxVirtualizedFunctions{ 16 };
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
};

/**
 * Configuration for OS-specific anti-debug, anti-dump, and import-hiding probes.
 */
struct AntiDebugConfig
{
    bool enabled{ false };
    bool enableDebuggerPresenceCheck{ false };
    bool enableTimingCheck{ false };
    bool enableAntiDump{ false };
    bool enableImportHiding{ false };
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
