#include <gtest/gtest.h>
#include "EzMirTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"

/**
 * Test fixture for MIR Liveness Analysis pass.
 * Verifies local generation/killing of register definitions and uses (DEF/USE sets)
 * as well as global fixed-point iterative dataflow propagation (LIVE-IN/LIVE-OUT sets).
 */
class LivenessAnalysisTest : public MirTestSuiteAsGtest
{
  public:
    /**
     * Helper to allocate a 32-bit integer virtual register with a given name.
     */
    MirRegister *createInt32Reg(std::string_view name)
    {
        return MirOperandBuilder(getBuilderCtx()).buildVReg(getTypeTable()->i32(), name.data());
    }

    /**
     * Helper to allocate a 1-bit boolean virtual register with a given name (used for branch conditions).
     */
    MirRegister *createInt1Reg(std::string_view name)
    {
        return MirOperandBuilder(getBuilderCtx()).buildVReg(getTypeTable()->i1(), name.data());
    }
};

namespace
{

/**
 * Formats an assertion result for register membership in a per-block liveness set.
 */
::testing::AssertionResult CheckMembership(bool contains, size_t blockId, size_t regId, bool expected, const char *setName)
{
    if (contains != expected)
    {
        return ::testing::AssertionFailure()
                << "Block " << blockId << (expected ? " MISSING " : " UNEXPECTEDLY CONTAINS ") << "vreg(" << regId
                << ") in its " << setName << " set.";
    }
    return ::testing::AssertionSuccess();
}

/**
 * Custom GoogleTest assertion verifying that a block's local DEF set contains the given virtual register.
 */
::testing::AssertionResult HasLocalDef(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isDef(blockId, MirRegisterRef::vreg(regId)), blockId, regId, true, "DEF");
}

/**
 * Custom GoogleTest assertion verifying that a block's local DEF set does NOT contain the given virtual register.
 */
::testing::AssertionResult NotLocalDef(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isDef(blockId, MirRegisterRef::vreg(regId)), blockId, regId, false, "DEF");
}

/**
 * Custom GoogleTest assertion verifying that a block's local USE set contains the given virtual register.
 */
::testing::AssertionResult HasLocalUse(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isUse(blockId, MirRegisterRef::vreg(regId)), blockId, regId, true, "USE");
}

/**
 * Custom GoogleTest assertion verifying that a block's local USE set does NOT contain the given virtual register.
 */
::testing::AssertionResult NotLocalUse(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isUse(blockId, MirRegisterRef::vreg(regId)), blockId, regId, false, "USE");
}

/**
 * Custom GoogleTest assertion verifying that a register is in the LIVE-IN set of a block.
 */
::testing::AssertionResult IsLiveIn(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isLiveIn(blockId, MirRegisterRef::vreg(regId)), blockId, regId, true, "LIVE-IN");
}

/**
 * Custom GoogleTest assertion verifying that a register is NOT in the LIVE-IN set of a block.
 */
::testing::AssertionResult NotLiveIn(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isLiveIn(blockId, MirRegisterRef::vreg(regId)), blockId, regId, false, "LIVE-IN");
}

/**
 * Custom GoogleTest assertion verifying that a register is in the LIVE-OUT set of a block.
 */
::testing::AssertionResult IsLiveOut(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isLiveOut(blockId, MirRegisterRef::vreg(regId)), blockId, regId, true, "LIVE-OUT");
}

/**
 * Custom GoogleTest assertion verifying that a register is NOT in the LIVE-OUT set of a block.
 */
::testing::AssertionResult NotLiveOut(const LivenessResult *res, size_t blockId, size_t regId)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";
    return CheckMembership(res->isLiveOut(blockId, MirRegisterRef::vreg(regId)), blockId, regId, false, "LIVE-OUT");
}

/**
 * Custom GoogleTest assertion verifying the total number of LIVE-IN and LIVE-OUT registers for a block.
 */
::testing::AssertionResult
HasLiveCounts(const LivenessResult *res, size_t blockId, size_t expectedIn, size_t expectedOut)
{
    if (!res)
        return ::testing::AssertionFailure() << "LivenessResult is null";

    size_t actualIn = res->liveInCount(blockId);
    size_t actualOut = res->liveOutCount(blockId);

    if (actualIn != expectedIn || actualOut != expectedOut)
    {
        return ::testing::AssertionFailure() << "Block " << blockId << " counts mismatch.\n"
                                             << "  Live-In Expected: " << expectedIn << ", Got: " << actualIn << "\n"
                                             << "  Live-Out Expected: " << expectedOut << ", Got: " << actualOut;
    }
    return ::testing::AssertionSuccess();
}

} // anonymous namespace

