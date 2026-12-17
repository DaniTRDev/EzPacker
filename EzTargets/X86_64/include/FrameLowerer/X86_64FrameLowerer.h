#ifndef EZTARGETS_X86_64_FRAME_LOWERER_H
#define EZTARGETS_X86_64_FRAME_LOWERER_H

#include "EzTargetsX86_64Common.h"
#include "FrameLowerer/MirFrameLowerer.h"
#include "Function/MirFunction.h"
#include "Operand/MirRegisterReference.h"
#include "Operand/MirRegisterClass.h"
#include "Operand/MirRegisterBank.h"

namespace EzTargets::X86_64
{

/**
 * Standard x86-64 (AMD64) frame lowering implementation.
 * Handles prologue and epilogue generation, static ALLOC stack slot mapping via LEA64r,
 * and dynamic stack frame adjustment for DALLOC.
 */
class X86_64FrameLowerer : public MirFrameLowerer
{
  public:
    X86_64FrameLowerer() = default;
    ~X86_64FrameLowerer() override = default;

    /// Emits the standard push-rbp/mov-rbp-rsp/sub-rsp prologue, saving used callee-saved registers.
    void insertPrologue(FrameLowererCtx &ctx) override;

    /// Emits the leave/ret epilogue, restoring callee-saved registers and the stack pointer.
    void insertEpilogue(FrameLowererCtx &ctx) override;

    /// Lowers a static ALLOC into a LEA64r that materializes the stack object's address.
    bool lowerAlloc(FrameLowererCtx &ctx) override;

    /// Lowers a dynamic DALLOC by aligning RSP and copying it into the allocated pointer.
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
        out.push_back({ .regId = 5, .isFpr = false, .cfaOffset = -16 }); // rbp
        int64_t cfaOff = -16 - totalFrameSize;
        for (const MirRegisterRef &regRef : func->getUsedCalleeSavedRegs())
        {
            if (regRef.getId() == 5)
            {
                continue;
            }
            cfaOff -= 8;
            bool isFpr = (regRef.getClass() && regRef.getClass()->getBank() &&
                          std::string_view(regRef.getClass()->getBank()->getName()).find("FPR") !=
                                  std::string_view::npos);
            out.push_back({ .regId = static_cast<uint32_t>(regRef.getId()),
                            .isFpr = isFpr,
                            .cfaOffset = cfaOff });
        }
    }
};

} // namespace EzTargets::X86_64

#endif // EZTARGETS_X86_64_FRAME_LOWERER_H
