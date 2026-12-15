#include "EzMirTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "GlobalVar/MirGlobalVarBuilder.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "MirPasses/Passes/MirLicmPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

class MirLicmPassTest : public MirTestSuiteAsGtest
{
  protected:
    MirBlock *createBlock(const char *name)
    {
        MirFunction *func = getTestFunc();
        MirBlockBuilder builder(getBuilderCtx(), func);
        return builder.build(nullptr, name);
    }
};

TEST_F(MirLicmPassTest, TestInvariantArithmeticAndLoadHoistingWithPreheaderCreation)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *leftEntry = createBlock("left_entry");
    auto *rightEntry = createBlock("right_entry");
    auto *header = createBlock("loop_hdr");
    auto *exitBlk = createBlock("exit");

    MirOperandBuilder ob(ctx);
    MirGlobalVarBuilder gb(ctx);
    auto *i32 = types->i32();
    auto *gVar = gb.build(MirLinkage::Internal, i32, "g_licm", nullptr);

    auto *cond = ob.buildVReg(i32, "c");
    auto *a = ob.buildVReg(i32, "a");
    auto *b = ob.buildVReg(i32, "b");
    auto *initL = ob.buildVReg(i32, "initL");
    auto *initR = ob.buildVReg(i32, "initR");
    auto *phiI = ob.buildVReg(i32, "i");
    auto *nextI = ob.buildVReg(i32, "nextI");
    auto *invArith = ob.buildVReg(i32, "inv_arith");
    auto *invLoad = ob.buildVReg(i32, "inv_load");
    auto *sum = ob.buildVReg(i32, "sum");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.BR_COND(cond, ob.buildRef(leftEntry), ob.buildRef(rightEntry));

    MirInstructionBuilder lb(ctx, leftEntry, InsertionType::Append);
    lb.MOV(initL, ob.buildInt(i32, FlexInt(0, 32)));
    lb.JMP(ob.buildRef(header));

    MirInstructionBuilder rb(ctx, rightEntry, InsertionType::Append);
    rb.MOV(initR, ob.buildInt(i32, FlexInt(1, 32)));
    rb.JMP(ob.buildRef(header));

    // header preds sorted by MirId: leftEntry < rightEntry < header (self-loop).
    MirInstructionBuilder hb(ctx, header, InsertionType::Append);
    hb.build(MirInstructionOpCode::PHI, nullptr, { phiI, initL, initR, nextI });
    hb.ADD(invArith, a, b);
    hb.LOAD(invLoad, ob.buildRef(gVar, 0));
    hb.ADD(sum, invArith, invLoad);
    hb.ADD(nextI, phiI, sum);
    hb.BR_COND(cond, ob.buildRef(header), ob.buildRef(exitBlk));

    MirInstructionBuilder exb(ctx, exitBlk, InsertionType::Append);
    exb.RET(nextI);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *licm = runPass<MirLicmPass>(ctx);
    ASSERT_NE(licm, nullptr);
    EXPECT_EQ(licm->getResult().m_preheadersCreated, 1u);
    EXPECT_EQ(licm->getResult().m_instructionsHoisted, 3u);

    // Header must no longer contain invArith or invLoad, and its predecessors must be sorted ascending by MirId
    // (header < preheader because preheader was created after header!).
    const auto &hdrPreds = header->getPredecessors();
    ASSERT_EQ(hdrPreds.size(), 2u);
    EXPECT_LT(hdrPreds[0]->getId(), hdrPreds[1]->getId());
    EXPECT_EQ(hdrPreds[0], header);

    MirInstruction *hdrPhi = header->front();
    ASSERT_NE(hdrPhi, nullptr);
    ASSERT_EQ(hdrPhi->getOpCode(), MirInstructionOpCode::PHI);
    ASSERT_EQ(hdrPhi->getOperandCount(), 3u);
    // Operand 1 corresponds to hdrPreds[0] (header -> nextI), Operand 2 corresponds to preheader!
    EXPECT_EQ(hdrPhi->getOperand(1), nextI);
}

