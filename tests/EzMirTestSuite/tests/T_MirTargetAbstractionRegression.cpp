#include "EzMirTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"
#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "MirPasses/Passes/MirCfgSimplifyPass.h"
#include "MirPasses/Passes/MirGvnPass.h"
#include "MirPasses/Passes/MirIndVarStrengthReducePass.h"
#include "MirPasses/Passes/MirInlinerPass.h"
#include "MirPasses/Passes/MirLicmPass.h"
#include "MirPasses/Passes/MirLoopRotatePass.h"
#include "MirPasses/Passes/MirMem2RegPass.h"
#include "MirPasses/Passes/MirPeepholePass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirRegisterBank.h"
#include "Operand/MirRegisterClass.h"
#include "Target/IMirTargetTransformInfo.h"
#include "Type/MirTypeTable.h"
#include <algorithm>
#include <vector>

namespace
{

class Arm32MockTti final : public IMirTargetTransformInfo
{
  public:
    size_t getPointerBitWidth() const override { return 32; }
    MirType *getMemDisplacementType(MirTypeTable *typeTable) const override
    {
        return typeTable ? typeTable->i32() : nullptr;
    }
    bool isStrictAlignment() const override { return true; }
    bool doesIntDivTrap() const override { return true; }
    bool isOperationLegal(MirInstructionOpCode /*op*/, const MirType * /*type*/) const override { return true; }
    bool isLegalImmediate(MirInstructionOpCode op, size_t operandIndex, int64_t value, size_t bitWidth) const override
    {
        if (operandIndex != 2)
            return false;
        if (op == MirInstructionOpCode::ADD || op == MirInstructionOpCode::SUB)
            return value >= -2048 && value <= 2047;
        if (op == MirInstructionOpCode::SHL || op == MirInstructionOpCode::SHR || op == MirInstructionOpCode::SAR)
            return bitWidth > 0 && value >= 0 && static_cast<uint64_t>(value) < bitWidth;
        return false;
    }
    size_t getNumAllocatableGprs() const override { return 12; }
    bool hasFreeScaledAddressing(int64_t scale) const override
    {
        return scale == 1 || scale == 2 || scale == 4 || scale == 8;
    }
};

class RiscVLikeMockTti final : public IMirTargetTransformInfo
{
  public:
    size_t getPointerBitWidth() const override { return 64; }
    MirType *getMemDisplacementType(MirTypeTable *typeTable) const override
    {
        return typeTable ? typeTable->i64() : nullptr;
    }
    bool isStrictAlignment() const override { return false; }
    bool doesIntDivTrap() const override { return false; }
    bool isOperationLegal(MirInstructionOpCode /*op*/, const MirType * /*type*/) const override { return true; }
    bool isLegalImmediate(MirInstructionOpCode op, size_t operandIndex, int64_t value, size_t bitWidth) const override
    {
        if (operandIndex != 2)
            return false;
        if (op == MirInstructionOpCode::ADD)
            return value >= -2048 && value <= 2047;
        if (op == MirInstructionOpCode::SHL || op == MirInstructionOpCode::SHR || op == MirInstructionOpCode::SAR)
            return bitWidth > 0 && value >= 0 && static_cast<uint64_t>(value) < bitWidth;
        return false;
    }
    size_t getNumAllocatableGprs() const override { return 32; }
    bool hasFreeScaledAddressing(int64_t /*scale*/) const override { return false; }
};

} // namespace

class MirTargetAbstractionRegressionTest : public MirTestSuiteAsGtest
{
  protected:
    MirBlock *createBlock(const char *name)
    {
        MirFunction *func = getTestFunc();
        MirBlockBuilder builder(getBuilderCtx(), func);
        return builder.build(nullptr, name);
    }
};

TEST_F(MirTargetAbstractionRegressionTest, Mem2RegPointerZeroInitUses32BitOnArm32)
{
    Arm32MockTti arm32;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&arm32);

    // Construct a 32-bit pointer type explicitly (simulating MirTypeTable initialized with pointerBitWidth=32).
    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    std::pmr::vector<MirType *> sub(ctx->getGlobalAllocator());
    sub.push_back(i32);
    MirType *ptr32 = types->create(MirTypeKind::Pointer, 32, 32, std::move(sub), "ptr32_i32");

    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *slot = func->getStackFrame()->createStaticStackObj(ptr32);
    MirOperandBuilder ob(ctx);
    MirRegister *loaded = ob.buildVReg(ptr32, "loaded");

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    ib.LOAD(loaded, ob.buildRef(slot));
    ib.STORE(ob.buildRef(slot), loaded);
    ib.RET(loaded);

    auto *m2r = runPass<MirMem2RegPass>(ctx);
    ASSERT_NE(m2r, nullptr);

    bool foundZeroInit = false;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::MOV && inst->getOperandCount() >= 2 &&
            inst->getOperand(1)->getType() == MirOperandType::Integer)
        {
            const auto *imm = inst->getOperand(1)->get<MirInteger>();
            EXPECT_EQ(imm->getMirType()->getTotalSizeInBits(), 32u);
            EXPECT_EQ(imm->getValue().getBitSize(), 32u);
            foundZeroInit = true;
        }
    }
    EXPECT_TRUE(foundZeroInit);
}