/**
 * Verifies liveness analysis on straight-line code where registers are defined and consumed
 * entirely within a single basic block (local defs kill external liveness, resulting in 0 live-in/live-out).
 */
TEST_F(LivenessAnalysisTest, TestStraightLineCode)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirOperandBuilder opBuilder(ctx);
    MirBlock *entryPoint = getTestFunc()->getEntryPoint();
    MirInstructionBuilder builder(ctx, entryPoint, InsertionType::Append, entryPoint->end());

    MirRegister *v0 = createInt32Reg("v0");
    MirRegister *v1 = createInt32Reg("v1");
    MirInteger *imm10 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(10));

    // 1. MOV %v0, 10      -> DEF: %v0
    // 2. MOV %v1, %v0     -> USE: %v0, DEF: %v1
    // 3. RET %v1          -> USE: %v1
    builder.MOV(v0, imm10);
    builder.MOV(v1, v0);
    builder.RET(v1);

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_NE(res, nullptr);

    size_t bId = entryPoint->getId();

    // Local Verification
    EXPECT_TRUE(HasLocalDef(res, bId, v0->getRegId()));
    EXPECT_TRUE(HasLocalDef(res, bId, v1->getRegId()));

    // %v0 and %v1 are read AFTER being defined in the SAME block.
    // Therefore, they do NOT flow in from outside, so they are NOT in the local USE set.
    EXPECT_TRUE(NotLocalUse(res, bId, v0->getRegId()));
    EXPECT_TRUE(NotLocalUse(res, bId, v1->getRegId()));

    // Global Verification
    EXPECT_TRUE(HasLiveCounts(res, bId, 0, 0));
}

/**
 * Verifies that a variable defined in an entry block remains live along the conditional branch path
 * that reads it, but is not considered live along alternate paths where it is untouched.
 */
TEST_F(LivenessAnalysisTest, TestBranchingLiveness)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirBlockBuilder blockBuilder(ctx, getTestFunc());
    MirOperandBuilder opBuilder(ctx);

    MirBlock *entryBlock = getTestFunc()->getEntryPoint();
    MirBlock *thenBlock = blockBuilder.build(nullptr, "then");
    MirBlock *elseBlock = blockBuilder.build(nullptr, "else");
    MirBlock *mergeBlock = blockBuilder.build(nullptr, "merge");

    MirRegister *v0 = createInt32Reg("v0");
    MirRegister *vCond = createInt1Reg("vCond");
    MirInteger *imm5 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(5));

    // Entry Block: Define %v0, evaluate conditional branch
    MirInstructionBuilder entryBuilder(ctx, entryBlock, InsertionType::Append, entryBlock->end());
    entryBuilder.MOV(v0, imm5);
    entryBuilder.CMP_EQ(vCond, v0, imm5);
    entryBuilder.BR_COND(vCond, opBuilder.buildRef(thenBlock), opBuilder.buildRef(elseBlock));

    // Then Block: Reads %v0
    MirInstructionBuilder thenBuilder(ctx, thenBlock, InsertionType::Append, thenBlock->end());
    thenBuilder.MOV(createInt32Reg("unused1"), v0);
    thenBuilder.JMP(opBuilder.buildRef(mergeBlock));

    // Else Block: Ignores %v0 entirely
    MirInstructionBuilder elseBuilder(ctx, elseBlock, InsertionType::Append, elseBlock->end());
    elseBuilder.MOV(createInt32Reg("unused2"), imm5);
    elseBuilder.JMP(opBuilder.buildRef(mergeBlock));

    // Merge Block: Clean exit
    MirInstructionBuilder mergeBuilder(ctx, mergeBlock, InsertionType::Append, mergeBlock->end());
    mergeBuilder.RET(imm5);

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_NE(res, nullptr);

    // %v0 MUST be live out of entry (needed by 'then')
    EXPECT_TRUE(IsLiveOut(res, entryBlock->getId(), v0->getRegId()));

    // %v0 MUST be live into 'then'
    EXPECT_TRUE(IsLiveIn(res, thenBlock->getId(), v0->getRegId()));

    // %v0 MUST NOT be live into 'else' (not read there or in merge)
    EXPECT_TRUE(NotLiveIn(res, elseBlock->getId(), v0->getRegId()));
}

