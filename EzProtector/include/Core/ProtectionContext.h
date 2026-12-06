#ifndef EZPROTECTOR_CORE_PROTECTION_CONTEXT_H
#define EZPROTECTOR_CORE_PROTECTION_CONTEXT_H

#include "Core/DeterministicRng.h"
#include "Core/ProtectionDebugInfo.h"
#include "Core/ProtectionPolicy.h"
#include "Core/ProtectionTelemetry.h"
#include "EzProtectorCommon.h"
#include "Target/IPlatformBackend.h"
#include "Target/TargetPlatformSpec.h"
#include "Virtualizer/VmBytecodeEngine.h"

enum class SectionType : uint8_t;

class DiagnosticCollector;

namespace EzProtector
{
class ITargetSecurityHooks;

/**
 * Metadata for a protected binary region registered for runtime integrity verification.
 */
struct IntegrityRegionRecord
{
    std::string sectionName;
    SectionType sectionType{};
    uint64_t offset{ 0 };
    uint64_t size{ 0 };
    ChecksumAlgorithm algorithm{ ChecksumAlgorithm::Crc32c };
    uint64_t expectedDigest{ 0 };
    TamperAction tamperAction{ TamperAction::Trap };
};

/**
 * Metadata for a CodeSection encrypted in-place by SectionEncryptionPass.
 */
struct EncryptedSectionRecord
{
    std::string sectionName;
    SectionType sectionType{};
    uint64_t keySeed{ 0 };
    uint64_t size{ 0 };
    uint64_t plaintextDigest{ 0 };
    uint64_t ciphertextDigest{ 0 };
};

/**
 * Plan entry for a function selected for polymorphic VM virtualization.
 */
struct VirtualizedFunctionPlan
{
    std::string functionName;
    size_t blockCount{ 0 };
    size_t estimatedBytecodeBytes{ 0 };
    VmArchitectureKind vmKind{ VmArchitectureKind::RegisterBased };
    VmProfile vmProfile{ VmProfile::Fast };
};

/**
 * Per-function protection analysis tag populated by HotLoopExclusionPass and ObfuscationPlannerPass.
 */
struct FunctionProtectionTag
{
    std::string functionName;
    bool isHotLoop{ false };
    uint32_t maxLoopDepth{ 0 };
    bool forceVirtualize{ false };
    bool excludeVirtualize{ false };
    VmProfile preferredVmProfile{ VmProfile::Fast };
};

/**
 * Interlocking guard network node record emitted by GuardNetworkPass (REQ-INT-01).
 */
struct GuardNodeRecord
{
    uint32_t guardId{ 0 };
    std::string sectionName;
    uint64_t offset{ 0 };
    uint64_t size{ 0 };
    uint64_t maskedDigest{ 0 };
    uint64_t maskSeed{ 0 };
    std::vector<uint32_t> peerGuardIds;
    std::vector<uint8_t> encryptedRepairPatch;
};

/**
 * Polymorphic encrypted string literal metadata (REQ-OBF-06).
 */
struct EncryptedStringRecord
{
    std::string symbolName;
    uint64_t keySeed{ 0 };
    uint8_t cipherId{ 0 };
    size_t length{ 0 };
};

/**
 * Zero-resident or dead-function trap region metadata (REQ-MEM-03).
 */
struct TrapRegionRecord
{
    std::string name;
    uint64_t size{ 0 };
    bool isDeadFunctionTrap{ false };
};

/**
 * Hashed import descriptor for in-VM API dispatch (REQ-IMP-01).
 */
struct ImportHashRecord
{
    std::string moduleName;
    std::string symbolName;
    uint64_t fnv64Hash{ 0 };
};

/**
 * Registered C++ vtable CRC auditing descriptor (REQ-INT-01).
 */
struct VtableAuditRecord
{
    std::string className;
    uint32_t slotCount{ 0 };
    uint32_t maskedCrc32c{ 0 };
    uint32_t mask{ 0 };
};

/**
 * Central state object passed through all EzProtector pipeline passes.
 * Owns the target specification, active policy, deterministic RNG, platform backend,
 * telemetry, integrity manifest, and virtualization plan.
 */
class EZPROTECTOR_API ProtectionContext
{
  public:
    ProtectionContext(TargetPlatformSpec target,
                      ProtectionPolicy policy,
                      DiagnosticCollector *diagCollector = nullptr,
                      std::pmr::memory_resource *arena = nullptr);

    const TargetPlatformSpec &getTarget() const noexcept { return m_target; }
    const ProtectionPolicy &getPolicy() const noexcept { return m_policy; }
    ProtectionPolicy &getMutablePolicy() noexcept { return m_policy; }

    DeterministicRng &getRng() noexcept { return m_rng; }
    const DeterministicRng &getRng() const noexcept { return m_rng; }

