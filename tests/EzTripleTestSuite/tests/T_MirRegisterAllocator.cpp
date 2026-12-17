#include "EzTripleTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Function/CallingConvDesc.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirRegisterBank.h"
#include "Operand/MirRegisterClass.h"
#include "RegisterAllocator/MirRegisterAllocator.h"
#include "RegisterAllocator/MirRegisterAllocatorPass.h"
#include "Type/MirTypeTable.h"
#include "X86_64TargetDesc.h"
#include "X86_64RegisterAllocator.h"
#include "x86_64TargetInstructionTable.h"

/**
 * Fixture for interference-graph construction, coloring, spilling, and the register allocator pass.
 */
class MirRegisterAllocatorTest : public EzTripleTestSuite
{
  protected:
    // Resets the mock register allocator counters before each test.
    void SetUp() override
    {
        EzTripleTestSuite::SetUp();
        auto *mockAlloc = getTargetDesc()->getMockRegisterAllocator();
        if (mockAlloc)
        {
            mockAlloc->reset();
        }
    }
};

// ============================================================================
// 1. Interference Graph Construction Tests
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestInterferenceGraphNonOverlapping)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("non_overlapping", typeTable->i32());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i32(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i32(), "v1", nullptr, gpr);
    auto *retReg = ob.buildVReg(typeTable->i32(), "retReg", nullptr, gpr);
    auto *imm10 = ob.buildInt(typeTable->i32(), FlexInt(10));
    auto *imm20 = ob.buildInt(typeTable->i32(), FlexInt(20));

    // v0 defined and consumed before v1 is defined:
    // MOV v0, 10
    // MOV retReg, v0   (v0 dies here)
    // MOV v1, 20       (v1 starts here)
    // ADD retReg, retReg, v1
    // RET retReg
    ib.MOV(v0, imm10);
    ib.MOV(retReg, v0);
    ib.MOV(v1, imm20);
    ib.ADD(retReg, retReg, v1);
    ib.RET(retReg);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    auto *livenessPass = passManager.getAnalysis<LivenessAnalysisPass>(ctx);
    ASSERT_NE(livenessPass, nullptr);
    auto *livenessResult = livenessPass->getResult();
    ASSERT_NE(livenessResult, nullptr);

    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();
    ASSERT_NE(allocator, nullptr);

    bool buildOk = allocator->buildInterferenceGraph(livenessResult, &regCtx);
    EXPECT_TRUE(buildOk);

    // v0 and v1 must NOT interfere
    ASSERT_TRUE(regCtx.hasNode(v0->getRef()));
    EXPECT_FALSE(regCtx.hasEdge(v0->getRef(), v1->getRef()));

    ASSERT_TRUE(regCtx.hasNode(v1->getRef()));
    EXPECT_FALSE(regCtx.hasEdge(v1->getRef(), v0->getRef()));
}

// Verifies simultaneously live virtual registers interfere symmetrically.
TEST_F(MirRegisterAllocatorTest, TestInterferenceGraphOverlapping)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("overlapping", typeTable->i32());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i32(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i32(), "v1", nullptr, gpr);
    auto *v2 = ob.buildVReg(typeTable->i32(), "v2", nullptr, gpr);
    auto *imm10 = ob.buildInt(typeTable->i32(), FlexInt(10));
    auto *imm20 = ob.buildInt(typeTable->i32(), FlexInt(20));

    // MOV v0, 10
    // MOV v1, 20       (v0 is still live!)
    // ADD v2, v0, v1   (both v0 and v1 read here)
    // RET v2
    ib.MOV(v0, imm10);
    ib.MOV(v1, imm20);
    ib.ADD(v2, v0, v1);
    ib.RET(v2);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    auto *livenessPass = passManager.getAnalysis<LivenessAnalysisPass>(ctx);
    ASSERT_NE(livenessPass, nullptr);
    auto *livenessResult = livenessPass->getResult();
    ASSERT_NE(livenessResult, nullptr);

    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();
    ASSERT_NE(allocator, nullptr);

    bool buildOk = allocator->buildInterferenceGraph(livenessResult, &regCtx);
    EXPECT_TRUE(buildOk);

    // v0 and v1 MUST interfere with each other symmetrically
    ASSERT_TRUE(regCtx.hasNode(v0->getRef()));
    EXPECT_TRUE(regCtx.hasEdge(v0->getRef(), v1->getRef()));

    ASSERT_TRUE(regCtx.hasNode(v1->getRef()));
    EXPECT_TRUE(regCtx.hasEdge(v1->getRef(), v0->getRef()));
}

// ============================================================================
// 2. Degree Evaluation & Reserved Registers
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestDegreeEvaluationAndReservedRegs)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("degree_eval", typeTable->i32());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i32(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i32(), "v1", nullptr, gpr);
    auto *v2 = ob.buildVReg(typeTable->i32(), "v2", nullptr, gpr);
    auto *imm = ob.buildInt(typeTable->i32(), FlexInt(1));

    ib.MOV(v0, imm);
    ib.MOV(v1, imm);
    ib.ADD(v2, v0, v1);
    ib.RET(v2);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();
    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();

    allocator->buildInterferenceGraph(livenessResult, &regCtx);
    allocator->evaluateInterferenceGraphDegree(&regCtx);

    // Virtual registers have degree equal to their neighbor count
    EXPECT_EQ(regCtx.getDegree(v0->getRef()), regCtx.getNeighborCount(v0->getRef()));
    EXPECT_EQ(regCtx.getDegree(v1->getRef()), regCtx.getNeighborCount(v1->getRef()));

    // Frame pointer must be marked reserved
    auto *cc = getTargetDesc()->getMockCallingConv();
    if (cc->hasFramePointer(func))
    {
        EXPECT_TRUE(regCtx.m_reservedRegs.contains(cc->getFramePointerReg()));
    }
}