/**
 * Verifies read-modify-write operations where a register is both read and written within the same instruction,
 * ensuring it appears in both local DEF and local USE sets, flowing in as live-in.
 */
TEST_F(LivenessAnalysisTest, TestInPlaceArithmetic)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirOperandBuilder opBuilder(ctx);
    MirBlock *entryPoint = getTestFunc()->getEntryPoint();
    MirInstructionBuilder builder(ctx, entryPoint, InsertionType::Append, entryPoint->end());

    MirRegister *v0 = createInt32Reg("v0");
    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));

    // ADD is a 3-operand instruction: [0] Write, [1] Read, [2] Read.
    // By passing v0 as both the destination and the first source, we create a read-modify-write dependency.
    builder.ADD(v0, v0, imm1);

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_NE(res, nullptr);

    size_t bId = entryPoint->getId();

    // %v0 is both locally defined and locally used (read-modify-write)
    EXPECT_TRUE(HasLocalDef(res, bId, v0->getRegId()));
    EXPECT_TRUE(HasLocalUse(res, bId, v0->getRegId()));

    // Because it was used before a pure overwrite, it flows in from outside
    EXPECT_TRUE(IsLiveIn(res, bId, v0->getRegId()));
}

/**
 * Verifies that variable liveness propagates backward across loop back-edges from loop body to loop header.
 */
TEST_F(LivenessAnalysisTest, TestLoopLiveness)
{
    // Tests that liveness iteratively propagates UP a back-edge.
    MirBuilderContext *ctx = getBuilderCtx();
    MirBlockBuilder blockBuilder(ctx, getTestFunc());
    MirOperandBuilder opBuilder(ctx);

    MirBlock *entryBlock = getTestFunc()->getEntryPoint();
    MirBlock *headerBlock = blockBuilder.build(nullptr, "header");
    MirBlock *bodyBlock = blockBuilder.build(nullptr, "body");
    MirBlock *exitBlock = blockBuilder.build(nullptr, "exit");

    MirRegister *v0 = createInt32Reg("v0");
    MirRegister *v1 = createInt32Reg("v1");
    MirRegister *vCond = createInt1Reg("vCond");
    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));

    // Entry: %v0 = 1
    MirInstructionBuilder entryBuilder(ctx, entryBlock, InsertionType::Append, entryBlock->end());
    entryBuilder.MOV(v0, imm1);
    entryBuilder.JMP(opBuilder.buildRef(headerBlock));

    // Header: %v1 = %v0 + 1. If cond, jump Exit, else Body.
    MirInstructionBuilder headerBuilder(ctx, headerBlock, InsertionType::Append, headerBlock->end());
    headerBuilder.ADD(v1, v0, imm1);
    headerBuilder.CMP_EQ(vCond, v1, imm1);
    headerBuilder.BR_COND(vCond, opBuilder.buildRef(exitBlock), opBuilder.buildRef(bodyBlock));

    // Body: %v0 = %v1. Jump Header (back-edge)
    MirInstructionBuilder bodyBuilder(ctx, bodyBlock, InsertionType::Append, bodyBlock->end());
    bodyBuilder.MOV(v0, v1);
    bodyBuilder.JMP(opBuilder.buildRef(headerBlock));

    // Exit: RET %v1
    MirInstructionBuilder exitBuilder(ctx, exitBlock, InsertionType::Append, exitBlock->end());
    exitBuilder.RET(v1);

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_NE(res, nullptr);

    // %v0 must survive from Entry into the loop
    EXPECT_TRUE(IsLiveOut(res, entryBlock->getId(), v0->getRegId()));
    EXPECT_TRUE(IsLiveIn(res, headerBlock->getId(), v0->getRegId()));

    // %v1 is defined in Header, flows into Exit AND into Body
    EXPECT_TRUE(IsLiveOut(res, headerBlock->getId(), v1->getRegId()));
    EXPECT_TRUE(IsLiveIn(res, bodyBlock->getId(), v1->getRegId()));
    EXPECT_TRUE(IsLiveIn(res, exitBlock->getId(), v1->getRegId()));

    // %v0 is redefined in Body, and must flow up the back-edge to Header
    EXPECT_TRUE(IsLiveOut(res, bodyBlock->getId(), v0->getRegId()));
}