TEST_F(MirLicmPassTest, TestRefusesConditionalTrappingDivAndClobberedLoad)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *header = createBlock("hdr");
    auto *condBody = createBlock("cond_body");
    auto *latch = createBlock("latch");
    auto *exitBlk = createBlock("exit");

    MirOperandBuilder ob(ctx);
    MirGlobalVarBuilder gb(ctx);
    auto *i32 = types->i32();
    auto *gVar = gb.build(MirLinkage::Internal, i32, "g_clobber", nullptr);

    auto *cond = ob.buildVReg(i32, "c");
    auto *num = ob.buildVReg(i32, "num");
    auto *den = ob.buildVReg(i32, "den");
    auto *divRes = ob.buildVReg(i32, "div_res");
    auto *ldRes = ob.buildVReg(i32, "ld_res");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.JMP(ob.buildRef(header));

    MirInstructionBuilder hb(ctx, header, InsertionType::Append);
    hb.LOAD(ldRes, ob.buildRef(gVar, 0)); // Clobbered by STORE in latch -> must NOT hoist!
    hb.BR_COND(cond, ob.buildRef(condBody), ob.buildRef(latch));

    MirInstructionBuilder cb(ctx, condBody, InsertionType::Append);
    cb.SDIV(divRes, num, den); // Conditional trapping SDIV -> must NOT hoist!
    cb.JMP(ob.buildRef(latch));

    MirInstructionBuilder lb(ctx, latch, InsertionType::Append);
    lb.STORE(ob.buildRef(gVar, 0), ldRes);
    lb.BR_COND(cond, ob.buildRef(header), ob.buildRef(exitBlk));

    MirInstructionBuilder exb(ctx, exitBlk, InsertionType::Append);
    exb.RET(ldRes);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *licm = runPass<MirLicmPass>(ctx);
    ASSERT_NE(licm, nullptr);
    EXPECT_EQ(licm->getResult().m_instructionsHoisted, 0u);
}

TEST_F(MirLicmPassTest, TestNestedLoopInnerPreheaderDoesNotCauseUseBeforeDef)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *outerHdr = createBlock("outer_hdr");
    auto *outerBranch = createBlock("outer_branch");
    auto *innerHdr = createBlock("inner_hdr");
    auto *outerLatch = createBlock("outer_latch");
    auto *exitBlk = createBlock("exit");

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *cond = ob.buildVReg(i32, "c");
    auto *initI = ob.buildVReg(i32, "initI");
    auto *outerI = ob.buildVReg(i32, "outerI");
    auto *nextOuterI = ob.buildVReg(i32, "nextOuterI");
    auto *innerInv = ob.buildVReg(i32, "innerInv");
    auto *outerDep = ob.buildVReg(i32, "outerDep");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(initI, ob.buildInt(i32, FlexInt(0, 32)));
    eb.JMP(ob.buildRef(outerHdr));

    // outerHdr preds: entry < outerLatch.
    MirInstructionBuilder ohb(ctx, outerHdr, InsertionType::Append);
    ohb.build(MirInstructionOpCode::PHI, nullptr, { outerI, initI, nextOuterI });
    ohb.BR_COND(cond, ob.buildRef(outerBranch), ob.buildRef(exitBlk));

    // outerBranch has 2 successors (innerHdr and outerLatch), forcing innerHdr to create a NEW preheader!
    MirInstructionBuilder obb(ctx, outerBranch, InsertionType::Append);
    obb.BR_COND(cond, ob.buildRef(innerHdr), ob.buildRef(outerLatch));

    // innerHdr computes innerInv = outerI + 1 (invariant in inner, variant in outer!).
    MirInstructionBuilder ihb(ctx, innerHdr, InsertionType::Append);
    ihb.ADD(innerInv, outerI, ob.buildInt(i32, FlexInt(1, 32)));
    ihb.BR_COND(cond, ob.buildRef(innerHdr), ob.buildRef(outerLatch));

    // outerLatch computes outerDep = innerInv + 2 -> must NOT be hoisted above outerHdr!
    MirInstructionBuilder olb(ctx, outerLatch, InsertionType::Append);
    olb.ADD(outerDep, innerInv, ob.buildInt(i32, FlexInt(2, 32)));
    olb.ADD(nextOuterI, outerDep, ob.buildInt(i32, FlexInt(1, 32)));
    olb.JMP(ob.buildRef(outerHdr));

    MirInstructionBuilder exb(ctx, exitBlk, InsertionType::Append);
    exb.RET(outerI);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *licm = runPass<MirLicmPass>(ctx);
    ASSERT_NE(licm, nullptr);

    // innerInv should be hoisted to inner preheader, while outerDep MUST NOT be hoisted to entry!
    EXPECT_EQ(licm->getResult().m_instructionsHoisted, 1u);
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::ADD)
        {
            EXPECT_NE(inst->getOperand(0), outerDep);
            EXPECT_NE(inst->getOperand(0), innerInv);
        }
    }
}

