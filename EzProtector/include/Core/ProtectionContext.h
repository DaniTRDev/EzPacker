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

    void setVmOpcodeTable(VmOpcodeTable table) noexcept { m_vmOpcodeTable = std::move(table); }
    const std::optional<VmOpcodeTable> &getVmOpcodeTable() const noexcept { return m_vmOpcodeTable; }

    DiagnosticCollector *getDiagCollector() const noexcept { return m_diagCollector; }
    std::pmr::memory_resource *getArena() const noexcept { return m_arena; }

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
    std::optional<VmOpcodeTable> m_vmOpcodeTable;
    DiagnosticCollector *m_diagCollector{ nullptr };
    std::pmr::memory_resource *m_arena{ nullptr };
};

} // namespace EzProtector

#endif // EZPROTECTOR_CORE_PROTECTION_CONTEXT_H
