#ifndef EZTARGETS_X86_64_COFF_BINARY_DESC_H
#define EZTARGETS_X86_64_COFF_BINARY_DESC_H

#include "EzTargetsX86_64Common.h"
#include "Descriptors/BasicBinaryDesc.h"

namespace EzTargets::X86_64
{

/**
 * Windows x64 (COFF) binary descriptor. Code is non-PIC and uses the small code model.
 */
class X86_64CoffBinaryDesc : public EzTriple::BasicBinaryDesc
{
  public:
    /**
     * Creates the descriptor, allocating its section table from the provided memory resource.
     */
    explicit X86_64CoffBinaryDesc(std::pmr::memory_resource *alloc);
    ~X86_64CoffBinaryDesc() override = default;

    /// Identifier used to register and look up this descriptor.
    const char *getName() const override { return "x86_64-coff"; }

    /// Reports the COFF object container format.
    TargetObjectFormat getObjectFormat() const override { return TargetObjectFormat::COFF; }

    /// COFF Machine = IMAGE_FILE_MACHINE_AMD64 (0x8664).
    uint16_t getObjectMachineId() const override { return 0x8664; }

    /// x86-64 NOP padding byte.
    uint8_t getTextPadByte() const override { return 0x90; }

    /// Maps target-agnostic relocation kinds to IMAGE_REL_AMD64_* types.
    uint32_t mapObjectRelocationType(TargetCodeRelocationType type) const override
    {
        switch (type)
        {
            case TargetCodeRelocationType::Absolute64:
                return 0x0001; // IMAGE_REL_AMD64_ADDR64
            case TargetCodeRelocationType::Absolute32:
                return 0x0002; // IMAGE_REL_AMD64_ADDR32
            case TargetCodeRelocationType::PCRel32:
            case TargetCodeRelocationType::BranchRel32:
            case TargetCodeRelocationType::PLTRel32:
            case TargetCodeRelocationType::GOTPCREL:
                return 0x0004; // IMAGE_REL_AMD64_REL32
            case TargetCodeRelocationType::SectionIdx16:
                return 0x000A; // IMAGE_REL_AMD64_SECTION
            case TargetCodeRelocationType::SecRel32:
                return 0x000B; // IMAGE_REL_AMD64_SECREL
            default:
                return 0;
        }
    }

    /// Creates the concrete COFF sections and wires them into m_sections.
    void initialize() override;
};

} // namespace EzTargets::X86_64

#endif // EZTARGETS_X86_64_COFF_BINARY_DESC_H