// ============================================================================
// 3. Graph Simplification & Color Selection
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestSimplificationAndColorSelection)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("color_select", typeTable->i32());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i32(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i32(), "v1", nullptr, gpr);
    auto *v2 = ob.buildVReg(typeTable->i32(), "v2", nullptr, gpr);
    auto *imm = ob.buildInt(typeTable->i32(), FlexInt(42));

    ib.MOV(v0, imm);
    ib.MOV(v1, imm);
    ib.ADD(v2, v0, v1);
    ib.RET(v2);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();
    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();

    allocator->buildInterferenceGraph(livenessResult, &regCtx);
    allocator->evaluateInterferenceGraphDegree(&regCtx);

    bool simplifyOk = allocator->simplify(&regCtx);
    EXPECT_TRUE(simplifyOk);
    EXPECT_EQ(regCtx.getSelectStackSize(), 3);

    bool selectOk = allocator->selectColors(&regCtx);
    EXPECT_TRUE(selectOk);

    // Verify all 3 virtual registers received physical registers
    ASSERT_TRUE(regCtx.m_allocatedRegs.contains(v0->getRef()));
    ASSERT_TRUE(regCtx.m_allocatedRegs.contains(v1->getRef()));
    ASSERT_TRUE(regCtx.m_allocatedRegs.contains(v2->getRef()));

    MirRegisterRef p0 = regCtx.m_allocatedRegs[v0->getRef()];
    MirRegisterRef p1 = regCtx.m_allocatedRegs[v1->getRef()];
    MirRegisterRef p2 = regCtx.m_allocatedRegs[v2->getRef()];

    EXPECT_TRUE(p0.isPhysical());
    EXPECT_TRUE(p1.isPhysical());
    EXPECT_TRUE(p2.isPhysical());

    // Interfering registers must not share colors
    EXPECT_NE(p0, p1);

    // Reserved registers (FP/SP) must not be allocated
    auto *cc = getTargetDesc()->getMockCallingConv();
    EXPECT_NE(p0, cc->getFramePointerReg());
    EXPECT_NE(p1, cc->getFramePointerReg());
    EXPECT_NE(p2, cc->getFramePointerReg());
    EXPECT_NE(p0, cc->getStackPointerReg());
    EXPECT_NE(p1, cc->getStackPointerReg());
    EXPECT_NE(p2, cc->getStackPointerReg());
}

// ============================================================================
// 4. MIR Operand Rewriting Tests
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestRewriteColorsInMir)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("rewrite_colors", typeTable->i32());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i32(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i32(), "v1", nullptr, gpr);
    auto *v2 = ob.buildVReg(typeTable->i32(), "v2", nullptr, gpr);
    auto *imm = ob.buildInt(typeTable->i32(), FlexInt(5));

    ib.MOV(v0, imm);
    ib.MOV(v1, imm);
    ib.ADD(v2, v0, v1);
    ib.RET(v2);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();
    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();

    allocator->buildInterferenceGraph(livenessResult, &regCtx);
    allocator->evaluateInterferenceGraphDegree(&regCtx);
    allocator->simplify(&regCtx);
    allocator->selectColors(&regCtx);

    // Perform MIR rewrite
    allocator->rewriteColors(&regCtx);

    // Verify all registers in all instructions are now physical
    for (MirInstruction *inst : entry->getInstructions())
    {
        for (MirOperand *op : inst->getOperands())
        {
            if (op->isOfType<MirRegister>())
            {
                auto *reg = op->get<MirRegister>();
                EXPECT_TRUE(reg->getRef().isPhysical())
                        << "Instruction " << inst->getOpCodeName() << " operand register is still virtual!";
            }
        }
    }
}

// ============================================================================
// 5. Spilling Under Register Pressure
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestSpillingUnderRegisterPressure)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("spill_pressure", typeTable->i64());
    auto *entry = func->getEntryPoint();

    // Create a constrained register class with only 2 physical registers
    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *tinyBank = pAlloc.new_object<MirRegisterBank>("TinyBank", alloc);
    auto *tinyClass = pAlloc.new_object<MirRegisterClass>("Tiny2", tinyBank, alloc);
    tinyBank->addClass("Tiny2", tinyClass);
    tinyClass->addRegister("t0", 64, 0, {});
    tinyClass->addRegister("t1", 64, 0, {});

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    // Define 3 virtual registers that all interfere simultaneously
    // To prevent rematerialization, define them using non-constant operations (e.g. ADD)
    auto *base0 = ob.buildVReg(typeTable->i64(), "base0", nullptr, tinyClass);
    auto *base1 = ob.buildVReg(typeTable->i64(), "base1", nullptr, tinyClass);
    auto *v0 = ob.buildVReg(typeTable->i64(), "v0", nullptr, tinyClass);
    auto *v1 = ob.buildVReg(typeTable->i64(), "v1", nullptr, tinyClass);
    auto *v2 = ob.buildVReg(typeTable->i64(), "v2", nullptr, tinyClass);
    auto *vOut = ob.buildVReg(typeTable->i64(), "vOut", nullptr, tinyClass);
    auto *imm = ob.buildInt(typeTable->i64(), FlexInt(1));

    ib.MOV(base0, imm);
    ib.MOV(base1, imm);

    // v0 = base0 + base1 (non-constant, not rematerializable)
    ib.ADD(v0, base0, base1);
    // v1 = v0 + base1    (v0 is live here!)
    ib.ADD(v1, v0, base1);
    // v2 = v1 + base1    (v0 and v1 are live here!)
    ib.ADD(v2, v1, base1);

    // Use all 3 simultaneously: vOut = (v0 + v1) + v2
    ib.ADD(vOut, v0, v1);
    ib.ADD(vOut, vOut, v2);
    ib.RET(vOut);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();
    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *mockAlloc = getTargetDesc()->getMockRegisterAllocator();

    mockAlloc->buildInterferenceGraph(livenessResult, &regCtx);
    mockAlloc->evaluateInterferenceGraphDegree(&regCtx);
    mockAlloc->simplify(&regCtx);

    // With 3 mutually interfering variables and only 2 physical registers,
    // selectColors must fail and trigger spilling
    bool selectOk = mockAlloc->selectColors(&regCtx);
    EXPECT_FALSE(selectOk);

    // Spills must have been emitted
    EXPECT_GT(mockAlloc->m_spillCount + mockAlloc->m_reloadCount, 0);
    EXPECT_GT(regCtx.m_spilledRegs.size(), 0);

    // Spill slots must be present in the stack frame
    EXPECT_GT(func->getStackFrame()->getObjects().size(), 0);
}