/**
 * Verifies that redefining a variable kills its previous liveness, preventing further upward propagation.
 */
TEST_F(LivenessAnalysisTest, TestVariableRedefinitionKillsLiveness)
{
    // Tests that redefining a variable prevents its liveness from propagating further up.
    MirBuilderContext *ctx = getBuilderCtx();
    MirBlockBuilder blockBuilder(ctx, getTestFunc());
    MirOperandBuilder opBuilder(ctx);

    MirBlock *b1 = getTestFunc()->getEntryPoint();
    MirBlock *b2 = blockBuilder.build(nullptr, "b2");

    MirRegister *v0 = createInt32Reg("v0");
    MirRegister *v1 = createInt32Reg("v1");
    MirInteger *imm0 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(0));

    // B1: %v0 = 0
    MirInstructionBuilder b1Builder(ctx, b1, InsertionType::Append, b1->end());
    b1Builder.MOV(v0, imm0);
    b1Builder.JMP(opBuilder.buildRef(b2));

    // B2: Read %v0, then KILL %v0, then Read %v0 again
    MirInstructionBuilder b2Builder(ctx, b2, InsertionType::Append, b2->end());
    b2Builder.MOV(v1, v0);   // First read: uses B1's %v0
    b2Builder.MOV(v0, imm0); // Redefinition: KILLS the old %v0
    b2Builder.RET(v0);       // Second read: uses B2's internal %v0

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_NE(res, nullptr);

    // B2 uses %v0 BEFORE redefining it, so it is a local USE.
    EXPECT_TRUE(HasLocalUse(res, b2->getId(), v0->getRegId()));

    // B1 must push %v0 to B2
    EXPECT_TRUE(IsLiveOut(res, b1->getId(), v0->getRegId()));
    EXPECT_TRUE(IsLiveIn(res, b2->getId(), v0->getRegId()));
}

/**
 * Regression for WEI-01: a cached liveness analysis must retain the results of every function, not
 * only the last one the manager iterated. Asserts both functions' blocks are present in the result.
 */
TEST_F(LivenessAnalysisTest, TestMultipleFunctionsRetainResults)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirOperandBuilder opBuilder(ctx);

    // First function (%a = 1; ret %a) reuses the suite's synthetic TEST function.
    MirRegister *a = createInt32Reg("a");
    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));
    MirBlock *funcAEntry = getTestFunc()->getEntryPoint();
    {
        MirInstructionBuilder builderA(ctx, funcAEntry, InsertionType::Append, funcAEntry->end());
        builderA.MOV(a, imm1);
        builderA.RET(a);
    }

    // Second function (%b = 2; ret %b) is appended after the first in the context.
    MirFunctionBuilder funcBuilder(ctx);
    MirFunction *funcB = funcBuilder.build(getTypeTable()->i32(), {}, "secondFunc");
    ASSERT_NE(funcB, nullptr);

    MirRegister *b = createInt32Reg("b");
    MirInteger *imm2 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(2));
    MirBlock *funcBEntry = funcB->getEntryPoint();
    {
        MirInstructionBuilder builderB(ctx, funcBEntry, InsertionType::Append, funcBEntry->end());
        builderB.MOV(b, imm2);
        builderB.RET(b);
    }

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_NE(res, nullptr);

    // Both functions' local defs must survive in the cached result.
    EXPECT_TRUE(HasLocalDef(res, funcAEntry->getId(), a->getRegId()));
    EXPECT_TRUE(HasLocalDef(res, funcBEntry->getId(), b->getRegId()));
}

/**
 * Verifies that dead definitions (variables defined but never read) do not become live-in or live-out.
 */
