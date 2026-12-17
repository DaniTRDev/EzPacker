#include "EzTripleTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Function/CallingConvDesc.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/MirPassManager.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirRegisterBank.h"
#include "Operand/MirRegisterClass.h"
#include "Passes/MirTargetPeepholePass.h"
#include "Type/MirTypeTable.h"

class MirTargetPeepholeTest : public EzTripleTestSuite
{
};

// ============================================================================
// 1. Machine Self-Move Elimination
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestEliminateTargetSelfMove)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("self_move_elim", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *p0Desc = gpr->getRegs().begin()->second;
    MirOperand *p0Op1 = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *p0Op2 = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);

    auto *movDesc = getTargetDesc()->getDescMOV64rr();
    auto *retDesc = getTargetDesc()->getDescRET();

    // MOV64rr p0, p0
    // RET p0
    ib.buildTarget(movDesc, nullptr, { p0Op1, p0Op2 });
    ib.buildTarget(retDesc, nullptr, { p0Op1 });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_selfMovesEliminated, 1);

    // Only RET remains
    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 1);
}

// ============================================================================
// 2. Machine Reciprocal Move Elimination
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestEliminateTargetReciprocalMove)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("reciprocal_move_elim", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto it = gpr->getRegs().begin();
    auto *p0Desc = it->second;
    ++it;
    auto *p1Desc = it->second;

    MirOperand *p0A = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *p1A = ob.buildPhysReg(typeTable->i64(), p1Desc->m_id, p1Desc->m_name, gpr);
    MirOperand *p1B = ob.buildPhysReg(typeTable->i64(), p1Desc->m_id, p1Desc->m_name, gpr);
    MirOperand *p0B = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);

    auto *movDesc = getTargetDesc()->getDescMOV64rr();
    auto *retDesc = getTargetDesc()->getDescRET();

    // MOV64rr p0, p1  (p0 = p1)
    // MOV64rr p1, p0  (p1 = p0, reciprocal no-op!)
    // RET p0
    ib.buildTarget(movDesc, nullptr, { p0A, p1A });
    ib.buildTarget(movDesc, nullptr, { p1B, p0B });
    ib.buildTarget(retDesc, nullptr, { p0A });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_reciprocalMovesEliminated, 1);

    // MOV64rr p0, p1 and RET p0 remain (count = 2)
    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 2);
}

// ============================================================================
// 3. Redundant Adjacent Jump Elimination
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestEliminateAdjacentJump)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("adjacent_jump_elim", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirBlockBuilder bb(ctx, func);
    auto *nextBlock = bb.build(nullptr, "next_block");

    MirInstructionBuilder ibEntry(ctx, entry, InsertionType::Append);
    MirInstructionBuilder ibNext(ctx, nextBlock, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *p0Desc = gpr->getRegs().begin()->second;
    MirOperand *p0Op = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);

    // Entry jumps unconditionally to nextBlock
    ibEntry.JMP(ob.buildRef(nextBlock));
    // nextBlock returns p0
    ibNext.RET(p0Op);

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_redundantJumpsEliminated, 1);

    // Entry block jump should be erased
    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 0);
}

// ============================================================================
// 4. Zero-Identity Arithmetic Elimination
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestEliminateZeroIdentityArithmetic)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("zero_arith_elim", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto *p0Desc = gpr->getRegs().begin()->second;
    MirOperand *p0A = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *p0B = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *immZero = ob.buildInt(typeTable->i64(), FlexInt(0));

    auto *addDesc = getTargetDesc()->getDescADD64ri();
    auto *retDesc = getTargetDesc()->getDescRET();

    // ADD64ri p0, p0, 0
    // RET p0
    ib.buildTarget(addDesc, nullptr, { p0A, p0B, immZero });
    ib.buildTarget(retDesc, nullptr, { p0A });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_zeroIdentitiesEliminated, 1);

    // Only RET remains
    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 1);
}

