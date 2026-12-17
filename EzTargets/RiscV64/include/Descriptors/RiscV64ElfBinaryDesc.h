#ifndef EZTARGETS_RISCV64_ELF_BINARY_DESC_H
#define EZTARGETS_RISCV64_ELF_BINARY_DESC_H

#include "EzTargetsRiscV64Common.h"
#include "Descriptors/BasicBinaryDesc.h"

namespace EzTargets::RiscV64
{

/**
 * RISC-V 64-bit (ELF) binary descriptor. Optionally configured for position-independent code.
 */
class RiscV64ElfBinaryDesc : public EzTriple::BasicBinaryDesc
{
  public:
    /**
     * Creates the descriptor.
     * @param alloc Memory resource backing the section table.
     * @param isPic Enables position-independent code generation when true.
     */
    explicit RiscV64ElfBinaryDesc(std::pmr::memory_resource *alloc, bool isPic = false);
    ~RiscV64ElfBinaryDesc() override = default;

    /// Identifier used to register and look up this descriptor.
    const char *getName() const override { return "riscv64-elf"; }

    /// Reports the ELF object container format.
    TargetObjectFormat getObjectFormat() const override { return TargetObjectFormat::ELF; }

    /// ELF e_machine = EM_RISCV (243).
    uint16_t getObjectMachineId() const override { return 243; }

    /// RISC-V 64 zero padding byte.
    uint8_t getTextPadByte() const override { return 0x00; }

    /// Maps target-agnostic relocation kinds to R_RISCV_* types.
    uint32_t mapObjectRelocationType(TargetCodeRelocationType type) const override
    {
        switch (type)
        {
            case TargetCodeRelocationType::Absolute64:
                return 2; // R_RISCV_64
            case TargetCodeRelocationType::Absolute32:
                return 1; // R_RISCV_32
            case TargetCodeRelocationType::PCRel32:
                return 23; // R_RISCV_PCREL_HI20
            case TargetCodeRelocationType::BranchRel32:
                return 17; // R_RISCV_JAL (4-byte JAL instruction)
            case TargetCodeRelocationType::PLTRel32:
                return 19; // R_RISCV_CALL_PLT (8-byte AUIPC+JALR pair)
            case TargetCodeRelocationType::GOTPCREL:
                return 20; // R_RISCV_GOT_HI20
            case TargetCodeRelocationType::AbsHi20:
                return 26; // R_RISCV_HI20
            case TargetCodeRelocationType::AbsLo12:
                return 27; // R_RISCV_LO12_I
            default:
                return 0; // R_RISCV_NONE
        }
    }

    /// RISC-V 64 instructions are 4-byte aligned (no 16-byte x86-style function padding).
    size_t getFunctionAlignment() const override { return 4; }

    /// Creates the concrete ELF sections and wires them into m_sections.
    void initialize() override;
};

} // namespace EzTargets::RiscV64

#endif // EZTARGETS_RISCV64_ELF_BINARY_DESC_H