    IPlatformBackend *getPlatformBackend() const noexcept { return m_platformBackend.get(); }
    ProtectionTelemetry &getTelemetry() noexcept { return m_telemetry; }
    const ProtectionTelemetry &getTelemetry() const noexcept { return m_telemetry; }

    ProtectionDebugInfo &getDebugInfo() noexcept { return m_debugInfo; }
    const ProtectionDebugInfo &getDebugInfo() const noexcept { return m_debugInfo; }

    std::vector<IntegrityRegionRecord> &getIntegrityManifest() noexcept { return m_integrityManifest; }
    const std::vector<IntegrityRegionRecord> &getIntegrityManifest() const noexcept { return m_integrityManifest; }

    std::vector<EncryptedSectionRecord> &getEncryptedSections() noexcept { return m_encryptedSections; }
    const std::vector<EncryptedSectionRecord> &getEncryptedSections() const noexcept { return m_encryptedSections; }

    std::vector<VirtualizedFunctionPlan> &getVirtualizationPlans() noexcept { return m_virtualizationPlans; }
    const std::vector<VirtualizedFunctionPlan> &getVirtualizationPlans() const noexcept
    {
        return m_virtualizationPlans;
    }

    std::vector<VmBytecodeModule> &getVirtualizedModules() noexcept { return m_virtualizedModules; }
    const std::vector<VmBytecodeModule> &getVirtualizedModules() const noexcept { return m_virtualizedModules; }

    std::vector<FunctionProtectionTag> &getFunctionTags() noexcept { return m_functionTags; }
    const std::vector<FunctionProtectionTag> &getFunctionTags() const noexcept { return m_functionTags; }
    const FunctionProtectionTag *findFunctionTag(std::string_view name) const noexcept;

    std::vector<GuardNodeRecord> &getGuardNodes() noexcept { return m_guardNodes; }
    const std::vector<GuardNodeRecord> &getGuardNodes() const noexcept { return m_guardNodes; }

    std::vector<EncryptedStringRecord> &getEncryptedStrings() noexcept { return m_encryptedStrings; }
    const std::vector<EncryptedStringRecord> &getEncryptedStrings() const noexcept { return m_encryptedStrings; }

    std::vector<TrapRegionRecord> &getTrapRegions() noexcept { return m_trapRegions; }
    const std::vector<TrapRegionRecord> &getTrapRegions() const noexcept { return m_trapRegions; }

    std::vector<ImportHashRecord> &getImportHashes() noexcept { return m_importHashes; }
    const std::vector<ImportHashRecord> &getImportHashes() const noexcept { return m_importHashes; }

    std::vector<VtableAuditRecord> &getVtableAudits() noexcept { return m_vtableAudits; }
    const std::vector<VtableAuditRecord> &getVtableAudits() const noexcept { return m_vtableAudits; }

    void setVmOpcodeTable(VmOpcodeTable table) noexcept { m_vmOpcodeTable = std::move(table); }
    const std::optional<VmOpcodeTable> &getVmOpcodeTable() const noexcept { return m_vmOpcodeTable; }

    DiagnosticCollector *getDiagCollector() const noexcept { return m_diagCollector; }
    std::pmr::memory_resource *getArena() const noexcept { return m_arena; }

    void setTargetSecurityHooks(const ITargetSecurityHooks *hooks) noexcept { m_securityHooks = hooks; }
    const ITargetSecurityHooks *getTargetSecurityHooks() const noexcept { return m_securityHooks; }

  private:
    TargetPlatformSpec m_target;
    ProtectionPolicy m_policy;
    DeterministicRng m_rng;
    std::unique_ptr<IPlatformBackend> m_platformBackend;
    ProtectionTelemetry m_telemetry;
    ProtectionDebugInfo m_debugInfo;
    std::vector<IntegrityRegionRecord> m_integrityManifest;
    std::vector<EncryptedSectionRecord> m_encryptedSections;
    std::vector<VirtualizedFunctionPlan> m_virtualizationPlans;
    std::vector<VmBytecodeModule> m_virtualizedModules;
    std::vector<FunctionProtectionTag> m_functionTags;
    std::vector<GuardNodeRecord> m_guardNodes;
    std::vector<EncryptedStringRecord> m_encryptedStrings;
    std::vector<TrapRegionRecord> m_trapRegions;
    std::vector<ImportHashRecord> m_importHashes;
    std::vector<VtableAuditRecord> m_vtableAudits;
    std::optional<VmOpcodeTable> m_vmOpcodeTable;
    DiagnosticCollector *m_diagCollector{ nullptr };
    std::pmr::memory_resource *m_arena{ nullptr };
    const ITargetSecurityHooks *m_securityHooks{ nullptr };
};

} // namespace EzProtector

#endif // EZPROTECTOR_CORE_PROTECTION_CONTEXT_H