// ============================================================================
// 5. Spill-Reload Forwarding (Redundant Load after Store)
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestSpillReloadForwarding)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("spill_reload_fwd", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    auto regIt = gpr->getRegs().begin();
    auto *p0Desc = regIt->second;
    ++regIt;
    auto *baseDesc = regIt->second;

    MirOperand *p0A = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *p0B = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    auto *baseReg = ob.buildPhysReg(typeTable->getPtr(typeTable->i64()), baseDesc->m_id, baseDesc->m_name, gpr);

    MirOperand *mem1 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(16));
    MirOperand *mem2 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(16));

    auto *storeDesc = getTargetDesc()->getDescSTORE64();
    auto *loadDesc = getTargetDesc()->getDescLOAD64();
    auto *retDesc = getTargetDesc()->getDescRET();

    // STORE64 [base + 16], p0
    // LOAD64 p0, [base + 16]   (reloading p0 which already has the value!)
    // RET p0
    ib.buildTarget(storeDesc, nullptr, { mem1, p0A });
    ib.buildTarget(loadDesc, nullptr, { p0B, mem2 });
    ib.buildTarget(retDesc, nullptr, { p0A });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_spillReloadsForwarded, 1);

    // STORE and RET remain, LOAD eliminated
    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 2);
}

// ============================================================================
// 6. Redundant Consecutive Loads
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestRedundantConsecutiveLoads)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("consecutive_loads", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    auto regIt = gpr->getRegs().begin();
    auto *p0Desc = regIt->second;
    ++regIt;
    auto *baseDesc = regIt->second;

    MirOperand *p0A = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *p0B = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    auto *baseReg = ob.buildPhysReg(typeTable->getPtr(typeTable->i64()), baseDesc->m_id, baseDesc->m_name, gpr);

    MirOperand *mem1 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(8));
    MirOperand *mem2 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(8));

    auto *loadDesc = getTargetDesc()->getDescLOAD64();
    auto *retDesc = getTargetDesc()->getDescRET();

    // LOAD64 p0, [base + 8]
    // LOAD64 p0, [base + 8]   (redundant consecutive load)
    // RET p0
    ib.buildTarget(loadDesc, nullptr, { p0A, mem1 });
    ib.buildTarget(loadDesc, nullptr, { p0B, mem2 });
    ib.buildTarget(retDesc, nullptr, { p0A });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_redundantLoadsEliminated, 1);

    // 1 LOAD and RET remain
    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 2);
}

// ============================================================================
// 7. Dead Store Elimination
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestDeadStoreElimination)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("dead_store_elim", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();

    auto it = gpr->getRegs().begin();
    auto *p0Desc = it->second;
    ++it;
    auto *p1Desc = it->second;
    ++it;
    auto *baseDesc = it->second;

    MirOperand *p0 = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *p1 = ob.buildPhysReg(typeTable->i64(), p1Desc->m_id, p1Desc->m_name, gpr);
    auto *baseReg = ob.buildPhysReg(typeTable->getPtr(typeTable->i64()), baseDesc->m_id, baseDesc->m_name, gpr);

    MirOperand *mem1 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(24));
    MirOperand *mem2 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(24));

    auto *storeDesc = getTargetDesc()->getDescSTORE64();
    auto *retDesc = getTargetDesc()->getDescRET();

    // STORE64 [base + 24], p0  (immediately overwritten without any read!)
    // STORE64 [base + 24], p1
    // RET p1
    ib.buildTarget(storeDesc, nullptr, { mem1, p0 });
    ib.buildTarget(storeDesc, nullptr, { mem2, p1 });
    ib.buildTarget(retDesc, nullptr, { p1 });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_deadStoresEliminated, 1);

    // 1 STORE and RET remain
    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 2);
}