// ============================================================================
// 6. Rematerialization Tests
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestRematerializationInsteadOfSpill)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("remat_test", typeTable->i64());
    auto *entry = func->getEntryPoint();

    // Create a constrained register class with only 2 physical registers
    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *tinyBank = pAlloc.new_object<MirRegisterBank>("TinyBank2", alloc);
    auto *tinyClass = pAlloc.new_object<MirRegisterClass>("Tiny2_Remat", tinyBank, alloc);
    tinyBank->addClass("Tiny2_Remat", tinyClass);
    tinyClass->addRegister("r0", 64, 0, {});
    tinyClass->addRegister("r1", 64, 0, {});

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    // Define v0 with an immediate integer constant (rematerializable!)
    auto *v0 = ob.buildVReg(typeTable->i64(), "v0_remat", nullptr, tinyClass);
    auto *v1 = ob.buildVReg(typeTable->i64(), "v1", nullptr, tinyClass);
    auto *v2 = ob.buildVReg(typeTable->i64(), "v2", nullptr, tinyClass);
    auto *vOut = ob.buildVReg(typeTable->i64(), "vOut", nullptr, tinyClass);
    auto *imm42 = ob.buildInt(typeTable->i64(), FlexInt(42));
    auto *imm1 = ob.buildInt(typeTable->i64(), FlexInt(1));

    ib.MOV(v0, imm42); // Candidate for rematerialization
    ib.MOV(v1, imm1);
    ib.ADD(v2, v1, imm1);

    // v0, v1, v2 all live here simultaneously
    ib.ADD(vOut, v0, v1);
    ib.ADD(vOut, vOut, v2);
    ib.RET(vOut);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();
    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *mockAlloc = getTargetDesc()->getMockRegisterAllocator();

    mockAlloc->buildInterferenceGraph(livenessResult, &regCtx);
    mockAlloc->evaluateInterferenceGraphDegree(&regCtx);
    mockAlloc->simplify(&regCtx);

    // Run selectColors (which spills and rematerializes)
    bool selectOk = mockAlloc->selectColors(&regCtx);
    EXPECT_FALSE(selectOk);

    // Rematerialization or spills occurred
    size_t totalActivity = mockAlloc->m_rematCount + mockAlloc->m_spillCount;
    EXPECT_GT(totalActivity, 0);
}

// ============================================================================
// 7. Full MirRegisterAllocatorPass End-to-End Test
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestRegisterAllocatorPassEndToEnd)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("alloc_pass_e2e", typeTable->i32());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i32(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i32(), "v1", nullptr, gpr);
    auto *v2 = ob.buildVReg(typeTable->i32(), "v2", nullptr, gpr);
    auto *imm10 = ob.buildInt(typeTable->i32(), FlexInt(10));
    auto *imm20 = ob.buildInt(typeTable->i32(), FlexInt(20));

    ib.MOV(v0, imm10);
    ib.MOV(v1, imm20);
    ib.ADD(v2, v0, v1);
    ib.RET(v2);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);
    auto *allocPass = passManager.addPass<MirRegisterAllocatorPass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(allocPass, ctx);

    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);

    const auto &result = allocPass->getResult();
    EXPECT_TRUE(result.m_resolvedFunctions.contains(func));

    // Verify all instructions have physical registers now
    for (MirInstruction *inst : entry->getInstructions())
    {
        for (MirOperand *op : inst->getOperands())
        {
            if (op->isOfType<MirRegister>())
            {
                auto *reg = op->get<MirRegister>();
                EXPECT_TRUE(reg->getRef().isPhysical());
            }
        }
    }
}

// ============================================================================
// 8. Adversarial Edge-Case Tests (DenseBitSet PMR, Empty/Unreachable/Self-Loop, 2-Addr)
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestDenseBitSetWordBoundariesAndPmr)
{
    std::byte buf[4096];
    std::pmr::monotonic_buffer_resource arena(buf, sizeof(buf), std::pmr::null_memory_resource());
    std::pmr::vector<DenseBitSet> vec(&arena);
    vec.emplace_back(130);
    vec.emplace_back(64);

    // Word boundary bits: 0, 63, 64, 65, 127, 128
    vec[0].set(0);
    vec[0].set(63);
    vec[0].set(64);
    vec[0].set(128);
    EXPECT_EQ(vec[0].count(), 4U);

    vec[1].set(63);
    vec[1].set(65); // Out of bounds for 64-bit capacity -> ignored
    EXPECT_EQ(vec[1].count(), 1U);

    vec[0].clearBit(63);
    EXPECT_FALSE(vec[0].test(63));
    EXPECT_EQ(vec[0].count(), 3U);

    // Self-aliased copyOr where dst grows to match b
    DenseBitSet b(130, &arena);
    b.set(65);
    b.set(127);
    vec[1].copyOr(vec[1], b);
    EXPECT_TRUE(vec[1].test(63));
    EXPECT_TRUE(vec[1].test(65));
    EXPECT_TRUE(vec[1].test(127));

    std::vector<size_t> collected;
    vec[1].forEachSetBit([&](size_t bit) { collected.push_back(bit); });
    ASSERT_EQ(collected.size(), 3U);
    EXPECT_EQ(collected[0], 63U);
    EXPECT_EQ(collected[1], 65U);
    EXPECT_EQ(collected[2], 127U);

    // Shrinking resize and reset
    vec[1].resize(64);
    EXPECT_FALSE(vec[1].test(65));
    vec[1].reset();
    EXPECT_EQ(vec[1].count(), 0U);
}

TEST_F(MirRegisterAllocatorTest, TestEmptyFunctionAndUnreachableSelfLoop)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();

    // 1. Empty entry block function
    auto *emptyFunc = createTestFunction("empty_func", typeTable->_void());
    MirPassManager pm1(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    pm1.addPass<CodeFlowAnalysisPass>(ctx);
    pm1.addPass<LivenessAnalysisPass>(ctx);
    auto *allocPass1 = pm1.addPass<MirRegisterAllocatorPass>(ctx, getTargetDesc(), true);
    MirPassResult res1 = pm1.runPass(allocPass1, ctx);
    EXPECT_TRUE(res1.m_succeeded);

    // 2. Function with unreachable self-loop block
    auto *loopFunc = createTestFunction("unreachable_loop", typeTable->i32());
    auto *entry = loopFunc->getEntryPoint();
    auto *deadLoop = MirBlockBuilder(ctx, loopFunc).build(nullptr, "dead_loop");

    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    auto *v0 = ob.buildVReg(typeTable->i32(), "v0", nullptr, gpr);
    auto *vDead = ob.buildVReg(typeTable->i32(), "vDead", nullptr, gpr);
    auto *imm1 = ob.buildInt(typeTable->i32(), FlexInt(1));

    MirInstructionBuilder ibEntry(ctx, entry, InsertionType::Append);
    ibEntry.MOV(v0, imm1);
    ibEntry.RET(v0);

    MirInstructionBuilder ibDead(ctx, deadLoop, InsertionType::Append);
    ibDead.MOV(vDead, imm1);
    ibDead.ADD(vDead, vDead, imm1);
    ibDead.JMP(ob.buildRef(deadLoop));

    MirPassManager pm2(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    pm2.addPass<CodeFlowAnalysisPass>(ctx);
    pm2.addPass<LivenessAnalysisPass>(ctx);
    auto *allocPass2 = pm2.addPass<MirRegisterAllocatorPass>(ctx, getTargetDesc(), true);
    MirPassResult res2 = pm2.runPass(allocPass2, ctx);
    EXPECT_TRUE(res2.m_succeeded);
}

TEST_F(MirRegisterAllocatorTest, TestTwoAddressOperandIdx2Interference)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("two_addr_idx2", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i64(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i64(), "v1", nullptr, gpr);
    auto *vDst = ob.buildVReg(typeTable->i64(), "vDst", nullptr, gpr);
    auto *imm = ob.buildInt(typeTable->i64(), FlexInt(7));

    ib.MOV(v0, imm);
    ib.MOV(v1, imm);
    // vDst = v0 + v1 (v1 is operand index 2; must interfere with vDst even if v1 dies here)
    ib.ADD(vDst, v0, v1);
    ib.RET(vDst);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);
    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();
    ASSERT_TRUE(allocator->buildInterferenceGraph(livenessResult, &regCtx));

    // vDst must interfere symmetrically with v1 (operand index 2)
    EXPECT_TRUE(regCtx.hasEdge(vDst->getRef(), v1->getRef()));
    EXPECT_TRUE(regCtx.hasEdge(v1->getRef(), vDst->getRef()));
}

