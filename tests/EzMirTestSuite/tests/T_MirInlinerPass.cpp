#include "EzMirTestSuite.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/MirInlinerPass.h"
#include "MirPasses/Passes/MirVerifierPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"
#include <vector>

class MirInlinerPassTest : public MirTestSuiteAsGtest
{
  protected:
    size_t countCalls(MirFunction *fn)
    {
        size_t calls = 0;
        for (MirBlock *b : fn->getBlocks())
        {
            for (MirInstruction *inst : b->getInstructions())
            {
                if (inst && !inst->isErased() && inst->getOpCode() == MirInstructionOpCode::CALL)
                    ++calls;
            }
        }
        return calls;
    }
};

TEST_F(MirInlinerPassTest, InlinesLeafFunctionAndVerifies)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *i32Ty = types->i32();
    MirFunctionBuilder fb(ctx);
    MirOperandBuilder ob(ctx);

    // callee: i32 add_one(i32 x) { return x + 1; }
    MirRegister *xParam = ob.buildVReg(i32Ty, "x");
    MirFunction *callee = fb.build(i32Ty, { xParam }, "add_one", MirLinkage::Internal);
    MirBlock *cEntry = callee->getEntryPoint();
    MirRegister *cRes = ob.buildVReg(i32Ty, "res");
    MirInstructionBuilder cib(ctx, cEntry, InsertionType::Append);
    cib.ADD(cRes, xParam, ob.buildInt(i32Ty, FlexInt(1)));
    cib.RET(cRes);

    // caller: i32 main() { r = call add_one(41); return r; }
    MirFunction *caller = fb.build(i32Ty, {}, "main_inl", MirLinkage::External);
    MirBlock *mEntry = caller->getEntryPoint();
    MirRegister *r = ob.buildVReg(i32Ty, "r");
    MirInstructionBuilder mib(ctx, mEntry, InsertionType::Append);
    std::vector<MirOperand *> callOps = { r, ob.buildRef(callee), ob.buildInt(i32Ty, FlexInt(41)) };
    mib.build(MirInstructionOpCode::CALL, nullptr, callOps);
    mib.RET(r);

    MirInlinerPass inliner(ctx);
    MirPassResult res = inliner.runOnModule(ctx, nullptr);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(inliner.getInlinedCount(), 1u);
    EXPECT_EQ(countCalls(caller), 0u);

    MirVerifierPass verifier(ctx);
    MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    EXPECT_TRUE(pm.runOnFunction(&verifier, caller, ctx).m_succeeded);
}

TEST_F(MirInlinerPassTest, RejectsSelfRecursionAndWeakAndVariadic)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *voidTy = getTestFunc()->getReturnType();
    MirFunctionBuilder fb(ctx);
    MirOperandBuilder ob(ctx);

    // self-recursive (External so dead-internal-function elimination does not strip it)
    MirFunction *rec = fb.build(voidTy, {}, "rec", MirLinkage::External);
    {
        MirInstructionBuilder ib(ctx, rec->getEntryPoint(), InsertionType::Append);
        std::vector<MirOperand *> ops = { ob.buildRef(rec) };
        ib.build(MirInstructionOpCode::CALL, nullptr, ops);
        ib.RET();
    }

    // weak callee
    MirFunction *weakFn = fb.build(voidTy, {}, "weak_fn", MirLinkage::Weak);
    {
        MirInstructionBuilder ib(ctx, weakFn->getEntryPoint(), InsertionType::Append);
        ib.RET();
    }

    // variadic callee
    MirFunction *varFn = fb.build(voidTy, {}, "var_fn", MirLinkage::Internal);
    varFn->getAnalysisData()->m_isVariadic = true;
    {
        MirInstructionBuilder ib(ctx, varFn->getEntryPoint(), InsertionType::Append);
        ib.RET();
    }

    MirFunction *caller = fb.build(voidTy, {}, "caller_neg", MirLinkage::External);
    {
        MirInstructionBuilder ib(ctx, caller->getEntryPoint(), InsertionType::Append);
        std::vector<MirOperand *> ops1 = { ob.buildRef(weakFn) };
        ib.build(MirInstructionOpCode::CALL, nullptr, ops1);
        std::vector<MirOperand *> ops2 = { ob.buildRef(varFn) };
        ib.build(MirInstructionOpCode::CALL, nullptr, ops2);
        ib.RET();
    }

    MirInlinerPass inliner(ctx);
    MirPassResult res = inliner.runOnModule(ctx, nullptr);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_FALSE(res.m_modifiedMir);
    EXPECT_EQ(inliner.getInlinedCount(), 0u);
    EXPECT_EQ(countCalls(rec), 1u);
    EXPECT_EQ(countCalls(caller), 2u);
}

TEST_F(MirInlinerPassTest, StripsDeadInternalCalleeAfterInlining)
{
    auto *ctx = getBuilderCtx();
    auto *types = getTypeTable();
    MirType *i32 = types->i32();
    MirFunctionBuilder fb(ctx);
    MirOperandBuilder ob(ctx);

    MirRegister *dParam = ob.buildVReg(i32, "dx");
    MirFunction *deadInternal = fb.build(i32, { dParam }, "dead_internal_helper", MirLinkage::Internal);
    MirBlock *dEntry = deadInternal->getEntryPoint();
    MirRegister *dRes = ob.buildVReg(i32, "dres");
    MirInstructionBuilder dib(ctx, dEntry, InsertionType::Append);
    dib.ADD(dRes, dParam, ob.buildInt(i32, FlexInt(1)));
    dib.RET(dRes);

    MirRegister *eParam = ob.buildVReg(i32, "ex");
    MirFunction *keptExternal = fb.build(i32, { eParam }, "kept_external_helper", MirLinkage::External);
    MirBlock *eEntry = keptExternal->getEntryPoint();
    MirRegister *eRes = ob.buildVReg(i32, "eres");
    MirInstructionBuilder eib(ctx, eEntry, InsertionType::Append);
    eib.ADD(eRes, eParam, ob.buildInt(i32, FlexInt(2)));
    eib.RET(eRes);

    MirFunction *caller = fb.build(i32, {}, "main", MirLinkage::External);
    MirBlock *cEntry = caller->getEntryPoint();
    MirInstructionBuilder cib(ctx, cEntry, InsertionType::Append);
    MirRegister *r1 = ob.buildVReg(i32, "r1");
    MirRegister *r2 = ob.buildVReg(i32, "r2");
    std::vector<MirOperand *> callOps1 = { r1, ob.buildRef(deadInternal), ob.buildInt(i32, FlexInt(10)) };
    std::vector<MirOperand *> callOps2 = { r2, ob.buildRef(keptExternal), r1 };
    cib.build(MirInstructionOpCode::CALL, nullptr, callOps1);
    cib.build(MirInstructionOpCode::CALL, nullptr, callOps2);
    cib.RET(r2);

    MirInlinerPass pass(ctx);
    MirPassResult res = pass.runOnModule(ctx, nullptr);
    EXPECT_TRUE(res.m_succeeded);
    EXPECT_TRUE(res.m_modifiedMir);
    EXPECT_EQ(pass.getInlinedCount(), 2u);

    bool foundInternal = false;
    bool foundExternal = false;
    for (MirFunction *fn : ctx->getFunctions())
    {
        if (fn == deadInternal)
            foundInternal = true;
        if (fn == keptExternal)
            foundExternal = true;
    }
    EXPECT_FALSE(foundInternal);
    EXPECT_TRUE(foundExternal);
}
