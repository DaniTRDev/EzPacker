#include "EzMirTestSuite.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionStackFrame.h"
#include "GlobalVar/MirGlobalVarBuilder.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

class MirAliasAnalysisPassTest : public MirTestSuiteAsGtest
{
};

TEST_F(MirAliasAnalysisPassTest, TestStackVsGlobalAndDisjointOffsets)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    MirGlobalVarBuilder gb(ctx);

    auto *i32 = types->i32();
    auto *i32Ptr = types->getPtr(i32);
    auto *gVar = gb.build(MirLinkage::Internal, i32, "g_aa", nullptr);

    // Note: stack slot 0 has MirId 0 (MIRID_INVALID == 0) — must still be tracked!
    auto *stackObj0 = func->getStackFrame()->createStaticStackObj(types->i64());
    auto *stackRef0 = ob.buildRef(stackObj0);
    auto *p0 = ob.buildVReg(i32Ptr, "p0");
    auto *p4 = ob.buildVReg(i32Ptr, "p4");
    auto *pg = ob.buildVReg(i32Ptr, "pg");
    ib.MOV(p0, stackRef0);
    ib.ADD(p4, p0, ob.buildInt(types->i64(), FlexInt(4, 64)));
    ib.MOV(pg, ob.buildRef(gVar, 0));

    auto *v0 = ob.buildVReg(i32, "v0");
    ib.LOAD(v0, p0);
    ib.RET(v0);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *aa = runPass<MirAliasAnalysisPass>(ctx);
    ASSERT_NE(aa, nullptr);

    MemoryLocation loc0 = aa->getLocation(func, p0, 4);
    MemoryLocation loc0Copy = aa->getLocation(func, stackRef0, 4);
    MemoryLocation loc4 = aa->getLocation(func, p4, 4);
    MemoryLocation locG = aa->getLocation(func, pg, 4);

    EXPECT_EQ(loc0.m_kind, MemoryLocation::BaseKind::StackObject);
    EXPECT_EQ(locG.m_kind, MemoryLocation::BaseKind::GlobalVar);

    EXPECT_EQ(aa->alias(func, loc0, loc0Copy), AliasResult::MustAlias);
    EXPECT_EQ(aa->alias(func, loc0, loc4), AliasResult::NoAlias);
    EXPECT_EQ(aa->alias(func, loc0, locG), AliasResult::NoAlias);
}

TEST_F(MirAliasAnalysisPassTest, TestEscapingVsNonEscapingStackSlot0AcrossCall)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    auto *i32 = types->i32();
    auto *i32Ptr = types->getPtr(i32);

    // stack[0] escapes via CALL; stack[1] does NOT escape.
    auto *obj0 = func->getStackFrame()->createStaticStackObj(i32);
    auto *obj1 = func->getStackFrame()->createStaticStackObj(i32);
    auto *stack0 = ob.buildRef(obj0);
    auto *stack1 = ob.buildRef(obj1);
    auto *addr0 = ob.buildVReg(i32Ptr, "addr0");
    ib.MOV(addr0, stack0);

    auto *callee = ob.buildVReg(i32Ptr, "callee");
    auto *callRet = ob.buildVReg(i32, "ret");
    auto *callInst = ib.CALL(callRet, callee, addr0);
    ib.RET(callRet);

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *aa = runPass<MirAliasAnalysisPass>(ctx);
    ASSERT_NE(aa, nullptr);

    MemoryLocation loc0 = aa->getLocation(func, stack0, 4);
    MemoryLocation loc1 = aa->getLocation(func, stack1, 4);

    EXPECT_TRUE(aa->isEscaped(func->getId(), MemoryLocation::BaseKind::StackObject, loc0.m_baseId));
    EXPECT_FALSE(aa->isEscaped(func->getId(), MemoryLocation::BaseKind::StackObject, loc1.m_baseId));

    EXPECT_EQ(aa->getModRefInfo(func, callInst, loc0), ModRefInfo::ModRef);
    EXPECT_EQ(aa->getModRefInfo(func, callInst, loc1), ModRefInfo::NoModRef);
}

TEST_F(MirAliasAnalysisPassTest, TestDynamicIndexingEscapesStackBase)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    auto *func = getTestFunc();
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    auto *i32 = types->i32();
    auto *i64 = types->i64();
    auto *i32Ptr = types->getPtr(i32);

    auto *obj0 = func->getStackFrame()->createStaticStackObj(i32);
    auto *stack0 = ob.buildRef(obj0);
    auto *idx = ob.buildVReg(i64, "idx");
    auto *dynPtr = ob.buildVReg(i32Ptr, "dyn_ptr");
    ib.ADD(dynPtr, stack0, idx);
    ib.STORE(dynPtr, ob.buildInt(i32, FlexInt(99, 32)));
    ib.RET(ob.buildInt(i32, FlexInt(0, 32)));

    auto *pm = getPassManager();
    pm->addPass<CodeFlowAnalysisPass>(ctx);
    auto *aa = runPass<MirAliasAnalysisPass>(ctx);
    ASSERT_NE(aa, nullptr);

    // Dynamic ADD causes stack[0] to be marked escaped so Unknown store aliases stack[0].
    MemoryLocation loc0 = aa->getLocation(func, stack0, 4);
    MemoryLocation locDyn = aa->getLocation(func, dynPtr, 4);
    EXPECT_TRUE(aa->isEscaped(func->getId(), MemoryLocation::BaseKind::StackObject, loc0.m_baseId));
    EXPECT_EQ(aa->alias(func, loc0, locDyn), AliasResult::MayAlias);
}