TEST_F(MirRegisterAllocatorTest, TestMultiIterationSpillingAndContextLifetime)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("multi_iter_spill", typeTable->i64());
    auto *entry = func->getEntryPoint();

    // Constrained register class with only 2 physical registers to force spilling
    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *tinyBank = pAlloc.new_object<MirRegisterBank>("TinyBankMulti", alloc);
    auto *tinyClass = pAlloc.new_object<MirRegisterClass>("Tiny2_Multi", tinyBank, alloc);
    tinyBank->addClass("Tiny2_Multi", tinyClass);
    tinyClass->addRegister("m0", 64, 0, {});
    tinyClass->addRegister("m1", 64, 0, {});

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    auto *base = ob.buildVReg(typeTable->i64(), "base", nullptr, tinyClass);
    auto *imm1 = ob.buildInt(typeTable->i64(), FlexInt(1));
    ib.MOV(base, imm1);

    // 5 simultaneously-live non-rematerializable vregs
    std::vector<MirRegister *> vregs;
    for (int i = 0; i < 5; ++i)
    {
        auto *v = ob.buildVReg(typeTable->i64(), "mv" + std::to_string(i), nullptr, tinyClass);
        ib.ADD(v, i == 0 ? base : vregs.back(), imm1);
        vregs.push_back(v);
    }

    auto *acc = ob.buildVReg(typeTable->i64(), "acc", nullptr, tinyClass);
    ib.ADD(acc, vregs[0], vregs[1]);
    for (size_t i = 2; i < vregs.size(); ++i)
    {
        ib.ADD(acc, acc, vregs[i]);
    }
    ib.RET(acc);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);
    auto *allocPass = passManager.addPass<MirRegisterAllocatorPass>(ctx, getTargetDesc(), true);

    MirPassResult res = passManager.runPass(allocPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);

    const auto &passResult = allocPass->getResult();
    auto ctxIt = passResult.m_contexts.find(func);
    ASSERT_NE(ctxIt, passResult.m_contexts.end());
    RegisterAllocatorCtx *savedCtx = ctxIt->second;
    ASSERT_NE(savedCtx, nullptr);

    // Persistent state must survive endIteration() and remain valid after run()
    EXPECT_FALSE(savedCtx->m_spilledRegs.empty());
    EXPECT_FALSE(savedCtx->m_unspillableRegs.empty());
    EXPECT_FALSE(savedCtx->m_scratch.has_value());
    EXPECT_EQ(savedCtx->m_scratchAlloc, savedCtx->m_persistentAlloc);

    for (MirInstruction *inst : entry->getInstructions())
    {
        for (MirOperand *op : inst->getOperands())
        {
            if (op->isOfType<MirRegister>())
            {
                EXPECT_TRUE(op->get<MirRegister>()->getRef().isPhysical());
            }
        }
    }
}

TEST_F(MirRegisterAllocatorTest, TestRecomputeForFunctionPreservesOtherFunctionLiveness)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();

    auto *funcA = createTestFunction("func_a_spill", typeTable->i64());
    auto *funcB = createTestFunction("func_b_other", typeTable->i64());

    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *tinyBank = pAlloc.new_object<MirRegisterBank>("TinyBankMultiFunc", alloc);
    auto *tinyClass = pAlloc.new_object<MirRegisterClass>("Tiny2_MultiFunc", tinyBank, alloc);
    tinyBank->addClass("Tiny2_MultiFunc", tinyClass);
    tinyClass->addRegister("k0", 64, 0, {});
    tinyClass->addRegister("k1", 64, 0, {});

    MirOperandBuilder ob(ctx);
    auto *imm1 = ob.buildInt(typeTable->i64(), FlexInt(1));

    // Populate funcA
    {
        auto *entryA = funcA->getEntryPoint();
        MirInstructionBuilder ib(ctx, entryA, InsertionType::Append);
        auto *v0 = ob.buildVReg(typeTable->i64(), "a0", nullptr, tinyClass);
        auto *v1 = ob.buildVReg(typeTable->i64(), "a1", nullptr, tinyClass);
        ib.MOV(v0, imm1);
        ib.ADD(v1, v0, imm1);
        ib.RET(v1);
    }

    // Populate funcB
    MirRegister *b0 = nullptr;
    {
        auto *entryB = funcB->getEntryPoint();
        MirInstructionBuilder ib(ctx, entryB, InsertionType::Append);
        b0 = ob.buildVReg(typeTable->i64(), "b0", nullptr, tinyClass);
        ib.MOV(b0, imm1);
        ib.RET(b0);
    }

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    auto *livenessPass = passManager.addPass<LivenessAnalysisPass>(ctx);
    CodeFlowResult *cfg = passManager.getAnalysis<CodeFlowAnalysisPass>(ctx)->getResult();
    LivenessResult *livenessRes = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    size_t entryBId = funcB->getEntryPoint()->getId();
    ASSERT_TRUE(livenessRes->isDef(entryBId, b0->getRef()));

    // Recomputing liveness for funcA must preserve funcB's liveness entries
    EXPECT_TRUE(livenessPass->recomputeForFunction(funcA, cfg));
    EXPECT_TRUE(livenessRes->isDef(entryBId, b0->getRef()));

    // Full MirRegisterAllocatorPass run on module with passManager
    auto *allocPass = passManager.addPass<MirRegisterAllocatorPass>(ctx, getTargetDesc(), true);
    MirPassResult res = passManager.runPass(allocPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
}

