#include "EzMirTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/MirCfgSimplifyPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"
#include <algorithm>

class MirCfgSimplifyPassTest : public MirTestSuiteAsGtest
{
  protected:
    MirBlock *createBlock(const char *name)
    {
        MirFunction *func = getTestFunc();
        MirBlockBuilder builder(getBuilderCtx(), func);
        return builder.build(nullptr, name);
    }
};

TEST_F(MirCfgSimplifyPassTest, TestConstBranchFoldingAndDeadBlockElimination)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *thenBlk = createBlock("then");
    auto *elseBlk = createBlock("else");
    auto *joinBlk = createBlock("join");

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *cond = ob.buildVReg(i32, "cond");
    auto *vThen = ob.buildInt(i32, FlexInt(11, 32));
    auto *vElse = ob.buildInt(i32, FlexInt(22, 32));
    auto *phiDst = ob.buildVReg(i32, "phi");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(cond, ob.buildInt(i32, FlexInt(1, 32)));
    eb.BR_COND(cond, ob.buildRef(thenBlk), ob.buildRef(elseBlk));

    MirInstructionBuilder tb(ctx, thenBlk, InsertionType::Append);
    tb.JMP(ob.buildRef(joinBlk));

    MirInstructionBuilder elb(ctx, elseBlk, InsertionType::Append);
    elb.JMP(ob.buildRef(joinBlk));

    // Predecessors of joinBlk sorted by MirId: thenBlk < elseBlk.
    MirInstructionBuilder jb(ctx, joinBlk, InsertionType::Append);
    jb.build(MirInstructionOpCode::PHI, nullptr, { phiDst, vThen, vElse });
    jb.RET(phiDst);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *pass = runPass<MirCfgSimplifyPass>(ctx);
    ASSERT_NE(pass, nullptr);
    EXPECT_GE(pass->getResult().m_constBranchesFolded, 1u);
    EXPECT_GE(pass->getResult().m_unreachableBlocksErased, 1u);
    EXPECT_GE(pass->getResult().m_trivialPhisFolded, 1u);

    // Dead elseBlk must be gone, and joinBlk/thenBlk merged into entry!
    EXPECT_EQ(func->getBlock(elseBlk->getId()), nullptr);
}

TEST_F(MirCfgSimplifyPassTest, TestTrivialSelfReferentialPhiFolding)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *loopBlk = createBlock("loop");
    auto *exitBlk = createBlock("exit");

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *initVal = ob.buildVReg(i32, "init");
    auto *phiDst = ob.buildVReg(i32, "p");
    auto *cond = ob.buildVReg(i32, "c");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(initVal, ob.buildInt(i32, FlexInt(7, 32)));
    eb.MOV(cond, ob.buildInt(i32, FlexInt(0, 32)));
    eb.JMP(ob.buildRef(loopBlk));

    // loopBlk preds: entry (< loopBlk)
    MirInstructionBuilder lb(ctx, loopBlk, InsertionType::Append);
    lb.build(MirInstructionOpCode::PHI, nullptr, { phiDst, initVal, phiDst });
    lb.BR_COND(cond, ob.buildRef(loopBlk), ob.buildRef(exitBlk));

    MirInstructionBuilder exb(ctx, exitBlk, InsertionType::Append);
    exb.RET(phiDst);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *pass = runPass<MirCfgSimplifyPass>(ctx);
    ASSERT_NE(pass, nullptr);
    EXPECT_GE(pass->getResult().m_trivialPhisFolded, 1u);

    // RET should now use initVal directly, and no PHI remains.
    for (MirBlock *b : func->getBlocks())
    {
        for (MirInstruction *inst : b->getInstructions())
        {
            EXPECT_NE(inst->getOpCode(), MirInstructionOpCode::PHI);
        }
    }
}

TEST_F(MirCfgSimplifyPassTest, TestJumpThreadingPreservesPhiMirIdOrdering)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *left = createBlock("left");
    auto *trampoline = createBlock("trampoline");
    auto *join = createBlock("join");

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *cond = ob.buildVReg(i32, "c");
    auto *vLeft = ob.buildVReg(i32, "vl");
    auto *vTramp = ob.buildVReg(i32, "vt");
    auto *phiDst = ob.buildVReg(i32, "phi");

    // entry -> left or trampoline; left -> join; trampoline (empty JMP) -> join.
    // Note: entry < left < trampoline < join by MirId.
    // After threading entry -> trampoline -> join, join's preds become {entry, left} (entry < left)!
    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(vLeft, ob.buildInt(i32, FlexInt(10, 32)));
    eb.MOV(vTramp, ob.buildInt(i32, FlexInt(20, 32)));
    eb.BR_COND(cond, ob.buildRef(left), ob.buildRef(trampoline));

    MirInstructionBuilder lb(ctx, left, InsertionType::Append);
    lb.ADD(vLeft, vLeft, ob.buildInt(i32, FlexInt(1, 32)));
    lb.JMP(ob.buildRef(join));

    MirInstructionBuilder tb(ctx, trampoline, InsertionType::Append);
    tb.JMP(ob.buildRef(join));

    MirInstructionBuilder jb(ctx, join, InsertionType::Append);
    jb.build(MirInstructionOpCode::PHI, nullptr, { phiDst, vLeft, vTramp });
    jb.RET(phiDst);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *pass = runPass<MirCfgSimplifyPass>(ctx);
    ASSERT_NE(pass, nullptr);
    EXPECT_GE(pass->getResult().m_jumpsThreaded, 1u);
    EXPECT_EQ(func->getBlock(trampoline->getId()), nullptr);

    // Verify join's predecessors are sorted ascending by MirId and PHI operands match:
    // entry (vTramp) comes BEFORE left (vLeft)!
    const auto &preds = join->getPredecessors();
    ASSERT_EQ(preds.size(), 2u);
    EXPECT_LT(preds[0]->getId(), preds[1]->getId());
    EXPECT_EQ(preds[0], entry);
    EXPECT_EQ(preds[1], left);

    MirInstruction *phi = join->front();
    ASSERT_NE(phi, nullptr);
    ASSERT_EQ(phi->getOpCode(), MirInstructionOpCode::PHI);
    ASSERT_EQ(phi->getOperandCount(), 3u);
    EXPECT_EQ(phi->getOperand(1), vTramp);
    EXPECT_EQ(phi->getOperand(2), vLeft);
}

TEST_F(MirCfgSimplifyPassTest, TestLinearMergePreservesImplicitFallthrough)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *mid = createBlock("mid");
    auto *tail = createBlock("tail");

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *x = ob.buildVReg(i32, "x");
    auto *y = ob.buildVReg(i32, "y");

    // entry has no terminator (falls through to mid); mid has no terminator (falls through to tail).
    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(x, ob.buildInt(i32, FlexInt(3, 32)));

    MirInstructionBuilder mb(ctx, mid, InsertionType::Append);
    mb.ADD(y, x, ob.buildInt(i32, FlexInt(4, 32)));

    MirInstructionBuilder tb(ctx, tail, InsertionType::Append);
    tb.RET(y);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *pass = runPass<MirCfgSimplifyPass>(ctx);
    ASSERT_NE(pass, nullptr);
    EXPECT_GE(pass->getResult().m_blocksMerged, 1u);

    // All three linear blocks merge into entry, ending with RET y.
    EXPECT_EQ(func->getBlocks().size(), 1u);
    MirInstruction *last = entry->back();
    ASSERT_NE(last, nullptr);
    EXPECT_EQ(last->getOpCode(), MirInstructionOpCode::RET);
}
