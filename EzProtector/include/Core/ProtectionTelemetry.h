#ifndef EZPROTECTOR_CORE_PROTECTION_TELEMETRY_H
#define EZPROTECTOR_CORE_PROTECTION_TELEMETRY_H

#include "EzProtectorCommon.h"
#include "Pipeline/ProtectionPhase.h"

namespace EzProtector
{

/**
 * Per-pass execution record captured by ProtectionPipeline.
 */
struct PassTelemetryEntry
{
    std::string passId;
    std::string passName;
    ProtectionPhase phase{ ProtectionPhase::PostSsaMir };
    double durationMs{ 0.0 };
    bool executed{ false };
    bool modified{ false };
    bool succeeded{ true };
    std::string summary;
};

/**
 * Aggregates timing and transformation metrics across all protection passes.
 */
class EZPROTECTOR_API ProtectionTelemetry
{
  public:
    void recordPass(PassTelemetryEntry entry);
    void clear() noexcept;

    const std::vector<PassTelemetryEntry> &getEntries() const noexcept { return m_entries; }
    double getTotalDurationMs() const noexcept;
    size_t getExecutedCount() const noexcept;

    /**
     * Formats a human-readable multi-line report of all recorded passes.
     */
    std::string formatReport() const;

  private:
    std::vector<PassTelemetryEntry> m_entries;
};

} // namespace EzProtector

#endif // EZPROTECTOR_CORE_PROTECTION_TELEMETRY_H