// ============================================================================
// 9. Milestone 4 Adversarial Tests (Lazy Spill Cost & -O0 MOV Affinity Hints)
// ============================================================================

TEST_F(MirRegisterAllocatorTest, TestLazySpillCostSkippedWhenNoSpillNeeded)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("lazy_spill_skip", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *v0 = ob.buildVReg(typeTable->i64(), "v0", nullptr, gpr);
    auto *v1 = ob.buildVReg(typeTable->i64(), "v1", nullptr, gpr);
    auto *imm = ob.buildInt(typeTable->i64(), FlexInt(42));

    ib.MOV(v0, imm);
    ib.ADD(v1, v0, imm);
    ib.RET(v1);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);
    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();
    ASSERT_TRUE(allocator->buildInterferenceGraph(livenessResult, &regCtx));
    allocator->evaluateInterferenceGraphDegree(&regCtx);
    ASSERT_TRUE(allocator->simplify(&regCtx));

    ASSERT_TRUE(regCtx.m_scratch.has_value());
    EXPECT_FALSE(regCtx.m_scratch->m_spillCostsValid);
    EXPECT_TRUE(regCtx.m_scratch->m_spillCosts.empty());
}

TEST_F(MirRegisterAllocatorTest, TestLazySpillCostComputedOnceOnOptimisticSpill)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("lazy_spill_trigger", typeTable->i64());
    auto *entry = func->getEntryPoint();

    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *tinyBank = pAlloc.new_object<MirRegisterBank>("TinyBankLazy", alloc);
    auto *tinyClass = pAlloc.new_object<MirRegisterClass>("Tiny2_Lazy", tinyBank, alloc);
    tinyBank->addClass("Tiny2_Lazy", tinyClass);
    tinyClass->addRegister("l0", 64, 0, {});
    tinyClass->addRegister("l1", 64, 0, {});

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    auto *v0 = ob.buildVReg(typeTable->i64(), "v0", nullptr, tinyClass);
    auto *v1 = ob.buildVReg(typeTable->i64(), "v1", nullptr, tinyClass);
    auto *v2 = ob.buildVReg(typeTable->i64(), "v2", nullptr, tinyClass);
    auto *vOut = ob.buildVReg(typeTable->i64(), "vOut", nullptr, tinyClass);
    auto *imm1 = ob.buildInt(typeTable->i64(), FlexInt(1));

    ib.MOV(v0, imm1);
    ib.ADD(v1, v0, imm1);
    ib.ADD(v2, v1, imm1);
    ib.ADD(vOut, v0, v1);
    ib.ADD(vOut, vOut, v2);
    ib.RET(vOut);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);
    auto *livenessResult = passManager.getAnalysis<LivenessAnalysisPass>(ctx)->getResult();

    RegisterAllocatorCtx regCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator());
    auto *allocator = getTargetDesc()->getRegisterAllocator();
    ASSERT_TRUE(allocator->buildInterferenceGraph(livenessResult, &regCtx));
    allocator->evaluateInterferenceGraphDegree(&regCtx);
    ASSERT_TRUE(allocator->simplify(&regCtx));

    ASSERT_TRUE(regCtx.m_scratch.has_value());
    EXPECT_TRUE(regCtx.m_scratch->m_spillCostsValid);
    EXPECT_FALSE(regCtx.m_scratch->m_spillCosts.empty());
}

// Verifies LinearScanStrategy handles high register pressure (>16 live vregs), calls, and loop
// back-edges without leaving any unallocated virtual registers.
TEST_F(MirRegisterAllocatorTest, TestLinearScanHighPressureCallAndLoop)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("linear_scan_pressure", typeTable->i64());
    auto *entry = func->getEntryPoint();
    auto *callee = createTestFunction("helper_fn", typeTable->i64());

    MirBlockBuilder bb(ctx, func);
    auto *loopBlock = bb.build(nullptr, "loop");
    auto *exitBlock = bb.build(nullptr, "exit");

    auto *gpr = getTargetDesc()->getGprClass();
    MirOperandBuilder ob(ctx);
    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);

    constexpr size_t kNumLive = 20;
    auto *seed = ob.buildVReg(typeTable->i64(), "seed", nullptr, gpr);
    ib.MOV(seed, ob.buildInt(typeTable->i64(), FlexInt(1)));
    std::vector<MirRegister *> regs;
    regs.reserve(kNumLive);
    for (size_t i = 0; i < kNumLive; ++i)
    {
        auto *r = ob.buildVReg(typeTable->i64(), "v" + std::to_string(i), nullptr, gpr);
        regs.push_back(r);
        ib.ADD(r, seed, ob.buildInt(typeTable->i64(), FlexInt(static_cast<int64_t>(i + 1))));
    }
    ib.JMP(ob.buildRef(loopBlock, nullptr));

    // Loop block: CALL across live ranges + accumulate + conditional back-edge.
    MirInstructionBuilder lib(ctx, loopBlock, InsertionType::Append);
    auto *callRet = ob.buildVReg(typeTable->i64(), "call_ret", nullptr, gpr);
    lib.CALL(ob.buildRef(callee, nullptr), callRet);
    for (size_t i = 0; i < kNumLive; ++i)
    {
        lib.ADD(regs[0], regs[0], regs[i]);
    }
    lib.ADD(regs[0], regs[0], callRet);
    auto *cond = ob.buildVReg(typeTable->i64(), "cond", nullptr, gpr);
    lib.SUB(cond, regs[0], ob.buildInt(typeTable->i64(), FlexInt(100)));
    lib.BR_COND(cond, ob.buildRef(loopBlock, nullptr), ob.buildRef(exitBlock, nullptr));

    MirInstructionBuilder eib(ctx, exitBlock, InsertionType::Append);
    eib.RET(regs[0]);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    MirRegisterAllocatorPass raPass(ctx, getTargetDesc(), false, RegAllocStrategyKind::LinearScan);
    auto res = raPass.run(ctx->getFunctions().to_iterator(func), &passManager);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_GT(func->getStackFrame()->getObjects().size(), 0u);

    // Every virtual register operand (including memory base/index) must be rewritten to physical.
    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            for (MirOperand *op : inst->getOperands())
            {
                if (auto *reg = op->get<MirRegister>())
                {
                    EXPECT_FALSE(reg->isVirtual()) << "Unrewritten vreg in LinearScan output";
                }
                else if (auto *mem = op->get<MirMemory>())
                {
                    if (mem->hasBaseReg())
                        EXPECT_FALSE(mem->getBase()->isVirtual());
                    if (mem->hasIndexReg())
                        EXPECT_FALSE(mem->getIndex()->isVirtual());
                }
            }
        }
    }
}