TEST_F(MirTargetAbstractionRegressionTest, OperandBuilderBuildMemUsesTtiDisplacementType)
{
    Arm32MockTti arm32;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&arm32);

    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirType *ptrI32 = types->getPtr(i32);
    MirOperandBuilder ob(ctx);
    MirRegister *base = ob.buildVReg(ptrI32, "base");

    MirMemory *mem = ob.buildMem(i32, base, FlexInt(16, 32));
    ASSERT_NE(mem, nullptr);
    ASSERT_NE(mem->getDisplacement(), nullptr);
    EXPECT_EQ(mem->getDisplacement()->getMirType(), i32);
}

TEST_F(MirTargetAbstractionRegressionTest, InlinerPreserves32BitDisplacementAndSkipsTargetInst)
{
    Arm32MockTti arm32;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&arm32);

    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirType *ptrI32 = types->getPtr(i32);
    MirFunctionBuilder fb(ctx);
    MirOperandBuilder ob(ctx);

    MirRegister *pParam = ob.buildVReg(ptrI32, "p");
    MirFunction *callee = fb.build(i32, { pParam }, "load_disp32", MirLinkage::Internal);
    {
        MirRegister *val = ob.buildVReg(i32, "v");
        MirInteger *disp32 = ob.buildInt(i32, FlexInt(8, 32));
        MirMemory *mem = ob.buildMem(i32, pParam, disp32);
        MirInstructionBuilder ib(ctx, callee->getEntryPoint(), InsertionType::Append);
        ib.LOAD(val, mem);
        ib.RET(val);
    }

    // Callee containing TARGET_INST must NOT be inlined.
    MirTargetInstructionDesc dummyDesc("arm_nop", 999, {}, {}, {}, {}, MirInstructionFlags::HasSideEffect);
    MirFunction *targetCallee = fb.build(i32, {}, "has_target_inst", MirLinkage::Internal);
    {
        MirInstructionBuilder ib(ctx, targetCallee->getEntryPoint(), InsertionType::Append);
        ib.buildTarget(&dummyDesc, nullptr, {});
        ib.RET(ob.buildInt(i32, FlexInt(0, 32)));
    }

    MirRegister *callerPtr = ob.buildVReg(ptrI32, "cp");
    MirFunction *caller = fb.build(i32, { callerPtr }, "caller_arm32", MirLinkage::External);
    {
        MirRegister *r1 = ob.buildVReg(i32, "r1");
        MirRegister *r2 = ob.buildVReg(i32, "r2");
        MirRegister *sum = ob.buildVReg(i32, "sum");
        MirInstructionBuilder ib(ctx, caller->getEntryPoint(), InsertionType::Append);
        ib.build(MirInstructionOpCode::CALL, nullptr, { r1, ob.buildRef(callee), callerPtr });
        ib.build(MirInstructionOpCode::CALL, nullptr, { r2, ob.buildRef(targetCallee) });
        ib.ADD(sum, r1, r2);
        ib.RET(sum);
    }

    MirInlinerPass inliner(ctx);
    MirPassResult res = inliner.runOnModule(ctx, nullptr);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_EQ(inliner.getInlinedCount(), 1u);

    bool foundDisp32Load = false;
    bool foundTargetCallStillPresent = false;
    for (MirBlock *blk : caller->getBlocks())
    {
        for (MirInstruction *inst : blk->getInstructions())
        {
            if (inst->getOpCode() == MirInstructionOpCode::LOAD && inst->getOperandCount() >= 2 &&
                inst->getOperand(1)->getType() == MirOperandType::Memory)
            {
                const auto *mem = inst->getOperand(1)->get<MirMemory>();
                ASSERT_NE(mem->getDisplacement(), nullptr);
                EXPECT_EQ(mem->getDisplacement()->getMirType(), i32);
                foundDisp32Load = true;
            }
            if (inst->getOpCode() == MirInstructionOpCode::CALL)
            {
                foundTargetCallStillPresent = true;
            }
        }
    }
    EXPECT_TRUE(foundDisp32Load);
    EXPECT_TRUE(foundTargetCallStillPresent);
}

