#include "Core/ProtectionPolicy.h"
#include <algorithm>
#include <cctype>

namespace EzProtector
{

ProtectionPolicy ProtectionPolicy::fromPreset(ProtectionLevel level, uint64_t seedValue)
{
    ProtectionPolicy policy;
    policy.level = level;
    policy.seed = seedValue;

    switch (level)
    {
    case ProtectionLevel::None:
        break;

    case ProtectionLevel::Light:
        policy.obfuscation.enableMba = true;
        policy.obfuscation.mbaDepth = 1;
        policy.obfuscation.enableNonLinearMba = true;
        policy.obfuscation.enableInstructionMutation = true;
        policy.obfuscation.mutationRate = 0.20;
        policy.obfuscation.enableConstantEncryption = true;
        policy.integrity.enabled = true;
        policy.integrity.algorithm = ChecksumAlgorithm::Crc32c;
        policy.integrity.protectTextSection = true;
        policy.integrity.guardDensity = 0.10;
        break;

    case ProtectionLevel::Balanced:
    case ProtectionLevel::Custom:
        policy.obfuscation.enableMba = true;
        policy.obfuscation.mbaDepth = 2;
        policy.obfuscation.enableNonLinearMba = true;
        policy.obfuscation.enableControlFlowFlattening = true;
        policy.obfuscation.cffProbability = 0.50;
        policy.obfuscation.enableOpaquePredicates = true;
        policy.obfuscation.enableBiOpaquePredicates = true;
        policy.obfuscation.enableInstructionMutation = true;
        policy.obfuscation.mutationRate = 0.35;
        policy.obfuscation.enableConstantEncryption = true;
        policy.obfuscation.enableStringEncryption = true;
        policy.virtualization.enabled = true;
        policy.virtualization.vmProfile = VmProfile::Fast;
        policy.virtualization.vmKind = VmArchitectureKind::RegisterBased;
        policy.virtualization.randomizeOpcodes = true;
        policy.virtualization.maxVirtualizedFunctions = 8;
        policy.memory.profile = MemoryProtectionProfile::StaticWxAcg;
        policy.memory.strictAcg = true;
        policy.memory.enableZeroResidentTraps = true;
        policy.memory.enableAntiDumpHygiene = true;
        policy.imports.enablePrologueScan = true;
        policy.imports.enableIndirectSyscalls = true;
        policy.integrity.enabled = true;
        policy.integrity.algorithm = ChecksumAlgorithm::Crc32c;
        policy.integrity.tamperAction = TamperAction::Trap;
        policy.integrity.protectTextSection = true;
        policy.integrity.protectRodataSection = true;
        policy.integrity.guardDensity = 0.25;
        policy.integrity.enableGuardNetwork = true;
        policy.integrity.enablePeNormalization = true;
        policy.integrity.enableStackAuditing = true;
        policy.antiDebug.enabled = true;
        policy.antiDebug.enableDebuggerPresenceCheck = true;
        policy.antiDebug.enableDbiDetection = true;
        policy.antiDebug.enterpriseToleranceMode = true;
        break;

    case ProtectionLevel::Maximum:
        policy.obfuscation.enableMba = true;
        policy.obfuscation.mbaDepth = 3;
        policy.obfuscation.enableNonLinearMba = true;
        policy.obfuscation.enableControlFlowFlattening = true;
        policy.obfuscation.cffProbability = 0.85;
        policy.obfuscation.enableOpaquePredicates = true;
        policy.obfuscation.enableBiOpaquePredicates = true;
        policy.obfuscation.enableSvpAntiDse = true;
        policy.obfuscation.svpLoopCount = 3;
        policy.obfuscation.enableInstructionMutation = true;
        policy.obfuscation.mutationRate = 0.50;
        policy.obfuscation.enableAntiDisassembly = true;
        policy.obfuscation.enableConstantEncryption = true;
        policy.obfuscation.enableStringEncryption = true;
        policy.virtualization.enabled = true;
        policy.virtualization.vmProfile = VmProfile::Ultra;
        policy.virtualization.vmKind = VmArchitectureKind::Hybrid;
        policy.virtualization.randomizeOpcodes = true;
        policy.virtualization.enableHandlerMutation = true;
        policy.virtualization.preVirtualizationObfuscation = true;
        policy.virtualization.maxVirtualizedFunctions = 64;
        policy.memory.profile = MemoryProtectionProfile::StaticWxAcg;
        policy.memory.strictAcg = true;
        policy.memory.enableImageRemap = true;
        policy.memory.enableZeroResidentTraps = true;
        policy.memory.enableDeadFunctionTraps = true;
        policy.memory.enableAntiDumpHygiene = true;
        policy.memory.enablePolymorphicStateSdk = true;
        policy.imports.enableIatElimination = true;
        policy.imports.enableInVmApiDispatch = true;
        policy.imports.enablePrologueScan = true;
        policy.imports.enableNtdllTextCrossCheck = true;
        policy.imports.enableSyscallProvenance = true;
        policy.imports.enableIndirectSyscalls = true;
        policy.integrity.enabled = true;
        policy.integrity.algorithm = ChecksumAlgorithm::Crc32c;
        policy.integrity.tamperAction = TamperAction::SilentCorrupt;
        policy.integrity.protectTextSection = true;
        policy.integrity.protectRodataSection = true;
        policy.integrity.enableSectionEncryption = true;
        policy.integrity.guardDensity = 0.75;
        policy.integrity.enableGuardNetwork = true;
        policy.integrity.enablePeNormalization = true;
        policy.integrity.enableVtableAuditing = true;
        policy.integrity.enableCodeEntangledIntegrity = true;
        policy.integrity.enableStackAuditing = true;
        policy.integrity.enableVehCallerAudit = true;
        policy.integrity.enableSingleStepProbe = true;
        policy.integrity.enableDelayedTamperResponse = true;
        policy.integrity.enableExternalTelemetry = true;
        policy.antiDebug.enabled = true;
        policy.antiDebug.enableDebuggerPresenceCheck = true;
        policy.antiDebug.enableTimingCheck = true;
        policy.antiDebug.enableAntiDump = true;
        policy.antiDebug.enableImportHiding = true;
        policy.antiDebug.enableDbiDetection = true;
        policy.antiDebug.enterpriseToleranceMode = true;
        break;
    }

    return policy;
}

std::optional<ProtectionLevel> ProtectionPolicy::parseLevel(std::string_view name) noexcept
{
    auto eqIgnoreCase = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size())
        {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i)
        {
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            {
                return false;
            }
        }
        return true;
    };

    if (eqIgnoreCase(name, "none"))
    {
        return ProtectionLevel::None;
    }
    if (eqIgnoreCase(name, "light"))
    {
        return ProtectionLevel::Light;
    }
    if (eqIgnoreCase(name, "balanced"))
    {
        return ProtectionLevel::Balanced;
    }
    if (eqIgnoreCase(name, "maximum") || eqIgnoreCase(name, "max"))
    {
        return ProtectionLevel::Maximum;
    }
    if (eqIgnoreCase(name, "custom"))
    {
        return ProtectionLevel::Custom;
    }
    return std::nullopt;
}