// Verifies LinearScanStrategy properly reloads AND spills when the same spilled vreg is both
// read and written in a single instruction.
TEST_F(MirRegisterAllocatorTest, TestLinearScanSameInstructionReadWriteSpill)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("linear_scan_rw_spill", typeTable->i64());
    auto *entry = func->getEntryPoint();

    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *tinyBank = pAlloc.new_object<MirRegisterBank>("TinyBankLS", alloc);
    auto *tinyClass = pAlloc.new_object<MirRegisterClass>("Tiny5_LS", tinyBank, alloc);
    tinyBank->addClass("Tiny5_LS", tinyClass);
    static constexpr const char *kTinyNames[5] = { "r0", "r1", "r2", "r3", "r4" };
    for (int i = 0; i < 5; ++i)
    {
        tinyClass->addRegister(kTinyNames[i], 64, 0, {});
    }

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    // Force >5 simultaneously live non-rematerializable vregs so at least one spills.
    auto *seed = ob.buildVReg(typeTable->i64(), "seed", nullptr, tinyClass);
    ib.MOV(seed, ob.buildInt(typeTable->i64(), FlexInt(1)));
    std::vector<MirRegister *> regs;
    for (int i = 0; i < 7; ++i)
    {
        auto *r = ob.buildVReg(typeTable->i64(), "v" + std::to_string(i), nullptr, tinyClass);
        regs.push_back(r);
        ib.ADD(r, seed, ob.buildInt(typeTable->i64(), FlexInt(i + 1)));
    }
    // Read and write the same register in one instruction: v6 = v6 + v0
    ib.ADD(regs[6], regs[6], regs[0]);
    for (int i = 1; i < 6; ++i)
    {
        ib.ADD(regs[6], regs[6], regs[i]);
    }
    ib.RET(regs[6]);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    MirRegisterAllocatorPass raPass(ctx, getTargetDesc(), false, RegAllocStrategyKind::LinearScan);
    auto res = raPass.run(ctx->getFunctions().to_iterator(func), &passManager);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_GT(func->getStackFrame()->getObjects().size(), 0u);

    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            for (MirOperand *op : inst->getOperands())
            {
                if (auto *reg = op->get<MirRegister>())
                {
                    EXPECT_FALSE(reg->isVirtual());
                }
            }
        }
    }
}

/**
 * Verifies RegisterAllocatorCtx dense-to-sparse transition (>1024 nodes) and
 * end-to-end GraphColoring allocation on a function with >1100 virtual registers.
 */
TEST_F(MirRegisterAllocatorTest, TestSparseInterferenceGraphTransitionAndColoring)
{
    MirBuilderContext *ctx = getBuilderCtx();
    MirTypeTable *typeTable = ctx->getTypeTable();
    MirFunction *func = createTestFunction("sparse_transition_test", typeTable->i64());
    MirBlock *entry = func->getEntryPoint();

    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *bank = pAlloc.new_object<MirRegisterBank>("SparseBank", alloc);
    auto *regClass = pAlloc.new_object<MirRegisterClass>("SparseGPR", bank, alloc);
    bank->addClass("SparseGPR", regClass);
    for (int i = 0; i < 8; ++i)
    {
        regClass->addRegister("sr" + std::to_string(i), 64, 0, {});
    }

    // 1. Direct RegisterAllocatorCtx dense -> sparse transition test (crossing 1024 threshold mid-build)
    {
        std::pmr::monotonic_buffer_resource scratchRes;
        RegisterAllocatorCtx raCtx(ctx, func, getTargetDesc(), alloc, &scratchRes);
        raCtx.beginIteration(&scratchRes);

        MirOperandBuilder ob(ctx);
        constexpr size_t nodeCount = RegisterAllocatorCtx::ScratchState::SparseGraphThreshold + 100;
        constexpr size_t postThresholdIdx = RegisterAllocatorCtx::ScratchState::SparseGraphThreshold + 26;
        std::vector<uint32_t> nodeIds;
        nodeIds.reserve(nodeCount);

        for (size_t i = 0; i < nodeCount; ++i)
        {
            auto *v = ob.buildVReg(typeTable->i64(), "sp_" + std::to_string(i), nullptr, regClass);
            uint32_t id = raCtx.getOrAddNode(v->getRef());
            nodeIds.push_back(id);
            if (i > 0 && i < 600)
            {
                raCtx.addEdge(nodeIds[0], id);
            }
            if (i == postThresholdIdx)
            {
                // Added after SparseGraphThreshold crossed
                raCtx.addEdge(nodeIds[10], id);
            }
        }

        EXPECT_TRUE(raCtx.m_scratch->m_sparseGraph);
        EXPECT_TRUE(raCtx.hasEdgeNodes(nodeIds[0], nodeIds[1]));
        EXPECT_TRUE(raCtx.hasEdgeNodes(nodeIds[0], nodeIds[599]));
        EXPECT_FALSE(raCtx.hasEdgeNodes(nodeIds[0], nodeIds[600]));
        EXPECT_TRUE(raCtx.hasEdgeNodes(nodeIds[10], nodeIds[postThresholdIdx]));

        raCtx.removeEdge(nodeIds[0], nodeIds[1]);
        EXPECT_FALSE(raCtx.hasEdgeNodes(nodeIds[0], nodeIds[1]));
    }

    // 2. Full GraphColoring allocation on >1100 sequential non-interfering vregs (with moves for Briggs coalescing)
    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    MirRegister *acc = ob.buildVReg(typeTable->i64(), "acc", nullptr, regClass);
    ib.MOV(acc, ob.buildInt(typeTable->i64(), FlexInt(0)));

    for (int i = 0; i < 1100; ++i)
    {
        MirRegister *tmp = ob.buildVReg(typeTable->i64(), "t_" + std::to_string(i), nullptr, regClass);
        MirRegister *cpy = ob.buildVReg(typeTable->i64(), "c_" + std::to_string(i), nullptr, regClass);
        ib.ADD(tmp, acc, ob.buildInt(typeTable->i64(), FlexInt(1)));
        ib.MOV(cpy, tmp);
        acc = cpy;
    }
    ib.RET(acc);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    MirRegisterAllocatorPass raPass(ctx, getTargetDesc(), false, RegAllocStrategyKind::GraphColoring);
    auto res = raPass.run(ctx->getFunctions().to_iterator(func), &passManager);
    EXPECT_TRUE(res.m_succeeded);

    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            for (MirOperand *op : inst->getOperands())
            {
                if (auto *reg = op->get<MirRegister>())
                {
                    EXPECT_FALSE(reg->isVirtual());
                }
            }
        }
    }
}