// ============================================================================
// 8. Self-Move Preservation of x86-64 MOV32rr Zero-Extension
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestSelfMovePreservesMov32rrZeroExtension)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("self_move_zext_guard", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    auto *p0Desc = gpr->getRegs().begin()->second;

    // MOV32rr with 64-bit dst MirType (e.g. ZEXT i32->i64) MUST NOT be eliminated!
    static const MirTargetInstructionDesc mov32Desc(
            "MOV32rr",
            9001,
            { MirOperandFlag::Write, MirOperandFlag::Read },
            { nullptr, nullptr },
            {},
            {},
            MirInstructionFlags::IsMove);

    MirOperand *dst64 = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *src32 = ob.buildPhysReg(typeTable->i32(), p0Desc->m_id, p0Desc->m_name, gpr);
    auto *retDesc = getTargetDesc()->getDescRET();

    ib.buildTarget(&mov32Desc, nullptr, { dst64, src32 });
    ib.buildTarget(retDesc, nullptr, { dst64 });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());

    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_EQ(peepPass->getMetrics().m_selfMovesEliminated, 0u);

    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 2u);
}

// ============================================================================
// 9. Dead Register Write Elimination & Safety Guards (Memory Base + Implicit Use)
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestDeadWriteEliminationAndSafetyGuards)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *gpr = getTargetDesc()->getGprClass();

    const MirRegisterDescriptor *p0Desc = nullptr;
    const MirRegisterDescriptor *p1Desc = nullptr;
    for (const auto &[rName, desc] : gpr->getRegs())
    {
        if (!desc)
            continue;
        std::string_view sv(desc->m_name);
        if (sv == "rsp" || sv == "rbp" || sv == "sp" || sv == "s0" || sv == "fp" || sv == "zero")
            continue;
        if (!p0Desc)
            p0Desc = desc;
        else if (!p1Desc)
        {
            p1Desc = desc;
            break;
        }
    }
    ASSERT_NE(p0Desc, nullptr);
    ASSERT_NE(p1Desc, nullptr);

    static const MirTargetInstructionDesc mov64riDesc(
            "MOV64ri",
            9002,
            { MirOperandFlag::Write, MirOperandFlag::Read },
            { nullptr, nullptr },
            {},
            {},
            MirInstructionFlags::None);

    // CL-form shifts implicitly read the low byte of %rcx. The peephole barrier is data-driven now, so the
    // synthetic descriptor must declare that implicit use just like the real x86_64 target descriptors do;
    // this mock has no sub-register modeling, so %cl is represented by its parent %rcx.
    MirRegisterDescriptor *rcxDesc = gpr->getReg("rcx");
    ASSERT_NE(rcxDesc, nullptr);
    MirTargetInstructionDesc shl32rCLDesc(
            "SHL32rCL",
            9003,
            { MirOperandFlag::Write, MirOperandFlag::Read },
            { nullptr, nullptr },
            {},
            { MirRegisterRef::preg(rcxDesc) },
            MirInstructionFlags::None);

    auto *storeDesc = getTargetDesc()->getDescSTORE64();
    auto *retDesc = getTargetDesc()->getDescRET();

    // 9a. Positive case: MOV64ri p0, 1 immediately overwritten by MOV64ri p0, 2 -> erased
    {
        auto *func = createTestFunction("dead_write_pos", typeTable->i64());
        auto *entry = func->getEntryPoint();
        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        MirOperandBuilder ob(ctx);

        MirOperand *p0A = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
        MirOperand *p0B = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
        ib.buildTarget(&mov64riDesc, nullptr, { p0A, ob.buildInt(typeTable->i64(), FlexInt(1, 64)) });
        ib.buildTarget(&mov64riDesc, nullptr, { p0B, ob.buildInt(typeTable->i64(), FlexInt(2, 64)) });
        ib.buildTarget(retDesc, nullptr, { p0B });

        MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
        auto *peepPass = pm.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());
        MirPassResult res = pm.runPass(peepPass, ctx);
        EXPECT_TRUE(res.m_succeeded);
        EXPECT_EQ(peepPass->getMetrics().m_deadWritesEliminated, 1u);
    }

    // 9b. Negative case: register read as memory base in intervening STORE MUST NOT be erased
    {
        auto *func = createTestFunction("dead_write_mem_base_guard", typeTable->i64());
        auto *entry = func->getEntryPoint();
        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        MirOperandBuilder ob(ctx);

        auto *baseReg = ob.buildPhysReg(typeTable->getPtr(typeTable->i64()), p0Desc->m_id, p0Desc->m_name, gpr);
        MirOperand *valReg = ob.buildPhysReg(typeTable->i64(), p1Desc->m_id, p1Desc->m_name, gpr);
        MirOperand *memOp = ob.buildMem(typeTable->i64(), baseReg, FlexInt(0));

        ib.buildTarget(&mov64riDesc, nullptr, { baseReg, ob.buildInt(typeTable->i64(), FlexInt(1, 64)) });
        ib.buildTarget(storeDesc, nullptr, { memOp, valReg });
        ib.buildTarget(&mov64riDesc, nullptr, { baseReg, ob.buildInt(typeTable->i64(), FlexInt(2, 64)) });
        ib.buildTarget(retDesc, nullptr, { baseReg });

        MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
        auto *peepPass = pm.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());
        MirPassResult res = pm.runPass(peepPass, ctx);
        EXPECT_TRUE(res.m_succeeded);
        EXPECT_EQ(peepPass->getMetrics().m_deadWritesEliminated, 0u);
    }

    // 9c. Negative case: implicit-use barrier (SHL32rCL declares an implicit use of %rcx/%cl)
    //     MUST stop the liveness walk and prevent erasing the prior MOV
    {
        auto *func = createTestFunction("dead_write_implicit_use_guard", typeTable->i64());
        auto *entry = func->getEntryPoint();
        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        MirOperandBuilder ob(ctx);

        MirOperand *p0 = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
        MirOperand *p1 = ob.buildPhysReg(typeTable->i64(), p1Desc->m_id, p1Desc->m_name, gpr);

        ib.buildTarget(&mov64riDesc, nullptr, { p1, ob.buildInt(typeTable->i64(), FlexInt(3, 64)) });
        ib.buildTarget(&shl32rCLDesc, nullptr, { p0, p0 });
        ib.buildTarget(&mov64riDesc, nullptr, { p1, ob.buildInt(typeTable->i64(), FlexInt(7, 64)) });
        ib.buildTarget(retDesc, nullptr, { p0 });

        MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
        auto *peepPass = pm.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());
        MirPassResult res = pm.runPass(peepPass, ctx);
        EXPECT_TRUE(res.m_succeeded);
        EXPECT_EQ(peepPass->getMetrics().m_deadWritesEliminated, 0u);
    }
}

