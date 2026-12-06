#ifndef EZTARGETS_X86_64_ELF_BINARY_DESC_H
#define EZTARGETS_X86_64_ELF_BINARY_DESC_H

#include "EzTargetsX86_64Common.h"
#include "Descriptors/BasicBinaryDesc.h"

namespace EzTargets::X86_64
{

/**
 * System V x86-64 (ELF) binary descriptor. Optionally configured for position-independent code.
 */
class X86_64ElfBinaryDesc : public EzTriple::BasicBinaryDesc
{
  public:
    /**
     * Creates the descriptor.
     * @param alloc Memory resource backing the section table.
     * @param isPic Enables position-independent code generation when true.
     */
    explicit X86_64ElfBinaryDesc(std::pmr::memory_resource *alloc, bool isPic = false);
    ~X86_64ElfBinaryDesc() override = default;

    /// Identifier used to register and look up this descriptor.
    const char *getName() const override { return "x86_64-elf"; }

    /// Reports the ELF object container format.
    TargetObjectFormat getObjectFormat() const override { return TargetObjectFormat::ELF; }

    /// ELF e_machine = EM_X86_64 (62).
    uint16_t getObjectMachineId() const override { return 62; }

    /// x86-64 NOP padding byte.
    uint8_t getTextPadByte() const override { return 0x90; }

    /// Maps target-agnostic relocation kinds to R_X86_64_* types.
    uint32_t mapObjectRelocationType(TargetCodeRelocationType type) const override
    {
        switch (type)
        {
            case TargetCodeRelocationType::Absolute64:
                return 1; // R_X86_64_64
            case TargetCodeRelocationType::Absolute32:
                return 10; // R_X86_64_32
            case TargetCodeRelocationType::PCRel32:
                return 2; // R_X86_64_PC32
            case TargetCodeRelocationType::BranchRel32:
            case TargetCodeRelocationType::PLTRel32:
                return 4; // R_X86_64_PLT32
            case TargetCodeRelocationType::GOTPCREL:
                return 9; // R_X86_64_GOTPCREL
            default:
                return 0; // R_X86_64_NONE
        }
    }

    /// Creates the concrete ELF sections and wires them into m_sections.
    void initialize() override;
};

} // namespace EzTargets::X86_64

#endif // EZTARGETS_X86_64_ELF_BINARY_DESC_H
