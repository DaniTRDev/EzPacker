#ifndef EZTARGETS_RISCV64_TARGET_INSTRUCTION_SELECTOR_H
#define EZTARGETS_RISCV64_TARGET_INSTRUCTION_SELECTOR_H

#include <riscv64InstructionSelector.h>
#include <string_view>

class MirRegisterClass;
class MirBlock;
class MirType;

namespace EzTargets::RiscV64
{

/**
 * RISC-V 64 instruction selector layered on top of generated riscv64InstructionSelector,
 * overriding select() for control flow, calls, comparisons, memory, PHI and data moves.
 */
class RiscV64TargetInstructionSelector : public riscv64InstructionSelector
{
  public:
    explicit RiscV64TargetInstructionSelector(TargetDesc *targetDesc);

    bool select(MirBuilderContext *ctx, MirInstruction *inst) override;

  private:
    bool selectJMP(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectBR_COND(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectCALL(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectCMP(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectLOAD(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectSTORE(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectPHI(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectMOV(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectTRY(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectPUSH_REGS(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectPOP_REGS(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectTRUNC(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectZEXT(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectSEXT(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectSELECT(MirBuilderContext *ctx, MirInstruction *inst);
    bool trySelectBitmanip(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectRET(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectFCMP(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVectorALU(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVNEG(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVNOT(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVANDN(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVBROADCAST(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVEXTRACT(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVINSERT(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVSHUFFLE(MirBuilderContext *ctx, MirInstruction *inst);
    void emitVsetvlIfNeeded(MirBuilderContext *ctx, MirInstruction *inst, MirType *vecType, bool tailUndisturbed = false);

    TargetDesc *m_targetDesc{ nullptr };
    MirBlock *m_lastVsetBlock{ nullptr };
    uint32_t m_lastVl{ 0 };
    uint32_t m_lastVtype{ 0 };
    bool m_hasValidVtype{ false };
};

} // namespace EzTargets::RiscV64

#endif // EZTARGETS_RISCV64_TARGET_INSTRUCTION_SELECTOR_H