TEST_F(MirTargetAbstractionRegressionTest, AliasAnalysisSignExtendsAndWraps32BitOffsets)
{
    Arm32MockTti arm32;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&arm32);

    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirType *ptrI32 = types->getPtr(i32);
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *slot = func->getStackFrame()->createStaticStackObj(i32);

    MirOperandBuilder ob(ctx);
    MirRegister *base = ob.buildVReg(ptrI32, "base");
    MirRegister *pWrap = ob.buildVReg(ptrI32, "p_wrap");
    MirRegister *pNeg = ob.buildVReg(ptrI32, "p_neg");
    MirRegister *pOverflow = ob.buildVReg(ptrI32, "p_ovf");

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    ib.MOV_ADDR(base, ob.buildRef(slot));
    // 0xFFFFFFFC in 32-bit is -4 in modular 32-bit pointer arithmetic.
    ib.ADD(pWrap, base, ob.buildInt(i32, FlexInt(uint64_t{ 0xFFFFFFFCULL }, 32)));
    ib.SUB(pNeg, base, ob.buildInt(i32, FlexInt(uint64_t{ 4 }, 32)));
    // 0x7FFFFFF0 + 32 overflows signed 32-bit range -> must conservatively MayAlias.
    ib.ADD(pOverflow, base, ob.buildInt(i32, FlexInt(uint64_t{ 0x7FFFFFF0ULL }, 32)));
    ib.RET();

    auto *aa = runPass<MirAliasAnalysisPass>(ctx);
    ASSERT_NE(aa, nullptr);

    const MemoryLocation locWrap = aa->getLocation(func, pWrap, 4);
    const MemoryLocation locNeg = aa->getLocation(func, pNeg, 4);
    EXPECT_EQ(aa->alias(func, locWrap, locNeg), AliasResult::MustAlias);

    const MemoryLocation locOvf = aa->getLocation(func, pOverflow, 32);
    const MemoryLocation locBase = aa->getLocation(func, base, 4);
    EXPECT_EQ(aa->alias(func, locOvf, locBase), AliasResult::MayAlias);
}

TEST_F(MirTargetAbstractionRegressionTest, CodeFlowAndCfgSimplifyHonorIsConditionalBranchWithoutCpuFlags)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *fallthrough = createBlock("fallthrough");
    auto *taken = createBlock("taken");

    MirOperandBuilder ob(ctx);
    MirRegister *cond = ob.buildVReg(i32, "cond");

    // Simulate ARM Thumb-2 CBZ / RISC-V BEQ: IsBranch | IsConditionalBranch, NO ReadsCPUFlags.
    MirTargetInstructionDesc cbzDesc("cbz",
                                     777,
                                     { MirOperandFlag::Read, MirOperandFlag::Read },
                                     {},
                                     {},
                                     {},
                                     MirInstructionFlags::IsBranch | MirInstructionFlags::IsConditionalBranch);

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.buildTarget(&cbzDesc, nullptr, { cond, ob.buildRef(taken) });

    MirInstructionBuilder fb(ctx, fallthrough, InsertionType::Append);
    fb.RET(ob.buildInt(i32, FlexInt(1, 32)));

    MirInstructionBuilder tb(ctx, taken, InsertionType::Append);
    tb.RET(ob.buildInt(i32, FlexInt(2, 32)));

    auto *cfg = runPass<CodeFlowAnalysisPass>(ctx);
    ASSERT_NE(cfg, nullptr);
    const auto succs = cfg->getResult()->getSuccessors(entry->getId());
    EXPECT_EQ(succs.size(), 2u);
    EXPECT_NE(std::find(succs.begin(), succs.end(), taken->getId()), succs.end());
    EXPECT_NE(std::find(succs.begin(), succs.end(), fallthrough->getId()), succs.end());

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *cfgSimp = runPass<MirCfgSimplifyPass>(ctx);
    ASSERT_NE(cfgSimp, nullptr);
    // Fallthrough block must remain live and NOT be deleted as unreachable!
    EXPECT_NE(func->getBlock(fallthrough->getId()), nullptr);
}

