#include "EzProtectorTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/CallingConvDesc.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/MirVerifierPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Pipeline/ProtectionPassRegistry.h"
#include "Pipeline/ProtectionPipeline.h"
#include "Type/MirType.h"
#include "Type/MirTypeTable.h"
#include <memory_resource>

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, MbaAndConstantEncryptionTransformValidMir)
{
    std::pmr::monotonic_buffer_resource arena;
    DiagnosticCollector diags;
    MirTypeTable typeTable(&arena);
    typeTable.initialize(64);
    MirBuilderContext mirCtx(nullptr, &diags, &typeTable, &arena);

    MirType *i64 = typeTable.i64();
    MirOperandBuilder opBuilder(&mirCtx);
    MirRegister *a = opBuilder.buildVReg(i64, "a");
    MirRegister *b = opBuilder.buildVReg(i64, "b");

    MirFunctionBuilder fnBuilder(&mirCtx);
    MirFunction *fn = fnBuilder.build(i64, { a, b }, "obf_kernel", MirLinkage::External);
    ASSERT_NE(fn, nullptr);

    MirBlock *entry = fn->getBlocks().front();
    ASSERT_NE(entry, nullptr);

    MirInstructionBuilder instBuilder(&mirCtx, entry, InsertionType::Append);
    MirRegister *sum = opBuilder.buildVReg(i64, "sum");
    MirRegister *diff = opBuilder.buildVReg(i64, "diff");
    MirRegister *xored = opBuilder.buildVReg(i64, "xored");
    MirRegister *magic = opBuilder.buildVReg(i64, "magic");
    MirRegister *out = opBuilder.buildVReg(i64, "out");

    instBuilder.build(MirInstructionOpCode::ADD, nullptr, { sum, a, b });
    instBuilder.build(MirInstructionOpCode::SUB, nullptr, { diff, a, b });
    instBuilder.build(MirInstructionOpCode::XOR, nullptr, { xored, sum, diff });
    instBuilder.build(MirInstructionOpCode::MOV, nullptr, { magic, opBuilder.buildInt(i64, FlexInt(int64_t{ 0x1337C0DELL }, 64)) });
    instBuilder.build(MirInstructionOpCode::ADD, nullptr, { out, xored, magic });
    instBuilder.build(MirInstructionOpCode::RET, nullptr, { out });

    const size_t beforeCount = entry->getInstrCount();

    ProtectionPolicy policy = ProtectionPolicy::fromPreset(ProtectionLevel::Balanced, 0xCAFEBABEULL);
    policy.obfuscation.mbaDepth = 1;
    policy.virtualization.enabled = false;
    ProtectionContext pCtx(TargetPlatformSpec::fromTriple("x86_64-unknown-linux-gnu"), policy, &diags, &arena);

    ProtectionPassRegistry registry;
    registry.registerBuiltinPasses();
    ProtectionPipeline pipeline;
    for (auto &pass : registry.createAllPasses())
    {
        pipeline.addPass(std::move(pass));
    }
    std::string err;
    ASSERT_TRUE(pipeline.buildSchedule(err)) << err;
    ASSERT_TRUE(pipeline.executeOnMir(mirCtx, pCtx));

    const size_t afterCount = entry->getInstrCount();
    EXPECT_GT(afterCount, beforeCount);

    // Verify literal 0x1337C0DE no longer appears directly in any MOV instruction.
    for (auto it = entry->getInstructions().begin(); it != entry->getInstructions().end(); ++it)
    {
        if ((*it)->getOpCode() == MirInstructionOpCode::MOV && (*it)->getOperandCount() == 2)
        {
            if (auto *imm = (*it)->getOperand(1)->get<MirInteger>())
            {
                EXPECT_NE(imm->getValue().getU64(), 0x1337C0DEULL);
            }
        }
    }

    // Verify resulting MIR passes MirVerifierPass with zero errors.
    MirPassManager passMgr(&diags, &arena);
    MirVerifierPass verifier(&mirCtx);
    const MirPassResult vRes = passMgr.runOnFunction(&verifier, fn, &mirCtx);
    EXPECT_TRUE(vRes.m_succeeded);
}