TEST_F(MirLicmPassTest, TestRedirectsConditionalBranchFromOutsidePredecessorToPreheader)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *header = createBlock("loop_hdr");
    auto *exitBlk = createBlock("exit");

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *cond = ob.buildVReg(i32, "c");
    auto *a = ob.buildVReg(i32, "a");
    auto *b = ob.buildVReg(i32, "b");
    auto *inv = ob.buildVReg(i32, "inv");

    // Outside predecessor enters header via a conditional branch (with a second target exitBlk).
    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.BR_COND(cond, ob.buildRef(header), ob.buildRef(exitBlk));

    MirInstructionBuilder hb(ctx, header, InsertionType::Append);
    hb.ADD(inv, a, b);
    hb.BR_COND(cond, ob.buildRef(header), ob.buildRef(exitBlk));

    MirInstructionBuilder exb(ctx, exitBlk, InsertionType::Append);
    exb.RET(inv);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *licm = runPass<MirLicmPass>(ctx);
    ASSERT_NE(licm, nullptr);
    EXPECT_EQ(licm->getResult().m_preheadersCreated, 1u);
    EXPECT_EQ(licm->getResult().m_instructionsHoisted, 1u);

    // entry's conditional branch must now target the newly created preheader, never header directly.
    bool hasPreheaderRef = false;
    for (MirInstruction *inst : entry->getInstructions())
    {
        for (size_t i = 0; i < inst->getOperandCount(); ++i)
        {
            MirOperand *opnd = inst->getOperand(i);
            if (opnd && opnd->getType() == MirOperandType::Reference)
            {
                const auto *ref = opnd->get<MirReference>();
                ASSERT_NE(ref, nullptr);
                EXPECT_NE(ref->getRefId(), header->getId());
                if (ref->getRefId() != exitBlk->getId())
                {
                    hasPreheaderRef = true;
                }
            }
        }
    }
    EXPECT_TRUE(hasPreheaderRef);
}

TEST_F(MirLicmPassTest, TestDoesNotHoistStandaloneCheapImmediateMov)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *i32 = types->i32();
    auto *i1 = types->i1();

    MirOperandBuilder ob(ctx);
    MirRegister *n = ob.buildVReg(i32, "n");
    MirRegister *iPhi = ob.buildVReg(i32, "i");
    MirRegister *iInit = ob.buildVReg(i32, "i_init");
    MirRegister *iNext = ob.buildVReg(i32, "i_next");
    MirRegister *one = ob.buildVReg(i32, "one");
    MirRegister *cond = ob.buildVReg(i1, "cond");

    auto *func = getTestFunc();
    MirBlock *entry = func->getEntryPoint();
    MirBlock *header = createBlock("loop_hdr");
    MirBlock *exitBlk = createBlock("exit");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(iInit, ob.buildInt(i32, FlexInt(0, 32)));
    eb.JMP(ob.buildRef(header));

    MirInstructionBuilder hb(ctx, header, InsertionType::Append);
    hb.build(MirInstructionOpCode::PHI, nullptr, { iPhi, iInit, iNext });
    hb.MOV(one, ob.buildInt(i32, FlexInt(1, 32)));
    hb.ADD(iNext, iPhi, one);
    hb.CMP_SLT(cond, iNext, n);
    hb.BR_COND(cond, ob.buildRef(header), ob.buildRef(exitBlk));

    MirInstructionBuilder exb(ctx, exitBlk, InsertionType::Append);
    exb.RET(iNext);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *licm = runPass<MirLicmPass>(ctx);
    ASSERT_NE(licm, nullptr);
    // Cheap integer-immediate MOV used only by a loop-variant ADD must stay in the loop
    // so it does not increase register pressure or block immediate-operand folding.
    EXPECT_EQ(licm->getResult().m_instructionsHoisted, 0u);
}