TEST_F(MirTargetAbstractionRegressionTest, GvnRespectsTtiImmediateLegalityUnsignedDivAndTrappingDce)
{
    Arm32MockTti arm32;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&arm32);

    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirType *ptrI32 = types->getPtr(i32);
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();

    MirOperandBuilder ob(ctx);
    MirRegister *x = ob.buildVReg(i32, "x");
    MirRegister *p = ob.buildVReg(ptrI32, "p");
    MirRegister *bigC = ob.buildVReg(i32, "bigC");
    MirRegister *addRes = ob.buildVReg(i32, "addRes");
    MirRegister *shAmt = ob.buildVReg(i32, "shAmt");
    MirRegister *shRes = ob.buildVReg(i32, "shRes");
    MirRegister *uHi = ob.buildVReg(i32, "uHi");
    MirRegister *uTwo = ob.buildVReg(i32, "uTwo");
    MirRegister *uDiv = ob.buildVReg(i32, "uDiv");
    MirRegister *deadLoad = ob.buildVReg(i32, "deadLoad");
    MirRegister *deadDiv = ob.buildVReg(i32, "deadDiv");
    MirRegister *out1 = ob.buildVReg(i32, "out1");
    MirRegister *out2 = ob.buildVReg(i32, "out2");

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    // 1. 100000 exceeds ARM32 12-bit immediate -> must NOT fold into ADD slot 2.
    ib.MOV(bigC, ob.buildInt(i32, FlexInt(uint64_t{ 100000 }, 32)));
    MirInstruction *addInst = ib.ADD(addRes, x, bigC);
    // 2. Shift amount 32 >= 32-bit operand width -> must NOT fold into SHL slot 2.
    ib.MOV(shAmt, ob.buildInt(i32, FlexInt(uint64_t{ 32 }, 32)));
    MirInstruction *shInst = ib.SHL(shRes, x, shAmt);
    // 3. Unsigned DIV(0x80000000u, 2u) must fold to 0x40000000u (NOT signed 0xC0000000).
    ib.MOV(uHi, ob.buildInt(i32, FlexInt(uint64_t{ 0x80000000ULL }, 32)));
    ib.MOV(uTwo, ob.buildInt(i32, FlexInt(uint64_t{ 2 }, 32)));
    ib.DIV(uDiv, uHi, uTwo);
    // 4. Unused LOAD (strict alignment) & unused DIV by unknown x (div traps) must NOT be DCE'd.
    ib.LOAD(deadLoad, p);
    ib.DIV(deadDiv, uHi, x);
    ib.ADD(out1, addRes, shRes);
    ib.ADD(out2, out1, uDiv);
    ib.RET(out2);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *gvn = runPass<MirGvnPass>(ctx);
    ASSERT_NE(gvn, nullptr);

    // Big immediate & out-of-range shift must NOT have been folded into operand 2.
    EXPECT_EQ(addInst->getOperand(2)->getType(), MirOperandType::Register);
    EXPECT_EQ(shInst->getOperand(2)->getType(), MirOperandType::Register);

    bool foundUnsignedFold = false;
    bool foundDeadLoad = false;
    bool foundDeadDiv = false;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::MOV && inst->getOperandCount() >= 2 &&
            inst->getOperand(0)->getType() == MirOperandType::Register &&
            inst->getOperand(0)->get<MirRegister>()->getRegId() == uDiv->getRegId() &&
            inst->getOperand(1)->getType() == MirOperandType::Integer)
        {
            EXPECT_EQ(inst->getOperand(1)->get<MirInteger>()->getValue().getU64(), 0x40000000ULL);
            foundUnsignedFold = true;
        }
        if (inst->getOpCode() == MirInstructionOpCode::LOAD)
            foundDeadLoad = true;
        if (inst->getOpCode() == MirInstructionOpCode::DIV)
            foundDeadDiv = true;
    }
    EXPECT_TRUE(foundUnsignedFold);
    EXPECT_TRUE(foundDeadLoad);
    EXPECT_TRUE(foundDeadDiv);
}

TEST_F(MirTargetAbstractionRegressionTest, LicmDoesNotHoistTrappingLoadOrDivPastCallInHeader)
{
    Arm32MockTti arm32;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&arm32);

    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirType *voidTy = types->_void();
    MirType *ptrI32 = types->getPtr(i32);

    MirFunctionBuilder fb(ctx);
    MirFunction *extFn = fb.build(voidTy, {}, "may_exit", MirLinkage::External);
    (void)extFn;

    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *header = createBlock("loop_hdr");
    auto *exitBlk = createBlock("exit");

    MirOperandBuilder ob(ctx);
    MirRegister *p = ob.buildVReg(ptrI32, "p");
    MirRegister *d = ob.buildVReg(i32, "d");
    MirRegister *cond = ob.buildVReg(types->i1(), "cond");
    MirRegister *invLoad = ob.buildVReg(i32, "inv_load");
    MirRegister *invDiv = ob.buildVReg(i32, "inv_div");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.JMP(ob.buildRef(header));

    MirInstructionBuilder hb(ctx, header, InsertionType::Append);
    hb.build(MirInstructionOpCode::CALL, nullptr, { ob.buildRef(extFn) });
    hb.LOAD(invLoad, p);
    hb.DIV(invDiv, ob.buildInt(i32, FlexInt(100, 32)), d);
    hb.BR_COND(cond, ob.buildRef(header), ob.buildRef(exitBlk));

    MirInstructionBuilder xb(ctx, exitBlk, InsertionType::Append);
    xb.RET();

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *licm = runPass<MirLicmPass>(ctx);
    ASSERT_NE(licm, nullptr);

    // Neither LOAD nor DIV may be hoisted above the CALL in header.
    EXPECT_EQ(licm->getResult().m_instructionsHoisted, 0u);
}