// ============================================================================
// 10. Adjacent Jump Must Preserve Conditional Branches
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestAdjacentJumpPreservesConditionalBranch)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("adj_cond_branch_guard", typeTable->i64());
    auto *entry = func->getEntryPoint();
    MirBlockBuilder bb(ctx, func);
    auto *nextBlk = bb.build(nullptr, "fallthrough_target");

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);

    static const MirTargetInstructionDesc jneDesc(
            "JNE",
            9004,
            { MirOperandFlag::Read },
            { nullptr },
            {},
            {},
            MirInstructionFlags::IsTerminator | MirInstructionFlags::IsBranch | MirInstructionFlags::ReadsCPUFlags);

    MirOperand *targetRefOp = ob.buildRef(nextBlk);
    ib.buildTarget(&jneDesc, nullptr, { targetRefOp });

    MirInstructionBuilder ibNext(ctx, nextBlk, InsertionType::Append);
    ibNext.buildTarget(getTargetDesc()->getDescRET(), nullptr, {});

    MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = pm.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());
    MirPassResult res = pm.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_EQ(peepPass->getMetrics().m_redundantJumpsEliminated, 0u);

    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 1u);
}

// ============================================================================
// 11. RISC-V Self-Move (MV / ADDI64ri rd, rd, 0) and Dead Write Elimination
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestRiscVSelfMoveAndDeadWrite)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("rv_peephole_self_and_dead", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    auto regIt = gpr->getRegs().begin();
    auto *p0Desc = regIt->second;
    ++regIt;
    auto *p1Desc = regIt->second;

    static const MirTargetInstructionDesc mvDesc(
            "MV",
            9101,
            { MirOperandFlag::Write, MirOperandFlag::Read },
            { nullptr, nullptr },
            {},
            {},
            MirInstructionFlags::IsMove);

    static const MirTargetInstructionDesc addi64Desc(
            "ADDI64ri",
            9102,
            { MirOperandFlag::Write, MirOperandFlag::Read, MirOperandFlag::Read },
            { nullptr, nullptr, nullptr },
            {},
            {},
            MirInstructionFlags::None);

    MirOperand *r0 = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *r1 = ob.buildPhysReg(typeTable->i64(), p1Desc->m_id, p1Desc->m_name, gpr);
    MirOperand *imm0 = ob.buildInt(typeTable->i64(), FlexInt(static_cast<int64_t>(0), 64));
    MirOperand *imm1 = ob.buildInt(typeTable->i64(), FlexInt(static_cast<int64_t>(1), 64));
    MirOperand *imm2 = ob.buildInt(typeTable->i64(), FlexInt(static_cast<int64_t>(2), 64));

    // Self-moves: MV r0, r0 and ADDI64ri r0, r0, 0
    ib.buildTarget(&mvDesc, nullptr, { r0, r0 });
    ib.buildTarget(&addi64Desc, nullptr, { r0, r0, imm0 });
    // Dead write: ADDI64ri r0, r1, 1 overwritten immediately by ADDI64ri r0, r1, 2
    ib.buildTarget(&addi64Desc, nullptr, { r0, r1, imm1 });
    ib.buildTarget(&addi64Desc, nullptr, { r0, r1, imm2 });
    ib.buildTarget(getTargetDesc()->getDescRET(), nullptr, { r0 });

    MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = pm.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());
    MirPassResult res = pm.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(peepPass->getMetrics().m_selfMovesEliminated, 2u);
    EXPECT_EQ(peepPass->getMetrics().m_deadWritesEliminated, 1u);

    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 2u); // ADDI64ri r0, r1, 2 + RET
}

