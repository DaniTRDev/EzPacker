#include "EzMirTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "MirPasses/Passes/MirGvnPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"
#include <limits>

class MirGvnPassTest : public MirTestSuiteAsGtest
{
  protected:
    MirBlock *createBlock(const char *name)
    {
        MirFunction *func = getTestFunc();
        MirBlockBuilder builder(getBuilderCtx(), func);
        return builder.build(nullptr, name);
    }
};

TEST_F(MirGvnPassTest, TestDominatorScopedCommutativeCseAndDce)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();
    auto *child = createBlock("child");

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *a = ob.buildVReg(i32, "a");
    auto *b = ob.buildVReg(i32, "b");
    auto *sum1 = ob.buildVReg(i32, "sum1");
    auto *sum2 = ob.buildVReg(i32, "sum2");
    auto *dead = ob.buildVReg(i32, "dead");
    auto *res = ob.buildVReg(i32, "res");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.ADD(sum1, a, b);
    eb.ADD(dead, a, ob.buildInt(i32, FlexInt(99, 32)));
    eb.JMP(ob.buildRef(child));

    MirInstructionBuilder cb(ctx, child, InsertionType::Append);
    cb.ADD(sum2, b, a); // Commutative match with sum1 in dominating entry!
    cb.ADD(res, sum2, sum1);
    cb.RET(res);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *gvn = runPass<MirGvnPass>(ctx);
    ASSERT_NE(gvn, nullptr);
    EXPECT_GE(gvn->getResult().m_cseEliminated, 1u);
    EXPECT_GE(gvn->getResult().m_deadInstsEliminated, 1u);

    // Child should only have ADD res, sum1, sum1 and RET res.
    EXPECT_EQ(child->getInstrCount(), 2u);
}

TEST_F(MirGvnPassTest, TestNegativeConstantFoldingAndTrapGuards)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();

    // 0 - 5 must fold to -5 (0xFFFFFFFB), NOT +5!
    auto *z = ob.buildVReg(i32, "z");
    auto *five = ob.buildVReg(i32, "five");
    auto *neg5 = ob.buildVReg(i32, "neg5");

    // Trap guards: INT_MIN / -1, x / 0, 1 << 40 MUST NOT fold.
    auto *intMin = ob.buildVReg(i32, "int_min");
    auto *neg1 = ob.buildVReg(i32, "neg1");
    auto *divMin = ob.buildVReg(i32, "div_min");
    auto *divZero = ob.buildVReg(i32, "div_zero");
    auto *shlBig = ob.buildVReg(i32, "shl_big");
    auto *s1 = ob.buildVReg(i32, "s1");
    auto *s2 = ob.buildVReg(i32, "s2");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.MOV(z, ob.buildInt(i32, FlexInt(0, 32)));
    eb.MOV(five, ob.buildInt(i32, FlexInt(5, 32)));
    eb.SUB(neg5, z, five);

    eb.MOV(intMin, ob.buildInt(i32, FlexInt(std::numeric_limits<int32_t>::min(), 32)));
    eb.MOV(neg1, ob.buildInt(i32, FlexInt(int64_t{ -1 }, 32)));
    eb.SDIV(divMin, intMin, neg1);
    eb.SDIV(divZero, five, z);
    eb.SHL(shlBig, ob.buildInt(i32, FlexInt(1, 32)), ob.buildInt(i32, FlexInt(40, 32)));

    eb.ADD(s1, neg5, divMin);
    eb.ADD(s2, divZero, shlBig);
    eb.ADD(s1, s1, s2);
    eb.RET(s1);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *gvn = runPass<MirGvnPass>(ctx);
    ASSERT_NE(gvn, nullptr);

    bool foundNeg5 = false;
    int sdivCount = 0;
    int shlCount = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::MOV && inst->getOperandCount() >= 2 &&
            inst->getOperand(0) == neg5 && inst->getOperand(1)->getType() == MirOperandType::Integer)
        {
            const auto *imm = inst->getOperand(1)->get<MirInteger>();
            EXPECT_EQ(static_cast<uint32_t>(imm->getValue().getU64()), static_cast<uint32_t>(-5));
            foundNeg5 = true;
        }
        if (inst->getOpCode() == MirInstructionOpCode::SDIV)
            ++sdivCount;
        if (inst->getOpCode() == MirInstructionOpCode::SHL)
            ++shlCount;
    }

    EXPECT_TRUE(foundNeg5);
    EXPECT_EQ(sdivCount, 2);
    EXPECT_EQ(shlCount, 1);
}

TEST_F(MirGvnPassTest, TestStoreToLoadForwardingAndCallInvalidation)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();

    MirOperandBuilder ob(ctx);
    auto *i32 = types->i32();
    auto *i32Ptr = types->getPtr(i32);

    auto *obj0 = func->getStackFrame()->createStaticStackObj(i32);
    auto *obj1 = func->getStackFrame()->createStaticStackObj(i32);
    auto *stack0 = ob.buildRef(obj0); // escaping
    auto *stack1 = ob.buildRef(obj1); // non-escaping
    auto *val0 = ob.buildVReg(i32, "val0");
    auto *val1 = ob.buildVReg(i32, "val1");
    auto *ld0 = ob.buildVReg(i32, "ld0");
    auto *ld1 = ob.buildVReg(i32, "ld1");
    auto *addr0 = ob.buildVReg(i32Ptr, "addr0");
    auto *callee = ob.buildVReg(i32Ptr, "callee");
    auto *callRet = ob.buildVReg(i32, "cret");
    auto *sum = ob.buildVReg(i32, "sum");

    MirInstructionBuilder eb(ctx, entry, InsertionType::Append);
    eb.STORE(stack0, val0);
    eb.STORE(stack1, val1);
    eb.MOV(addr0, stack0);
    eb.CALL(callRet, callee, addr0);
    eb.LOAD(ld0, stack0); // Must NOT forward across CALL because stack0 escaped!
    eb.LOAD(ld1, stack1); // CAN forward across CALL because stack1 did NOT escape!
    eb.ADD(sum, ld0, ld1);
    eb.RET(sum);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    pm->addPass<MirAliasAnalysisPass>(ctx);
    auto *gvn = runPass<MirGvnPass>(ctx);
    ASSERT_NE(gvn, nullptr);
    EXPECT_EQ(gvn->getResult().m_loadsForwarded, 1u);

    int remainingLoads = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::LOAD)
        {
            ++remainingLoads;
            EXPECT_EQ(inst->getOperand(0), ld0);
        }
    }
    EXPECT_EQ(remainingLoads, 1);
}