TEST_F(MirTargetAbstractionRegressionTest, IvsrRespectsArm32BarrelShifterAndMaterializesIllegalStep)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirOperandBuilder ob(ctx);

    // Part A: ARM32 TTI has free scaled addressing + 12 GPRs -> skip pow2 stride 4.
    {
        Arm32MockTti arm32;
        ctx->setTargetTransformInfo(&arm32);
        auto *func = getTestFunc();
        auto *pre = func->getEntryPoint();
        auto *hdr = createBlock("hdr_a");
        auto *latch = createBlock("latch_a");
        auto *exitB = createBlock("exit_a");

        MirRegister *iv = ob.buildVReg(i32, "iv");
        MirRegister *ivNext = ob.buildVReg(i32, "iv_next");
        MirRegister *scaled = ob.buildVReg(i32, "scaled");
        MirRegister *cond = ob.buildVReg(types->i1(), "cond");

        MirInstructionBuilder pb(ctx, pre, InsertionType::Append);
        pb.JMP(ob.buildRef(hdr));

        MirInstructionBuilder hb(ctx, hdr, InsertionType::Append);
        hb.build(MirInstructionOpCode::PHI,
                 nullptr,
                 { iv, ob.buildInt(i32, FlexInt(0, 32)), ob.buildRef(pre), ivNext, ob.buildRef(latch) });
        hb.MUL(scaled, iv, ob.buildInt(i32, FlexInt(4, 32)));
        hb.BR_COND(cond, ob.buildRef(latch), ob.buildRef(exitB));

        MirInstructionBuilder lb(ctx, latch, InsertionType::Append);
        lb.ADD(ivNext, iv, ob.buildInt(i32, FlexInt(1, 32)));
        lb.JMP(ob.buildRef(hdr));

        MirInstructionBuilder xb(ctx, exitB, InsertionType::Append);
        xb.RET(scaled);

        auto *pm = getPassManager();
        pm->addPass<CodeFlowAnalysisPass>(ctx);
        auto *ivsr = runPass<MirIndVarStrengthReducePass>(ctx);
        ASSERT_NE(ivsr, nullptr);
        EXPECT_EQ(ivsr->getReducedCount(), 0u);
    }

    // Part B: 32-GPR RISC-V-like TTI with simm12 ADD -> strength-reduce stride 3000 and materialize step in preheader.
    {
        RiscVLikeMockTti rv;
        ctx->setTargetTransformInfo(&rv);
        MirFunctionBuilder fb(ctx);
        MirFunction *funcB = fb.build(i32, {}, "ivsr_rv", MirLinkage::External);
        MirBlockBuilder bb(ctx, funcB);
        MirBlock *pre = funcB->getEntryPoint();
        MirBlock *hdr = bb.build(nullptr, "hdr_b");
        MirBlock *latch = bb.build(nullptr, "latch_b");
        MirBlock *exitB = bb.build(nullptr, "exit_b");

        MirRegister *iv = ob.buildVReg(i32, "iv_b");
        MirRegister *ivNext = ob.buildVReg(i32, "iv_next_b");
        MirRegister *scaled = ob.buildVReg(i32, "scaled_b");
        MirRegister *cond = ob.buildVReg(types->i1(), "cond_b");

        MirInstructionBuilder pb(ctx, pre, InsertionType::Append);
        pb.JMP(ob.buildRef(hdr));

        MirInstructionBuilder hb(ctx, hdr, InsertionType::Append);
        hb.build(MirInstructionOpCode::PHI,
                 nullptr,
                 { iv, ob.buildInt(i32, FlexInt(0, 32)), ob.buildRef(pre), ivNext, ob.buildRef(latch) });
        hb.MUL(scaled, iv, ob.buildInt(i32, FlexInt(3000, 32)));
        hb.BR_COND(cond, ob.buildRef(latch), ob.buildRef(exitB));

        MirInstructionBuilder lb(ctx, latch, InsertionType::Append);
        lb.ADD(ivNext, iv, ob.buildInt(i32, FlexInt(1, 32)));
        lb.JMP(ob.buildRef(hdr));

        MirInstructionBuilder xb(ctx, exitB, InsertionType::Append);
        xb.RET(scaled);

        auto *pm = getPassManager();
        pm->setActiveFunction(funcB);
        pm->invalidateAnalysis();
        MirIndVarStrengthReducePass ivsr(ctx);
        pm->runOnFunction(&ivsr, funcB, ctx);
        EXPECT_EQ(ivsr.getReducedCount(), 1u);

        // Verify the latch ADD uses a register step (materialized in preheader), NOT illegal imm 3000.
        bool foundRegStepAdd = false;
        for (MirInstruction *inst : latch->getInstructions())
        {
            if (inst->getOpCode() == MirInstructionOpCode::ADD && inst->getOperandCount() >= 3 &&
                inst->getOperand(2)->getType() == MirOperandType::Register)
            {
                foundRegStepAdd = true;
            }
        }
        EXPECT_TRUE(foundRegStepAdd);
    }
}

