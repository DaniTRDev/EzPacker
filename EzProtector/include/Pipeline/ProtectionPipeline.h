#ifndef EZPROTECTOR_PIPELINE_PROTECTION_PIPELINE_H
#define EZPROTECTOR_PIPELINE_PROTECTION_PIPELINE_H

#include "Core/ProtectionContext.h"
#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Topologically ordered orchestrator for EzProtector passes.
 * Resolves pass dependencies within and across ProtectionPhase boundaries,
 * detects cycles/missing dependencies, and records per-pass telemetry.
 */
class EZPROTECTOR_API ProtectionPipeline
{
  public:
    /**
     * Adds a pass to the pipeline.
     */
    void addPass(std::unique_ptr<IProtectionPass> pass);

    /**
     * Resolves pass dependencies and sorts passes by (ProtectionPhase, topological order).
     * Returns false and populates errorOut if a missing dependency or cycle is detected.
     */
    bool buildSchedule(std::string &errorOut);

    /**
     * Returns the resolved execution order (available after buildSchedule()).
     */
    const std::vector<IProtectionPass *> &getScheduledPasses() const noexcept { return m_schedule; }

    /**
     * Executes all scheduled MIR-phase passes over the given MirBuilderContext.
     */
    bool executeOnMir(MirBuilderContext &mir, ProtectionContext &ctx);

    /**
     * Executes all scheduled PostEmitSection passes over the given CodeSection span.
     */
    bool executeOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx);

  private:
    std::vector<std::unique_ptr<IProtectionPass>> m_ownedPasses;
    std::vector<IProtectionPass *> m_schedule;
};

} // namespace EzProtector

#endif // EZPROTECTOR_PIPELINE_PROTECTION_PIPELINE_H