TEST_F(MirRegisterAllocatorTest, TestLoopDepthWeightedSpillCostAndRematDiscount)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("loop_depth_spill_cost", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirBlockBuilder bb(ctx, func);
    auto *outerHdr = bb.build(nullptr, "outer_hdr");
    auto *innerHdr = bb.build(nullptr, "inner_hdr");
    auto *outerLatch = bb.build(nullptr, "outer_latch");
    auto *exitBlk = bb.build(nullptr, "exit");

    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    auto *vOuter = ob.buildVReg(typeTable->i64(), "v_outer", nullptr, gpr);
    auto *vRemat = ob.buildVReg(typeTable->i64(), "v_remat", nullptr, gpr);
    auto *vInner = ob.buildVReg(typeTable->i64(), "v_inner", nullptr, gpr);
    auto *vAcc = ob.buildVReg(typeTable->i64(), "v_acc", nullptr, gpr);
    auto *imm1 = ob.buildInt(typeTable->i64(), FlexInt(1));
    auto *imm42 = ob.buildInt(typeTable->i64(), FlexInt(42));
    auto *cond = ob.buildVReg(typeTable->i1(), "cond", nullptr, gpr);

    // depth 0: entry (v_outer via non-remat ADD, v_remat via pure MOV imm)
    {
        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        ib.MOV(vAcc, imm1);
        ib.ADD(vOuter, vAcc, imm1);
        ib.MOV(vRemat, imm42);
        ib.MOV(cond, imm1);
        ib.JMP(ob.buildRef(outerHdr));
    }
    // depth 1: outerHdr -> innerHdr
    {
        MirInstructionBuilder ib(ctx, outerHdr, InsertionType::Append);
        ib.JMP(ob.buildRef(innerHdr));
    }
    // depth 2: innerHdr (v_inner used & defined at depth 2) -> innerHdr | outerLatch
    {
        MirInstructionBuilder ib(ctx, innerHdr, InsertionType::Append);
        ib.ADD(vInner, vAcc, imm1);
        ib.BR_COND(cond, ob.buildRef(innerHdr), ob.buildRef(outerLatch));
    }
    // depth 1: outerLatch -> outerHdr | exitBlk
    {
        MirInstructionBuilder ib(ctx, outerLatch, InsertionType::Append);
        ib.BR_COND(cond, ob.buildRef(outerHdr), ob.buildRef(exitBlk));
    }
    // depth 0: exitBlk uses vOuter and vRemat once each
    {
        MirInstructionBuilder ib(ctx, exitBlk, InsertionType::Append);
        ib.ADD(vAcc, vOuter, vRemat);
        ib.RET(vAcc);
    }

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);
    auto *cfg = passManager.getAnalysis<CodeFlowAnalysisPass>(ctx)->getResult();
    ASSERT_NE(cfg, nullptr);
    EXPECT_EQ(cfg->getLoopDepth(entry->getId()), 0u);
    EXPECT_EQ(cfg->getLoopDepth(innerHdr->getId()), 2u);

    std::pmr::monotonic_buffer_resource scratchRes;
    RegisterAllocatorCtx raCtx(ctx, func, getTargetDesc(), ctx->getGlobalAllocator(), &scratchRes);
    raCtx.beginIteration(&scratchRes);
    raCtx.m_cfg = cfg;

    struct SpillCostProbe final : public MockRegisterAllocator
    {
        using MockRegisterAllocator::calculateSpillCost;
    };
    SpillCostProbe probe;
    double outerCost = probe.calculateSpillCost(vOuter->getRef(), &raCtx);
    double rematCost = probe.calculateSpillCost(vRemat->getRef(), &raCtx);
    double innerCost = probe.calculateSpillCost(vInner->getRef(), &raCtx);

    // vInner is at depth 2 (weight 100.0), vOuter is at depth 0 (weight 1.0 each for def+use = 2.0).
    EXPECT_GT(innerCost, outerCost * 25.0);
    // vRemat has the same depth-0 def+use count as vOuter, discounted by 0.5x.
    EXPECT_DOUBLE_EQ(rematCost, outerCost * 0.5);
}

TEST_F(MirRegisterAllocatorTest, TestMultiDefVregRefusedRematerialization)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("multi_def_no_remat", typeTable->i64());
    auto *entry = func->getEntryPoint();

    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *tinyBank = pAlloc.new_object<MirRegisterBank>("TinyBankMultiDef", alloc);
    auto *tinyClass = pAlloc.new_object<MirRegisterClass>("Tiny2_MultiDef", tinyBank, alloc);
    tinyBank->addClass("Tiny2_MultiDef", tinyClass);
    tinyClass->addRegister("r0", 64, 0, {});
    tinyClass->addRegister("r1", 64, 0, {});

    MirBlockBuilder bb(ctx, func);
    auto *bb1 = bb.build(nullptr, "bb1");
    auto *bb2 = bb.build(nullptr, "bb2");
    auto *merge = bb.build(nullptr, "merge");

    MirOperandBuilder ob(ctx);
    auto *cond = ob.buildVReg(typeTable->i64(), "cond", nullptr, tinyClass);
    auto *vMulti = ob.buildVReg(typeTable->i64(), "v_multi", nullptr, tinyClass);
    auto *vLive1 = ob.buildVReg(typeTable->i64(), "v_live1", nullptr, tinyClass);
    auto *vLive2 = ob.buildVReg(typeTable->i64(), "v_live2", nullptr, tinyClass);
    auto *vOut = ob.buildVReg(typeTable->i64(), "v_out", nullptr, tinyClass);

    {
        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        ib.MOV(cond, ob.buildInt(typeTable->i64(), FlexInt(1)));
        ib.BR_COND(cond, ob.buildRef(bb1), ob.buildRef(bb2));
    }
    {
        MirInstructionBuilder ib(ctx, bb1, InsertionType::Append);
        ib.MOV(vMulti, ob.buildInt(typeTable->i64(), FlexInt(10)));
        ib.JMP(ob.buildRef(merge));
    }
    {
        MirInstructionBuilder ib(ctx, bb2, InsertionType::Append);
        ib.MOV(vMulti, ob.buildInt(typeTable->i64(), FlexInt(20)));
        ib.JMP(ob.buildRef(merge));
    }
    {
        MirInstructionBuilder ib(ctx, merge, InsertionType::Append);
        // 3 simultaneously live values in a 2-register class forces a spill
        ib.MOV(vLive1, ob.buildInt(typeTable->i64(), FlexInt(3)));
        ib.MOV(vLive2, ob.buildInt(typeTable->i64(), FlexInt(4)));
        ib.ADD(vOut, vLive1, vLive2);
        ib.ADD(vOut, vOut, vMulti);
        ib.RET(vOut);
    }

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    MirRegisterAllocatorPass raPass(ctx, getTargetDesc(), false, RegAllocStrategyKind::GraphColoring);
    auto res = raPass.run(ctx->getFunctions().to_iterator(func), &passManager);
    EXPECT_TRUE(res.m_succeeded);

    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            for (MirOperand *op : inst->getOperands())
            {
                if (auto *reg = op->get<MirRegister>())
                {
                    EXPECT_FALSE(reg->isVirtual());
                }
            }
        }
    }
}