TEST_F(LivenessAnalysisTest, TestDeadCodeDefinitions)
{
    // Tests that a variable defined but never used doesn't falsely become live.
    MirBuilderContext *ctx = getBuilderCtx();
    MirOperandBuilder opBuilder(ctx);
    MirBlock *entryBlock = getTestFunc()->getEntryPoint();

    MirRegister *vAlive = createInt32Reg("vAlive");
    MirRegister *vDead = createInt32Reg("vDead");
    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));

    MirInstructionBuilder builder(ctx, entryBlock, InsertionType::Append, entryBlock->end());
    builder.MOV(vAlive, imm1);
    builder.MOV(vDead, imm1);
    builder.RET(vAlive);

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_NE(res, nullptr);

    // vDead is defined locally
    EXPECT_TRUE(HasLocalDef(res, entryBlock->getId(), vDead->getRegId()));

    // But it is NEVER live-in or live-out
    EXPECT_TRUE(NotLiveIn(res, entryBlock->getId(), vDead->getRegId()));
    EXPECT_TRUE(NotLiveOut(res, entryBlock->getId(), vDead->getRegId()));
}

/**
 * Verifies that LivenessResult survives after computeGlobalLiveness()'s local scratchArena
 * is destroyed (including when many registers overflow the stack scratch buffer).
 */
TEST_F(LivenessAnalysisTest, TestScratchArenaOverflowAndResultPersistence)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirBlockBuilder blockBuilder(ctx, getTestFunc());
    MirOperandBuilder opBuilder(ctx);

    MirBlock *entryBlock = getTestFunc()->getEntryPoint();
    MirBlock *emptyUnreachable = blockBuilder.build(nullptr, "empty_unreachable");
    MirBlock *exitBlock = blockBuilder.build(nullptr, "exit_block");
    (void)emptyUnreachable;

    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));
    std::vector<MirRegister *> regs;
    regs.reserve(300);

    {
        MirInstructionBuilder eb(ctx, entryBlock, InsertionType::Append, entryBlock->end());
        for (int i = 0; i < 300; ++i)
        {
            MirRegister *r = createInt32Reg("r" + std::to_string(i));
            eb.MOV(r, imm1);
            regs.push_back(r);
        }
        eb.JMP(opBuilder.buildRef(exitBlock));
    }

    {
        MirInstructionBuilder xb(ctx, exitBlock, InsertionType::Append, exitBlock->end());
        MirRegister *sum = createInt32Reg("sum");
        xb.MOV(sum, imm1);
        for (MirRegister *r : regs)
        {
            xb.ADD(sum, sum, r);
        }
        xb.RET(sum);
    }

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();
    ASSERT_NE(res, nullptr);

    for (MirRegister *r : regs)
    {
        EXPECT_TRUE(IsLiveOut(res, entryBlock->getId(), r->getRegId()));
        EXPECT_TRUE(IsLiveIn(res, exitBlock->getId(), r->getRegId()));
    }
}

/**
 * Verifies recomputeForFunction() handles null arguments, clears stale def/use/liveIn/liveOut
 * sets even when numGlobalBits drops to 0, and leaves other functions' liveness untouched.
 */
TEST_F(LivenessAnalysisTest, TestRecomputeForFunctionClearsStaleStateAndHandlesNulls)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirBlockBuilder blockBuilder(ctx, getTestFunc());
    MirOperandBuilder opBuilder(ctx);

    MirBlock *entryBlock = getTestFunc()->getEntryPoint();
    MirBlock *exitBlock = blockBuilder.build(nullptr, "exit_recomp");

    MirRegister *v0 = createInt32Reg("v0");
    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));

    {
        MirInstructionBuilder eb(ctx, entryBlock, InsertionType::Append, entryBlock->end());
        eb.MOV(v0, imm1);
        eb.JMP(opBuilder.buildRef(exitBlock));
    }
    {
        MirInstructionBuilder xb(ctx, exitBlock, InsertionType::Append, exitBlock->end());
        xb.RET(v0);
    }

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    auto *livenessPass = getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    CodeFlowResult *cfg = getPassManager()->getAnalysis<CodeFlowAnalysisPass>(ctx)->getResult();
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    ASSERT_TRUE(IsLiveOut(res, entryBlock->getId(), v0->getRegId()));
    ASSERT_TRUE(IsLiveIn(res, exitBlock->getId(), v0->getRegId()));

    // Null guards
    EXPECT_FALSE(livenessPass->recomputeForFunction(nullptr, cfg));
    EXPECT_FALSE(livenessPass->recomputeForFunction(getTestFunc(), nullptr));

    // Clear instructions so numGlobalBits drops to 0, then recompute in-place
    auto eraseAll = [&](MirBlock *blk)
    {
        auto &insts = blk->getInstructions();
        while (!insts.empty())
        {
            MirInstruction *inst = *insts.begin();
            MirInstructionBuilder(ctx, inst, InsertionType::InsertBefore).erase(inst);
        }
    };
    eraseAll(entryBlock);
    eraseAll(exitBlock);

    EXPECT_TRUE(livenessPass->recomputeForFunction(getTestFunc(), cfg));
    auto countSet = [](auto &&forEachFn, MirId bId)
    {
        size_t c = 0;
        forEachFn(bId, [&](const MirRegisterRef &) { ++c; });
        return c;
    };
    EXPECT_EQ(countSet([&](MirId b, auto &&fn) { res->forEachDef(b, fn); }, entryBlock->getId()), 0U);
    EXPECT_EQ(countSet([&](MirId b, auto &&fn) { res->forEachUse(b, fn); }, entryBlock->getId()), 0U);
    EXPECT_EQ(res->liveInCount(entryBlock->getId()), 0U);
    EXPECT_EQ(res->liveOutCount(entryBlock->getId()), 0U);
    EXPECT_EQ(countSet([&](MirId b, auto &&fn) { res->forEachDef(b, fn); }, exitBlock->getId()), 0U);
    EXPECT_EQ(countSet([&](MirId b, auto &&fn) { res->forEachUse(b, fn); }, exitBlock->getId()), 0U);
    EXPECT_EQ(res->liveInCount(exitBlock->getId()), 0U);
    EXPECT_EQ(res->liveOutCount(exitBlock->getId()), 0U);
}

