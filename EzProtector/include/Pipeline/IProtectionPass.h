#ifndef EZPROTECTOR_PIPELINE_IPROTECTION_PASS_H
#define EZPROTECTOR_PIPELINE_IPROTECTION_PASS_H

#include "Core/ProtectionContext.h"
#include "EzProtectorCommon.h"
#include "Pipeline/ProtectionPhase.h"

class MirBuilderContext;
class CodeSection;

namespace EzProtector
{

/**
 * Result bundle returned by an IProtectionPass execution.
 */
struct ProtectionPassResult
{
    bool executed{ false };
    bool modified{ false };
    bool succeeded{ true };
    std::string summary;

    static ProtectionPassResult ok(std::string msg, bool mod = false)
    {
        return ProtectionPassResult{ true, mod, true, std::move(msg) };
    }
    static ProtectionPassResult fail(std::string msg)
    {
        return ProtectionPassResult{ true, false, false, std::move(msg) };
    }
};

/**
 * Target-agnostic interface for all EzProtector security passes (obfuscation,
 * virtualization, integrity manifest generation, anti-debug injection).
 */
class EZPROTECTOR_API IProtectionPass
{
  public:
    virtual ~IProtectionPass() = default;

    /**
     * Stable unique identifier for dependency resolution and CLI listing (e.g. "integrity.manifest").
     */
    virtual std::string_view getId() const noexcept = 0;

    /**
     * Human-readable pass name.
     */
    virtual std::string_view getName() const noexcept = 0;

    /**
     * Pipeline phase in which this pass executes.
     */
    virtual ProtectionPhase getPhase() const noexcept = 0;

    /**
     * IDs of passes that must run before this pass.
     */
    virtual std::vector<std::string_view> getDependencies() const { return {}; }

    /**
     * Returns true if this pass should execute under the given ProtectionPolicy.
     */
    virtual bool isEnabled(const ProtectionPolicy &policy) const noexcept = 0;

    /**
     * Executes the pass on a MIR module (for PreSsaMir, PostSsaMir, PreLoweringMir phases).
     */
    virtual ProtectionPassResult runOnMir(MirBuilderContext & /*mir*/, ProtectionContext & /*ctx*/)
    {
        return {};
    }

    /**
     * Executes the pass on emitted binary sections (for PostEmitSection phase).
     */
    virtual ProtectionPassResult runOnSections(std::span<CodeSection *> /*sections*/, ProtectionContext & /*ctx*/)
    {
        return {};
    }
};

} // namespace EzProtector

#endif // EZPROTECTOR_PIPELINE_IPROTECTION_PASS_H
