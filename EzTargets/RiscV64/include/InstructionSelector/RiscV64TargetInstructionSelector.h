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
 * overriding select() for control flow, calls, comparisons, memory, PHI, data moves,
 * extension-gated Bitmanip (Zba/Zbb/Zbs) patterns, and RVV 128/256-bit SIMD lowering
 * with automatic vsetvli/vsetivli emission.
 */
class RiscV64TargetInstructionSelector : public riscv64InstructionSelector
{
  public:
    explicit RiscV64TargetInstructionSelector(TargetDesc *targetDesc);

    bool select(MirBuilderContext *ctx, MirInstruction *inst) override;

  private:
    bool selectJMP(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectBR_COND(MirBuilderContext *ctx, MirInstruction *inst);    ///< Lowers conditional branches with compare-and-branch fusion (`BEQ`/`BNE`/`BLT`/`BGE`/`BLTU`/`BGEU`) and fallthrough elision.
    bool selectCALL(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectCMP(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectLOAD(MirBuilderContext *ctx, MirInstruction *inst);       ///< Lowers memory loads, folding single-use `ZEXT`/`SEXT` extensions into `LBU`/`LHU`/`LWU`/`LB`/`LH`/`LW`.
    bool selectSTORE(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectPHI(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectMOV(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectTRY(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectPUSH_REGS(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectPOP_REGS(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectTRUNC(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectZEXT(MirBuilderContext *ctx, MirInstruction *inst);       ///< Selects zero-extension (including Zba `.uw` / Zbb `zext.h`).
    bool selectSEXT(MirBuilderContext *ctx, MirInstruction *inst);       ///< Selects sign-extension (including Zbb `sext.b`/`sext.h`).
    bool selectSELECT(MirBuilderContext *ctx, MirInstruction *inst);     ///< Selects conditional select (scalar and RVV).
    bool trySelectBitmanip(MirBuilderContext *ctx, MirInstruction *inst); ///< Attempts Zba/Zbb/Zbs instruction selection when enabled.
    bool trySelectAluImmFold(MirBuilderContext *ctx, MirInstruction *inst); ///< Folds simm12 immediates (direct or single-use MOV) into ADDI/ANDI/ORI/XORI.
    bool selectRET(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectFCMP(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectShift(MirBuilderContext *ctx, MirInstruction *inst);      ///< Selects 32/64-bit integer shifts (`SHL`/`SHR`/`SAR`) in immediate or register form.
    bool selectUnary(MirBuilderContext *ctx, MirInstruction *inst);      ///< Selects integer unary `NEG` (`sub`/`subw` from `zero`) and `NOT` (`xori` `-1`).
    bool selectImmFallback(MirBuilderContext *ctx, MirInstruction *inst);///< Lowers `SUB` with simm12 immediates via `ADDI` or materializes out-of-range immediates and retries selection.
    class MirOperand *materializeImm(MirBuilderContext *ctx, MirInstruction *anchor, MirType *ty, int64_t val); ///< Materializes an integer constant into a virtual register before @p anchor.
    bool selectVectorALU(MirBuilderContext *ctx, MirInstruction *inst);
    bool selectVNEG(MirBuilderContext *ctx, MirInstruction *inst);       ///< Selects RVV vector negation (`vrsub.vi` / `vfneg.v`).
    bool selectVNOT(MirBuilderContext *ctx, MirInstruction *inst);       ///< Selects RVV vector bitwise NOT (`vxor.vi`).
    bool selectVANDN(MirBuilderContext *ctx, MirInstruction *inst);      ///< Selects RVV vector AND-NOT (`vnot` + `vand.vv`).
    bool selectVBROADCAST(MirBuilderContext *ctx, MirInstruction *inst); ///< Selects RVV scalar-to-vector splat (`vmv.v.x` / `vfmv.v.f`).
    bool selectVEXTRACT(MirBuilderContext *ctx, MirInstruction *inst);   ///< Selects RVV lane extraction (`vslidedown.vi` + `vmv.x.s`/`vfmv.f.s`).
    bool selectVINSERT(MirBuilderContext *ctx, MirInstruction *inst);    ///< Selects RVV lane insertion (`vslideup.vi` + `vmv.s.x`/`vfmv.s.f`).
    bool selectVSHUFFLE(MirBuilderContext *ctx, MirInstruction *inst);   ///< Selects RVV vector permutation (`vrgather.vv`).
    /// Emits `vsetivli`/`vsetvli` before an RVV instruction if the block's cached `(vl, vtypei)` differs.
    void emitVsetvlIfNeeded(MirBuilderContext *ctx, MirInstruction *inst, MirType *vecType, bool tailUndisturbed = false);

    TargetDesc *m_targetDesc{ nullptr };
    MirBlock *m_lastVsetBlock{ nullptr }; ///< Block of the most recently emitted `vset*vl*`.
    uint32_t m_lastVl{ 0 };              ///< Cached vector length (`vl`) in `m_lastVsetBlock`.
    uint32_t m_lastVtype{ 0 };           ///< Cached `vtypei` encoding in `m_lastVsetBlock`.
    bool m_hasValidVtype{ false };       ///< True if `m_lastVl` and `m_lastVtype` are valid for `m_lastVsetBlock`.
};

} // namespace EzTargets::RiscV64

#endif // EZTARGETS_RISCV64_TARGET_INSTRUCTION_SELECTOR_H