bool ProtectionPolicy::matchesWildcard(std::string_view pattern, std::string_view symbol) noexcept
{
    size_t p = 0;
    size_t s = 0;
    size_t starIdx = std::string_view::npos;
    size_t matchIdx = 0;

    while (s < symbol.size())
    {
        if (p < pattern.size() && pattern[p] == symbol[s])
        {
            ++p;
            ++s;
        }
        else if (p < pattern.size() && pattern[p] == '*')
        {
            starIdx = p++;
            matchIdx = s;
        }
        else if (starIdx != std::string_view::npos)
        {
            p = starIdx + 1;
            s = ++matchIdx;
        }
        else
        {
            return false;
        }
    }

    while (p < pattern.size() && pattern[p] == '*')
    {
        ++p;
    }
    return p == pattern.size();
}

bool ProtectionPolicy::matchesSymbol(std::string_view symbol) const noexcept
{
    for (const auto &rule : rules)
    {
        if (matchesWildcard(rule.pattern, symbol))
        {
            return true;
        }
    }
    return false;
}

std::optional<SymbolProtectionRule> ProtectionPolicy::resolveRuleForSymbol(std::string_view symbol) const
{
    for (const auto &rule : rules)
    {
        if (matchesWildcard(rule.pattern, symbol))
        {
            return rule;
        }
    }
    return std::nullopt;
}

bool ProtectionPolicy::validate(std::vector<std::string> &errors) const
{
    errors.clear();
    if (obfuscation.mbaDepth > 8)
    {
        errors.push_back("obfuscation.mbaDepth must be <= 8");
    }
    if (obfuscation.cffProbability < 0.0 || obfuscation.cffProbability > 1.0)
    {
        errors.push_back("obfuscation.cffProbability must be in [0.0, 1.0]");
    }
    if (integrity.guardDensity < 0.0 || integrity.guardDensity > 1.0)
    {
        errors.push_back("integrity.guardDensity must be in [0.0, 1.0]");
    }
    if (memory.strictAcg && memory.profile == MemoryProtectionProfile::OptInVehPageCrypto)
    {
        errors.push_back("memory.strictAcg cannot be combined with OptInVehPageCrypto");
    }
    if (memory.strictAcg && integrity.enableRepairingGuards)
    {
        errors.push_back("memory.strictAcg cannot be combined with integrity.enableRepairingGuards");
    }
    if (!obfuscation.enforceCetCompatibility)
    {
        errors.push_back("obfuscation.enforceCetCompatibility must remain enabled for Intel CET / AMD Shadow Stack compliance");
    }
    if (virtualization.nestingDepth < 1 || virtualization.nestingDepth > 2)
    {
        errors.push_back("virtualization.nestingDepth must be 1 or 2");
    }
    for (const auto &rule : rules)
    {
        if (rule.pattern.empty())
        {
            errors.push_back("SymbolProtectionRule.pattern must not be empty");
        }
    }
    return errors.empty();
}

} // namespace EzProtector