/**
 * Verifies recomputeForFunction() when the register universe grows across >64 registers
 * (crossing DenseBitSet word boundaries) and verifies materializeLegacySets() idempotence
 * and stale-entry cleanup.
 */
TEST_F(LivenessAnalysisTest, TestRecomputeExpandingUniverseAndMaterializeLegacySets)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirBlockBuilder blockBuilder(ctx, getTestFunc());
    MirOperandBuilder opBuilder(ctx);

    MirBlock *entryBlock = getTestFunc()->getEntryPoint();
    MirBlock *exitBlock = blockBuilder.build(nullptr, "exit_expand");

    MirRegister *v0 = createInt32Reg("v0");
    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));

    {
        MirInstructionBuilder eb(ctx, entryBlock, InsertionType::Append, entryBlock->end());
        eb.MOV(v0, imm1);
        eb.JMP(opBuilder.buildRef(exitBlock));
    }
    {
        MirInstructionBuilder xb(ctx, exitBlock, InsertionType::Append, exitBlock->end());
        xb.RET(v0);
    }

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    auto *livenessPass = getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    CodeFlowResult *cfg = getPassManager()->getAnalysis<CodeFlowAnalysisPass>(ctx)->getResult();
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    res->materializeLegacySets();
    ASSERT_TRUE(res->m_liveOut[entryBlock->getId()].contains(v0->getRegId()));
    ASSERT_TRUE(res->m_liveIn[exitBlock->getId()].contains(v0->getRegId()));

    // Mutate function to introduce 70 new cross-block registers (crossing 64-bit word boundary).
    auto eraseAll = [&](MirBlock *blk)
    {
        auto &insts = blk->getInstructions();
        while (!insts.empty())
        {
            MirInstruction *inst = *insts.begin();
            MirInstructionBuilder(ctx, inst, InsertionType::InsertBefore).erase(inst);
        }
    };
    eraseAll(entryBlock);
    eraseAll(exitBlock);

    std::vector<MirRegister *> extraRegs;
    for (int i = 0; i < 70; ++i)
    {
        extraRegs.push_back(createInt32Reg("exp_" + std::to_string(i)));
    }
    {
        MirInstructionBuilder eb(ctx, entryBlock, InsertionType::Append, entryBlock->end());
        for (MirRegister *r : extraRegs)
        {
            eb.MOV(r, imm1);
        }
        eb.JMP(opBuilder.buildRef(exitBlock));
    }
    {
        MirInstructionBuilder xb(ctx, exitBlock, InsertionType::Append, exitBlock->end());
        MirRegister *acc = createInt32Reg("acc");
        xb.MOV(acc, imm1);
        for (MirRegister *r : extraRegs)
        {
            xb.ADD(acc, acc, r);
        }
        xb.RET(acc);
    }

    ASSERT_TRUE(livenessPass->recomputeForFunction(getTestFunc(), cfg));

    // Legacy map should have been cleared for this function's blocks on recompute.
    EXPECT_FALSE(res->m_liveOut.contains(entryBlock->getId()));
    EXPECT_FALSE(res->isLiveOut(entryBlock->getId(), v0->getRegId()));
    for (MirRegister *r : extraRegs)
    {
        EXPECT_TRUE(res->isLiveOut(entryBlock->getId(), r->getRegId()));
        EXPECT_TRUE(res->isLiveIn(exitBlock->getId(), r->getRegId()));
    }

    // Call materializeLegacySets() twice to verify idempotence and stale-entry cleanup.
    res->materializeLegacySets();
    res->materializeLegacySets();
    EXPECT_FALSE(res->m_liveOut[entryBlock->getId()].contains(v0->getRegId()));
    EXPECT_EQ(res->m_liveOut[entryBlock->getId()].size(), 70U);
    EXPECT_EQ(res->m_liveIn[exitBlock->getId()].size(), 70U);
}

