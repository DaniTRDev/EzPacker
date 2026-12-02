#ifndef EZPROTECTOR_INTEGRITY_INTEGRITY_ENGINE_H
#define EZPROTECTOR_INTEGRITY_INTEGRITY_ENGINE_H

#include "Core/ProtectionPolicy.h"
#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Pure checksum/digest primitives for section and region integrity verification.
 */
class EZPROTECTOR_API IntegrityEngine
{
  public:
    /**
     * Computes standard Castagnoli CRC32C (polynomial 0x82F63B78).
     * Test vector: "123456789" -> 0xE3069283.
     */
    static uint32_t computeCrc32c(std::span<const uint8_t> data) noexcept;

    /**
     * Computes 64-bit FNV-1a hash (offset basis 14695981039346656037, prime 10995111628211).
     */
    static uint64_t computeFnv1a64(std::span<const uint8_t> data) noexcept;

    /**
     * Dispatches digest computation based on the configured ChecksumAlgorithm.
     */
    static uint64_t computeDigest(ChecksumAlgorithm algo, std::span<const uint8_t> data) noexcept;
};

/**
 * Post-emission pass that hashes finalized CodeSection buffers (.text, .rodata/.rdata)
 * and records IntegrityRegionRecord entries into ProtectionContext.
 */
class EZPROTECTOR_API IntegrityManifestPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "integrity.manifest"; }
    std::string_view getName() const noexcept override { return "Section Integrity Manifest"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostEmitSection; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override { return policy.integrity.enabled; }

    ProtectionPassResult runOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_INTEGRITY_INTEGRITY_ENGINE_H