TEST_F(MirRegisterAllocatorTest, TestCallerSavedPreferenceAndDeterministicColoring)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("caller_saved_pref", typeTable->i64());
    auto *entry = func->getEntryPoint();

    auto *alloc = ctx->getGlobalAllocator();
    std::pmr::polymorphic_allocator<> pAlloc(alloc);
    auto *bank = pAlloc.new_object<MirRegisterBank>("PrefBank", alloc);
    auto *cls = pAlloc.new_object<MirRegisterClass>("PrefClass", bank, alloc);
    bank->addClass("PrefBank", cls);
    cls->addRegister("callee0", 64, 0, {});
    cls->addRegister("callee1", 64, 0, {});
    cls->addRegister("caller2", 64, 0, {});
    cls->addRegister("caller3", 64, 0, {});
    auto *r2 = cls->getReg("caller2");
    ASSERT_NE(r2, nullptr);

    struct PrefCallingConv final : public MockCallingConvDesc
    {
        std::pmr::vector<MirRegisterRef> m_callee;
        std::pmr::vector<MirRegisterRef> m_caller;
        PrefCallingConv(MirBuilderContext *bCtx, MirRegisterClass *regCls, std::pmr::memory_resource *mr) :
            MockCallingConvDesc(bCtx, regCls), m_callee(mr), m_caller(mr)
        {
        }
        const std::pmr::vector<MirRegisterRef> &getCalleeSavedRegs(MirRegisterClass *) override { return m_callee; }
        const std::pmr::vector<MirRegisterRef> &getCallerSavedRegs(MirRegisterClass *) override { return m_caller; }
        const std::pmr::vector<MirRegisterRef> &getAllCalleeSavedRegs() override { return m_callee; }
        const std::pmr::vector<MirRegisterRef> &getAllCallerSavedRegs() override { return m_caller; }
    };

    PrefCallingConv cc(ctx, cls, alloc);
    cc.m_callee.push_back(MirRegisterRef::preg(cls->getReg("callee0")));
    cc.m_callee.push_back(MirRegisterRef::preg(cls->getReg("callee1")));
    cc.m_caller.push_back(MirRegisterRef::preg(r2));
    cc.m_caller.push_back(MirRegisterRef::preg(cls->getReg("caller3")));
    func->setCallingConv(&cc);

    MirOperandBuilder ob(ctx);
    auto *v0 = ob.buildVReg(typeTable->i64(), "v0", nullptr, cls);
    {
        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        ib.MOV(v0, ob.buildInt(typeTable->i64(), FlexInt(7)));
        ib.RET(v0);
    }

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    passManager.addPass<CodeFlowAnalysisPass>(ctx);
    passManager.addPass<LivenessAnalysisPass>(ctx);

    MirRegisterAllocatorPass raPass(ctx, getTargetDesc(), false, RegAllocStrategyKind::GraphColoring);
    auto res = raPass.run(ctx->getFunctions().to_iterator(func), &passManager);
    EXPECT_TRUE(res.m_succeeded);

    auto *movInst = entry->front();
    ASSERT_NE(movInst, nullptr);
    auto *dstReg = movInst->getOpAs<MirRegister>(0);
    ASSERT_NE(dstReg, nullptr);
    EXPECT_FALSE(dstReg->isVirtual());
    EXPECT_EQ(dstReg->getRegId(), r2->m_id);
}

TEST_F(MirRegisterAllocatorTest, TestTargetSelectedCrossBlockRematerializationX86)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    EzTargets::X86_64::X86_64TargetDesc x86Target(ctx);
    x86Target.initialize();

    auto *func = createTestFunction("x86_remat_target", typeTable->i64());
    auto *entry = func->getEntryPoint();
    auto *gpr64 = x86Target.getGprClass();
    ASSERT_NE(gpr64, nullptr);

    MirOperandBuilder ob(ctx);
    auto *ra = x86Target.getRegisterAllocator();
    ASSERT_NE(ra, nullptr);

    auto *vConst = ob.buildVReg(typeTable->i64(), "v_const", nullptr, gpr64);
    auto *vLea = ob.buildVReg(typeTable->i64(), "v_lea", nullptr, gpr64);
    auto *vAdd = ob.buildVReg(typeTable->i64(), "v_add", nullptr, gpr64);
    auto *stackSlot = func->getStackFrame()->createStackSpill(typeTable->i64());

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    std::vector<MirOperand *> movOps;
    movOps.push_back(vConst);
    movOps.push_back(ob.buildInt(typeTable->i64(), FlexInt(12345)));
    std::vector<MirOperand *> leaOps;
    leaOps.push_back(vLea);
    leaOps.push_back(ob.buildRef(stackSlot));
    std::vector<MirOperand *> addOps;
    addOps.push_back(vAdd);
    addOps.push_back(vConst);
    addOps.push_back(vLea);
    auto *mov64ri = ib.buildTarget(
            EzTargets::X86_64::x86_64TargetInst::getTargetDesc(EzTargets::X86_64::x86_64TargetInst::MOV64ri),
            nullptr,
            movOps);
    auto *lea64r = ib.buildTarget(
            EzTargets::X86_64::x86_64TargetInst::getTargetDesc(EzTargets::X86_64::x86_64TargetInst::LEA64r),
            nullptr,
            leaOps);
    auto *add64rr = ib.buildTarget(
            EzTargets::X86_64::x86_64TargetInst::getTargetDesc(EzTargets::X86_64::x86_64TargetInst::ADD64rr),
            nullptr,
            addOps);

    struct X86RematProbe final : public EzTargets::X86_64::X86_64RegisterAllocator
    {
        using EzTargets::X86_64::X86_64RegisterAllocator::isRematerializable;
    };
    X86RematProbe probe;
    EXPECT_TRUE(probe.isRematerializable(vConst, mov64ri));
    EXPECT_TRUE(probe.isRematerializable(vLea, lea64r));
    EXPECT_FALSE(probe.isRematerializable(vAdd, add64rr));
}