TEST_F(MirTargetAbstractionRegressionTest, PeepholePreservesFlexIntWidthAndConditionalTerminators)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *taken = createBlock("taken");

    MirOperandBuilder ob(ctx);
    MirRegister *x = ob.buildVReg(i32, "x");
    MirRegister *y = ob.buildVReg(i32, "y");
    MirRegister *z = ob.buildVReg(i32, "z");

    MirTargetInstructionDesc condTerm("je_arm",
                                      888,
                                      { MirOperandFlag::Read },
                                      {},
                                      {},
                                      {},
                                      MirInstructionFlags::IsTerminator | MirInstructionFlags::IsBranch |
                                              MirInstructionFlags::IsConditionalBranch);

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    ib.MUL(y, x, ob.buildInt(i32, FlexInt(8, 32)));
    ib.IDIV(z, y, ob.buildInt(i32, FlexInt(4, 32)));
    ib.buildTarget(&condTerm, nullptr, { ob.buildRef(taken) });
    // Instruction after a conditional branch terminator MUST NOT be erased!
    MirInstruction *afterCond = ib.RET(z);

    MirInstructionBuilder tb(ctx, taken, InsertionType::Append);
    tb.RET(x);

    auto *peep = runPass<MirPeepholePass>(ctx);
    ASSERT_NE(peep, nullptr);

    // Every generated shift immediate for i32 ops must have FlexInt bit-width == 32.
    bool checkedShift = false;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::SHL || inst->getOpCode() == MirInstructionOpCode::SHR ||
            inst->getOpCode() == MirInstructionOpCode::SAR)
        {
            ASSERT_GE(inst->getOperandCount(), 3u);
            ASSERT_EQ(inst->getOperand(2)->getType(), MirOperandType::Integer);
            EXPECT_EQ(inst->getOperand(2)->get<MirInteger>()->getValue().getBitSize(), 32u);
            checkedShift = true;
        }
    }
    EXPECT_TRUE(checkedShift);
    EXPECT_FALSE(afterCond->isErased());
}

TEST_F(MirTargetAbstractionRegressionTest, LivenessTracksPhysicalSubRegisterAliasing)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *f32 = types->f32();
    MirType *f64 = types->f64();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *useBlk = createBlock("use_blk");

    // Simulate ARM32 VFP register aliasing: D0 contains sub-registers {S0, S1}.
    MirRegisterBank vfpBank("VFP", ctx->getGlobalAllocator(), MirRegisterBankKind::FPR);
    MirRegisterClass sClass("VFP_S", &vfpBank, ctx->getGlobalAllocator());
    MirRegisterClass dClass("VFP_D", &vfpBank, ctx->getGlobalAllocator());
    vfpBank.addClass("VFP_S", &sClass);
    vfpBank.addClass("VFP_D", &dClass);
    sClass.setWidthBits(32);
    dClass.setWidthBits(64);
    ASSERT_TRUE(sClass.addRegister("s0", 32, 0, {}));
    ASSERT_TRUE(sClass.addRegister("s1", 32, 32, {}));
    MirRegisterDescriptor *s0Desc = sClass.getReg("s0");
    MirRegisterDescriptor *s1Desc = sClass.getReg("s1");
    ASSERT_TRUE(dClass.addRegister("d0", 64, 0, { s0Desc, s1Desc }));
    MirRegisterDescriptor *d0Desc = dClass.getReg("d0");

    MirOperandBuilder ob(ctx);
    MirRegister *d0Reg = ob.buildPhysReg(f64, d0Desc->m_id, "d0", &dClass);
    MirRegister *s0Reg = ob.buildPhysReg(f32, s0Desc->m_id, "s0", &sClass);
    MirRegister *outReg = ob.buildVReg(f32, "out");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(d0Reg, ob.buildFloat(f64, FlexFloat(1.0)));
    eb.JMP(ob.buildRef(useBlk));

    MirInstructionBuilder ub(ctx, useBlk, InsertionType::Append);
    ub.MOV(outReg, s0Reg);
    ub.RET(outReg);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *liveness = runPass<LivenessAnalysisPass>(ctx);
    ASSERT_NE(liveness, nullptr);

    const MirRegisterRef d0Ref(&dClass, d0Desc->m_id);
    const MirRegisterRef s0Ref(&sClass, s0Desc->m_id);
    EXPECT_TRUE(liveness->getResult()->isLiveIn(useBlk->getId(), s0Ref));
    EXPECT_TRUE(liveness->getResult()->isLiveIn(useBlk->getId(), d0Ref));
    EXPECT_TRUE(liveness->getResult()->isLiveOut(entry->getId(), d0Ref));
    EXPECT_FALSE(liveness->getResult()->isLiveIn(entry->getId(), s0Ref));
}