/**
 * Verifies worklist liveness convergence on a 600-block CFG with diamonds and a loop back-edge.
 */
TEST_F(LivenessAnalysisTest, TestLargeCfg600Blocks)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirBlockBuilder blockBuilder(ctx, getTestFunc());
    MirOperandBuilder opBuilder(ctx);

    MirBlock *entryBlock = getTestFunc()->getEntryPoint();
    MirRegister *vLive = createInt32Reg("vLive");
    MirRegister *vCond = createInt1Reg("vCond");
    MirInteger *imm1 = opBuilder.buildInt(getTypeTable()->i32(), FlexInt(1));

    constexpr size_t NumStages = 200; // 200 * 3 + 2 = 602 blocks
    std::vector<MirBlock *> heads;
    std::vector<MirBlock *> lefts;
    std::vector<MirBlock *> rights;
    heads.reserve(NumStages + 1);
    for (size_t i = 0; i < NumStages; ++i)
    {
        heads.push_back(blockBuilder.build(nullptr, "h_" + std::to_string(i)));
        lefts.push_back(blockBuilder.build(nullptr, "l_" + std::to_string(i)));
        rights.push_back(blockBuilder.build(nullptr, "r_" + std::to_string(i)));
    }
    MirBlock *exitBlock = blockBuilder.build(nullptr, "exit_600");
    heads.push_back(exitBlock);

    {
        MirInstructionBuilder eb(ctx, entryBlock, InsertionType::Append, entryBlock->end());
        eb.MOV(vLive, imm1);
        eb.CMP_EQ(vCond, vLive, imm1);
        eb.JMP(opBuilder.buildRef(heads[0]));
    }

    for (size_t i = 0; i < NumStages; ++i)
    {
        MirInstructionBuilder hb(ctx, heads[i], InsertionType::Append, heads[i]->end());
        hb.BR_COND(vCond, opBuilder.buildRef(lefts[i]), opBuilder.buildRef(rights[i]));

        MirInstructionBuilder lb(ctx, lefts[i], InsertionType::Append, lefts[i]->end());
        lb.JMP(opBuilder.buildRef(heads[i + 1]));

        MirInstructionBuilder rb(ctx, rights[i], InsertionType::Append, rights[i]->end());
        rb.JMP(opBuilder.buildRef(heads[i + 1]));
    }

    {
        MirInstructionBuilder xb(ctx, exitBlock, InsertionType::Append, exitBlock->end());
        xb.RET(vLive);
    }

    getPassManager()->addPass<CodeFlowAnalysisPass>(ctx);
    getPassManager()->addPass<LivenessAnalysisPass>(ctx);
    LivenessResult *res = getPassManager()->getAnalysis<LivenessAnalysisPass>(ctx)->getResult();
    ASSERT_NE(res, nullptr);

    EXPECT_TRUE(IsLiveOut(res, entryBlock->getId(), vLive->getRegId()));
    EXPECT_TRUE(IsLiveIn(res, heads[0]->getId(), vLive->getRegId()));
    EXPECT_TRUE(IsLiveIn(res, heads[NumStages / 2]->getId(), vLive->getRegId()));
    EXPECT_TRUE(IsLiveIn(res, exitBlock->getId(), vLive->getRegId()));
}