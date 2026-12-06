#ifndef EZTARGETS_RISCV64_FRAME_LOWERER_H
#define EZTARGETS_RISCV64_FRAME_LOWERER_H

#include "EzTargetsRiscV64Common.h"
#include "FrameLowerer/MirFrameLowerer.h"
#include "Function/MirFunction.h"
#include "Operand/MirRegisterReference.h"
#include "Operand/MirRegisterClass.h"
#include "Operand/MirRegisterBank.h"

namespace EzTargets::RiscV64
{

/**
 * RISC-V 64-bit frame lowerer.
 * Handles LP64D prologue and epilogue generation, static ALLOC stack slot mapping via ADDI64ri,
 * and dynamic stack frame adjustment for DALLOC.
 */
class RiscV64FrameLowerer : public MirFrameLowerer
{
  public:
    RiscV64FrameLowerer() = default;
    ~RiscV64FrameLowerer() override = default;

    void insertPrologue(FrameLowererCtx &ctx) override;
    void insertEpilogue(FrameLowererCtx &ctx) override;
    bool lowerAlloc(FrameLowererCtx &ctx) override;
    bool lowerDAlloc(FrameLowererCtx &ctx) override;

    void populateUnwindSavedRegs(const MirFunction *func,
                                 bool hasFp,
                                 int64_t totalFrameSize,
                                 std::vector<EzCore::Debug::DebugSavedReg> &out) const override
    {
        if (!func || !hasFp)
        {
            return;
        }
        out.push_back({ .regId = 1, .isFpr = false, .cfaOffset = -8 });  // ra
        out.push_back({ .regId = 8, .isFpr = false, .cfaOffset = -16 }); // s0/fp
        int64_t cfaOff = -16 - totalFrameSize;
        for (const MirRegisterRef &regRef : func->getUsedCalleeSavedRegs())
        {
            if (regRef.getId() == 8)
            {
                continue;
            }
            cfaOff -= 16;
            bool isFpr = (regRef.getClass() && regRef.getClass()->getBank() &&
                          std::string_view(regRef.getClass()->getBank()->getName()).find("FPR") !=
                                  std::string_view::npos);
            out.push_back({ .regId = static_cast<uint32_t>(regRef.getId()),
                            .isFpr = isFpr,
                            .cfaOffset = cfaOff });
        }
    }
};

} // namespace EzTargets::RiscV64

#endif // EZTARGETS_RISCV64_FRAME_LOWERER_H