TEST_F(MirTargetAbstractionRegressionTest, LicmHoistsPureBodyInstsButNotTrappingBodyLoads)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirType *ptrI32 = types->getPtr(i32);
    auto *func = getTestFunc();
    auto *pre = func->getEntryPoint();
    auto *hdr = createBlock("hdr");
    auto *body = createBlock("body");
    auto *exitB = createBlock("exit");

    MirOperandBuilder ob(ctx);
    MirRegister *a = ob.buildVReg(i32, "a");
    MirRegister *b = ob.buildVReg(i32, "b");
    MirRegister *p = ob.buildVReg(ptrI32, "p");
    MirRegister *cond = ob.buildVReg(types->i1(), "cond");
    MirRegister *pureInv = ob.buildVReg(i32, "pure_inv");
    MirRegister *bodyLoad = ob.buildVReg(i32, "body_load");
    MirRegister *sum = ob.buildVReg(i32, "sum");

    MirInstructionBuilder pb(ctx, pre, InsertionType::Append);
    pb.JMP(ob.buildRef(hdr));

    MirInstructionBuilder hb(ctx, hdr, InsertionType::Append);
    hb.BR_COND(cond, ob.buildRef(body), ob.buildRef(exitB));

    MirInstructionBuilder bb(ctx, body, InsertionType::Append);
    bb.ADD(pureInv, a, b);      // Pure invariant in body -> MUST hoist!
    bb.LOAD(bodyLoad, p);       // Trapping load in body (not header) -> MUST NOT hoist!
    bb.ADD(sum, pureInv, bodyLoad);
    bb.JMP(ob.buildRef(hdr));

    MirInstructionBuilder xb(ctx, exitB, InsertionType::Append);
    xb.RET();

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *licm = runPass<MirLicmPass>(ctx);
    ASSERT_NE(licm, nullptr);
    EXPECT_EQ(licm->getResult().m_instructionsHoisted, 1u);
}

TEST_F(MirTargetAbstractionRegressionTest, LoopRotateAndIvsrHandlePredecessorSortedSsaPhis)
{
    RiscVLikeMockTti rv;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&rv);

    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    auto *func = getTestFunc();
    auto *pre = func->getEntryPoint();
    auto *hdr = createBlock("hdr_ssa");
    auto *latch = createBlock("latch_ssa");
    auto *exitB = createBlock("exit_ssa");

    MirOperandBuilder ob(ctx);
    MirRegister *iv = ob.buildVReg(i32, "iv");
    MirRegister *ivNext = ob.buildVReg(i32, "iv_next");
    MirRegister *scaled = ob.buildVReg(i32, "scaled");
    MirRegister *cond = ob.buildVReg(types->i1(), "cond");

    MirInstructionBuilder pb(ctx, pre, InsertionType::Append);
    pb.JMP(ob.buildRef(hdr));

    // Standard EzMir 3-operand predecessor-sorted PHI: pre->getId() < latch->getId()
    MirInstructionBuilder hb(ctx, hdr, InsertionType::Append);
    hb.build(MirInstructionOpCode::PHI, nullptr, { iv, ob.buildInt(i32, FlexInt(0, 32)), ivNext });
    hb.CMP_SLT(cond, iv, ob.buildInt(i32, FlexInt(10, 32)));
    hb.BR_COND(cond, ob.buildRef(latch), ob.buildRef(exitB));

    MirInstructionBuilder lb(ctx, latch, InsertionType::Append);
    lb.MUL(scaled, iv, ob.buildInt(i32, FlexInt(3, 32)));
    lb.ADD(ivNext, iv, ob.buildInt(i32, FlexInt(1, 32)));
    lb.JMP(ob.buildRef(hdr));

    MirInstructionBuilder xb(ctx, exitB, InsertionType::Append);
    xb.RET();

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *rot = runPass<MirLoopRotatePass>(ctx);
    ASSERT_NE(rot, nullptr);
    EXPECT_EQ(rot->getRotatedCount(), 1u);

    pm->invalidateAnalysis();
    auto *ivsr = runPass<MirIndVarStrengthReducePass>(ctx);
    ASSERT_NE(ivsr, nullptr);
    EXPECT_EQ(ivsr->getReducedCount(), 1u);
}

