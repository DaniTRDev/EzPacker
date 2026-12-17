#ifndef EZPROTECTOR_PIPELINE_PROTECTION_PHASE_H
#define EZPROTECTOR_PIPELINE_PROTECTION_PHASE_H

#include "EzProtectorCommon.h"

namespace EzProtector
{

/**
 * Execution stage in the EzPacker/EzProtector pipeline where a protection pass runs.
 */
enum class ProtectionPhase : uint8_t
{
    PreSsaMir,      ///< Before SSA construction (e.g. function attribute/annotation filtering).
    PostSsaMir,     ///< On SSA MIR (MBA, CFF, opaque predicates, constant/string encryption).
    PreLoweringMir, ///< Just before EzTriple lowering (code virtualization, anti-debug probes).
    PostEmitSection,///< On finalized CodeSection buffers (integrity digests, section encryption).
    PostLinkBinary  ///< Post-link binary patching (PE/ELF header hardening, packer stubs).
};

/**
 * Returns a human-readable name for a ProtectionPhase.
 */
EZPROTECTOR_API std::string_view toString(ProtectionPhase phase) noexcept;

} // namespace EzProtector

#endif // EZPROTECTOR_PIPELINE_PROTECTION_PHASE_H