// ============================================================================
// 12. x86-64 ALU Opcodes That Clobber CPU Flags Must Not Be Dead-Write Eliminated
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestX86AluDeadWritePreservedForFlags)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("x86_alu_flag_guard", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    auto regIt = gpr->getRegs().begin();
    auto *p0Desc = regIt->second;
    ++regIt;
    auto *p1Desc = regIt->second;
    ++regIt;
    auto *p2Desc = regIt->second;

    // SUB32rr with WritesCPUFlags (matching x86_64_instructions.idf) followed by SETE and MOV32ri eax, 0.
    // Even though eax is overwritten before being read, SUB32rr MUST NOT be erased: the flag makes it an
    // impure instruction under the descriptor-driven eligibility rules used for all targets.
    static const MirTargetInstructionDesc sub32Desc(
            "SUB32rr",
            9201,
            { MirOperandFlag::Write, MirOperandFlag::Read, MirOperandFlag::Read },
            { nullptr, nullptr, nullptr },
            {},
            {},
            MirInstructionFlags::WritesCPUFlags);

    static const MirTargetInstructionDesc seteDesc(
            "SETE",
            9202,
            { MirOperandFlag::Write },
            { nullptr },
            {},
            {},
            MirInstructionFlags::ReadsCPUFlags);

    static const MirTargetInstructionDesc mov32riDesc(
            "MOV32ri",
            9203,
            { MirOperandFlag::Write, MirOperandFlag::Read },
            { nullptr, nullptr },
            {},
            {},
            MirInstructionFlags::None);

    MirOperand *eax = ob.buildPhysReg(typeTable->i32(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *ebx = ob.buildPhysReg(typeTable->i32(), p1Desc->m_id, p1Desc->m_name, gpr);
    MirOperand *cl  = ob.buildPhysReg(typeTable->i8(),  p2Desc->m_id, p2Desc->m_name, gpr);
    MirOperand *imm0 = ob.buildInt(typeTable->i32(), FlexInt(static_cast<int64_t>(0), 32));

    ib.buildTarget(&sub32Desc, nullptr, { eax, eax, ebx });
    ib.buildTarget(&seteDesc, nullptr, { cl });
    ib.buildTarget(&mov32riDesc, nullptr, { eax, imm0 });
    ib.buildTarget(getTargetDesc()->getDescRET(), nullptr, { cl });

    MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = pm.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());
    MirPassResult res = pm.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_EQ(peepPass->getMetrics().m_deadWritesEliminated, 0u);

    size_t count = 0;
    for (MirInstruction *inst : entry->getInstructions())
    {
        (void)inst;
        count++;
    }
    EXPECT_EQ(count, 4u);
}

// ============================================================================
// 11. Cross-Register Store-to-Load & Redundant-Load Forwarding
// ============================================================================

TEST_F(MirTargetPeepholeTest, TestCrossRegisterStoreToLoadAndRedundantLoadForwarding)
{
    auto *ctx = getBuilderCtx();
    auto *typeTable = ctx->getTypeTable();
    auto *func = createTestFunction("cross_reg_mem_fwd", typeTable->i64());
    auto *entry = func->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirOperandBuilder ob(ctx);
    auto *gpr = getTargetDesc()->getGprClass();
    ASSERT_NE(gpr, nullptr);
    ASSERT_GE(gpr->getRegs().size(), 3u);

    auto regIt = gpr->getRegs().begin();
    auto *p0Desc = regIt->second;
    ++regIt;
    auto *p1Desc = regIt->second;
    ++regIt;
    auto *baseDesc = regIt->second;

    MirOperand *p0 = ob.buildPhysReg(typeTable->i64(), p0Desc->m_id, p0Desc->m_name, gpr);
    MirOperand *p1 = ob.buildPhysReg(typeTable->i64(), p1Desc->m_id, p1Desc->m_name, gpr);
    auto *baseReg = ob.buildPhysReg(typeTable->getPtr(typeTable->i64()), baseDesc->m_id, baseDesc->m_name, gpr);

    MirOperand *mem1 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(16));
    MirOperand *mem2 = ob.buildMem(typeTable->i64(), baseReg, FlexInt(16));

    auto *storeDesc = getTargetDesc()->getDescSTORE64();
    auto *loadDesc = getTargetDesc()->getDescLOAD64();
    auto *retDesc = getTargetDesc()->getDescRET();

    // STORE64 [base + 16], p0
    // LOAD64  p1, [base + 16]   -> forwarded to MOV64rr p1, p0 (if TargetDesc provides findInstructionDesc)
    // RET p1
    ib.buildTarget(storeDesc, nullptr, { mem1, p0 });
    ib.buildTarget(loadDesc, nullptr, { p1, mem2 });
    ib.buildTarget(retDesc, nullptr, { p1 });

    MirPassManager passManager(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    auto *peepPass = passManager.addPass<MirTargetPeepholePass>(ctx, getTargetDesc());
    MirPassResult res = passManager.runPass(peepPass, ctx);
    EXPECT_TRUE(res.m_succeeded);
    if (getTargetDesc()->getRegMoveInstructionDesc(gpr) != nullptr)
    {
        EXPECT_TRUE(res.m_modifiedMir);
        EXPECT_EQ(peepPass->getMetrics().m_spillReloadsForwarded, 1u);
    }
}