TEST_F(MirTargetAbstractionRegressionTest, PeepholeStrengthReducesSdivWithConstVregDivisor)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();

    MirOperandBuilder ob(ctx);
    MirRegister *x = ob.buildVReg(i32, "x");
    MirRegister *c2 = ob.buildVReg(i32, "c2");
    MirRegister *q = ob.buildVReg(i32, "q");

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    ib.MOV(c2, ob.buildInt(i32, FlexInt(2, 32)));
    ib.build(MirInstructionOpCode::SDIV, nullptr, { q, x, c2 });
    ib.RET(q);

    auto *peep = runPass<MirPeepholePass>(ctx);
    ASSERT_NE(peep, nullptr);

    bool hasSdiv = false;
    bool hasSar = false;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::SDIV)
            hasSdiv = true;
        if (inst->getOpCode() == MirInstructionOpCode::SAR)
            hasSar = true;
    }
    EXPECT_FALSE(hasSdiv);
    EXPECT_TRUE(hasSar);
}

TEST_F(MirTargetAbstractionRegressionTest, IvsrEmitsSignExtended32BitStrideForSimm32Isel)
{
    // Regression: 32-bit MSB-set stride (e.g. 0x9E3779B1U = -1640531535) must be stored as a
    // sign-extended FlexInt so downstream isSimm32(imm.getI64()) succeeds during X86_64 ISel.
    RiscVLikeMockTti rv;
    auto *ctx = getBuilderCtx();
    ctx->setTargetTransformInfo(&rv);

    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    auto *func = getTestFunc();
    auto *pre = func->getEntryPoint();
    auto *hdr = createBlock("hdr_msb");
    auto *latch = createBlock("latch_msb");
    auto *exitB = createBlock("exit_msb");

    MirOperandBuilder ob(ctx);
    MirRegister *initV = ob.buildVReg(i32, "init_v");
    MirRegister *iv = ob.buildVReg(i32, "iv");
    MirRegister *ivNext = ob.buildVReg(i32, "iv_next");
    MirRegister *scaled = ob.buildVReg(i32, "scaled");
    MirRegister *cond = ob.buildVReg(types->i1(), "cond");

    MirInstructionBuilder pb(ctx, pre, InsertionType::Append);
    pb.JMP(ob.buildRef(hdr));

    MirInstructionBuilder hb(ctx, hdr, InsertionType::Append);
    hb.build(MirInstructionOpCode::PHI, nullptr, { iv, initV, ivNext });
    hb.BR_COND(cond, ob.buildRef(latch), ob.buildRef(exitB));

    MirInstructionBuilder lb(ctx, latch, InsertionType::Append);
    lb.build(MirInstructionOpCode::IMUL, nullptr, { scaled, iv, ob.buildInt(i32, FlexInt(uint64_t{ 0x9E3779B1ULL }, 32)) });
    lb.ADD(ivNext, iv, ob.buildInt(i32, FlexInt(1, 32)));
    lb.JMP(ob.buildRef(hdr));

    MirInstructionBuilder xb(ctx, exitB, InsertionType::Append);
    xb.RET();

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *ivsr = runPass<MirIndVarStrengthReducePass>(ctx);
    ASSERT_NE(ivsr, nullptr);
    EXPECT_EQ(ivsr->getReducedCount(), 1u);

    // Every synthesized 32-bit immediate for 0x9E3779B1 must have getI64() in int32_t range (-1640531535).
    bool checked = false;
    for (MirInstruction *inst : pre->getInstructions())
    {
        for (size_t i = 0; i < inst->getOperandCount(); ++i)
        {
            if (inst->getOperand(i)->getType() == MirOperandType::Integer)
            {
                const int64_t v = inst->getOperand(i)->get<MirInteger>()->getValue().getI64();
                EXPECT_EQ(v, static_cast<int64_t>(static_cast<int32_t>(0x9E3779B1U)));
                checked = true;
            }
        }
    }
    EXPECT_TRUE(checked);
}
