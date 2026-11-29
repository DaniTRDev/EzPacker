#include "EzCodeEmitterTestSuite.h"
#include "Helpers.h"
#include "CodeEmitter/RiscV64CodeEmitter.h"
#include "Encoding/RiscV64EncodingDesc.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirRegisterBank.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "riscv64EncodingTable.h"
#include "RiscV64TargetDesc.h"
#include "Block/MirBlock.h"
#include "Instruction/MirInstruction.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Instruction/MirInstructionBuilder.h"
#include "AbiLowerer/MirAbiLowererPass.h"
#include "Legalizer/MirLegalizerPass.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "InstructionSelector/MirInstructionSelectorPass.h"
#include "RegisterAllocator/MirRegisterAllocatorPass.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"

using namespace EzCodeEmitter;
using namespace EzTargets::RiscV64;

// Emits ADDI / ADD / RET through RiscV64CodeEmitter and verifies the emitted 32-bit instruction words.
TEST_F(EzCodeEmitterTestSuite, TestRiscV64CodeEmitterIntegration)
{
    std::pmr::unordered_map<SectionType, CodeSection *> sections(getAllocator());
    Helpers::ObjectFormat::CreateElfSections(sections, getAllocator());

    CodeEmitterContext context(getDiagCollector(), sections, getAllocator());

    RiscV64CodeEmitter emitter;
    emitter.setEncodingResolver([](const MirTargetInstructionDesc *desc) -> const EncodingDesc *
                                { return findEncodingDesc(desc->getName()); });
    emitter.beginFunction(&context, "main");

    MirOperandBuilder opBuilder(getBuilderCtx());
    auto *i64 = getTypeTable()->i64();

    // Registers: a0 (x10), a1 (x11), zero (x0)
    MirRegister *vregA0 = opBuilder.buildVReg(i64);
    vregA0->setRef(MirRegisterRef(10, /*isVirtual=*/false));

    MirRegister *vregA1 = opBuilder.buildVReg(i64);
    vregA1->setRef(MirRegisterRef(11, /*isVirtual=*/false));

    MirRegister *vregZero = opBuilder.buildVReg(i64);
    vregZero->setRef(MirRegisterRef(0, /*isVirtual=*/false));

    // 1. ADDI64ri: a0 = zero + 42
    MirTargetInstructionDesc descADDI("ADDI64ri", 100);
    MirInteger *imm42 = opBuilder.buildInt(i64, FlexInt(42, 64));
    MirOperand *opsAddi1[] = { vregA0, vregZero, imm42 };
    emitter.emitInst(&descADDI, opsAddi1);

    // 2. ADDI64ri: a1 = zero + 10
    MirInteger *imm10 = opBuilder.buildInt(i64, FlexInt(10, 64));
    MirOperand *opsAddi2[] = { vregA1, vregZero, imm10 };
    emitter.emitInst(&descADDI, opsAddi2);

    // 3. ADD64rr: a0 = a0 + a1
    MirTargetInstructionDesc descADD("ADD64rr", 101);
    MirOperand *opsAdd[] = { vregA0, vregA0, vregA1 };
    emitter.emitInst(&descADD, opsAdd);

    // 4. RET
    MirTargetInstructionDesc descRET("RET", 102);
    emitter.emitInst(&descRET, {});

    emitter.endFunction(&context);

    CodeSection *textSec = sections[SectionType::Text];
    textSec->finalize();

    std::span<const uint8_t> code = textSec->getData();
    // 4 instructions * 4 bytes each = 16 bytes
    ASSERT_EQ(code.size(), 16u);

    // Word 0: ADDI a0, zero, 42 -> 0x02A00513
    uint32_t w0 = static_cast<uint32_t>(code[0]) | (static_cast<uint32_t>(code[1]) << 8) |
                  (static_cast<uint32_t>(code[2]) << 16) | (static_cast<uint32_t>(code[3]) << 24);
    EXPECT_EQ(w0 & 0x7F, 0x13u);              // OP-IMM
    EXPECT_EQ((w0 >> 7) & 0x1F, 10u);         // rd = a0
    EXPECT_EQ((w0 >> 15) & 0x1F, 0u);         // rs1 = zero
    EXPECT_EQ((w0 >> 20) & 0xFFF, 42u);       // imm = 42

    // Word 1: ADDI a1, zero, 10
    uint32_t w1 = static_cast<uint32_t>(code[4]) | (static_cast<uint32_t>(code[5]) << 8) |
                  (static_cast<uint32_t>(code[6]) << 16) | (static_cast<uint32_t>(code[7]) << 24);
    EXPECT_EQ(w1 & 0x7F, 0x13u);
    EXPECT_EQ((w1 >> 7) & 0x1F, 11u);         // rd = a1
    EXPECT_EQ((w1 >> 20) & 0xFFF, 10u);       // imm = 10

    // Word 2: ADD a0, a0, a1 -> 0x00B50533
    uint32_t w2 = static_cast<uint32_t>(code[8]) | (static_cast<uint32_t>(code[9]) << 8) |
                  (static_cast<uint32_t>(code[10]) << 16) | (static_cast<uint32_t>(code[11]) << 24);
    EXPECT_EQ(w2 & 0x7F, 0x33u);              // OP
    EXPECT_EQ((w2 >> 7) & 0x1F, 10u);         // rd = a0
    EXPECT_EQ((w2 >> 15) & 0x1F, 10u);        // rs1 = a0
    EXPECT_EQ((w2 >> 20) & 0x1F, 11u);        // rs2 = a1

    // Word 3: RET -> JALR x0, x1, 0 -> 0x00008067
    uint32_t w3 = static_cast<uint32_t>(code[12]) | (static_cast<uint32_t>(code[13]) << 8) |
                  (static_cast<uint32_t>(code[14]) << 16) | (static_cast<uint32_t>(code[15]) << 24);
    EXPECT_EQ(w3 & 0x7F, 0x67u);              // JALR
    EXPECT_EQ((w3 >> 7) & 0x1F, 0u);          // rd = zero
    EXPECT_EQ((w3 >> 15) & 0x1F, 1u);         // rs1 = ra (x1)
}

// Emits float and vector instructions through RiscV64CodeEmitter and verifies binary code output.
TEST_F(EzCodeEmitterTestSuite, TestRiscV64CodeEmitterFloatAndVector)
{
    std::pmr::unordered_map<SectionType, CodeSection *> sections(getAllocator());
    Helpers::ObjectFormat::CreateElfSections(sections, getAllocator());

    CodeEmitterContext context(getDiagCollector(), sections, getAllocator());

    RiscV64CodeEmitter emitter;
    emitter.setEncodingResolver([](const MirTargetInstructionDesc *desc) -> const EncodingDesc *
                                { return findEncodingDesc(desc->getName()); });
    emitter.beginFunction(&context, "vec_fn");

    MirOperandBuilder opBuilder(getBuilderCtx());
    auto *f32 = getTypeTable()->f32();
    auto *i64 = getTypeTable()->i64();
    auto *v4i32 = getTypeTable()->v4i32();

    // Floating point registers: fa0 (f10), fa1 (f11), fa2 (f12)
    MirRegister *vregFa0 = opBuilder.buildVReg(f32);
    vregFa0->setRef(MirRegisterRef(10, /*isVirtual=*/false));

    MirRegister *vregFa1 = opBuilder.buildVReg(f32);
    vregFa1->setRef(MirRegisterRef(11, /*isVirtual=*/false));

    MirRegister *vregFa2 = opBuilder.buildVReg(f32);
    vregFa2->setRef(MirRegisterRef(12, /*isVirtual=*/false));

    // Vector registers: v1, v2, v3
    MirRegister *vregV1 = opBuilder.buildVReg(v4i32);
    vregV1->setRef(MirRegisterRef(1, /*isVirtual=*/false));

    MirRegister *vregV2 = opBuilder.buildVReg(v4i32);
    vregV2->setRef(MirRegisterRef(2, /*isVirtual=*/false));

    MirRegister *vregV3 = opBuilder.buildVReg(v4i32);
    vregV3->setRef(MirRegisterRef(3, /*isVirtual=*/false));

    // GPR base register: a0 (x10)
    MirRegister *vregA0 = opBuilder.buildVReg(i64);
    vregA0->setRef(MirRegisterRef(10, /*isVirtual=*/false));

    // 1. FADD_S fa0, fa1, fa2
    MirTargetInstructionDesc descFAdd("FADD_S", 200);
    MirOperand *opsFAdd[] = { vregFa0, vregFa1, vregFa2 };
    emitter.emitInst(&descFAdd, opsFAdd);

    // 2. VADD_VV v1, v2, v3
    MirTargetInstructionDesc descVAdd("VADD_VV", 201);
    MirOperand *opsVAdd[] = { vregV1, vregV2, vregV3 };
    emitter.emitInst(&descVAdd, opsVAdd);

    // 3. VLE32_V v1, a0
    MirTargetInstructionDesc descVLe("VLE32_V", 202);
    MirOperand *opsVLe[] = { vregV1, vregA0 };
    emitter.emitInst(&descVLe, opsVLe);

    // 4. VSE32_V v1, a0
    MirTargetInstructionDesc descVSe("VSE32_V", 203);
    MirOperand *opsVSe[] = { vregV1, vregA0 };
    emitter.emitInst(&descVSe, opsVSe);

    emitter.endFunction(&context);

    CodeSection *textSec = sections[SectionType::Text];
    textSec->finalize();

    std::span<const uint8_t> code = textSec->getData();
    ASSERT_EQ(code.size(), 16u);

    // Word 0: FADD_S fa0, fa1, fa2 -> opcode 0x53
    uint32_t w0 = static_cast<uint32_t>(code[0]) | (static_cast<uint32_t>(code[1]) << 8) |
                  (static_cast<uint32_t>(code[2]) << 16) | (static_cast<uint32_t>(code[3]) << 24);
    EXPECT_EQ(w0 & 0x7F, 0x53u);
    EXPECT_EQ((w0 >> 7) & 0x1F, 10u);   // fa0
    EXPECT_EQ((w0 >> 15) & 0x1F, 11u);  // fa1
    EXPECT_EQ((w0 >> 20) & 0x1F, 12u);  // fa2
    EXPECT_EQ((w0 >> 25) & 0x7F, 0x00u);

    // Word 1: VADD_VV v1, v2, v3 -> opcode 0x57
    uint32_t w1 = static_cast<uint32_t>(code[4]) | (static_cast<uint32_t>(code[5]) << 8) |
                  (static_cast<uint32_t>(code[6]) << 16) | (static_cast<uint32_t>(code[7]) << 24);
    EXPECT_EQ(w1 & 0x7F, 0x57u);
    EXPECT_EQ((w1 >> 7) & 0x1F, 1u);    // v1
    EXPECT_EQ((w1 >> 12) & 0x7, 0u);    // OPIVV
    EXPECT_EQ((w1 >> 15) & 0x1F, 2u);   // v2
    EXPECT_EQ((w1 >> 20) & 0x1F, 3u);   // v3

    // Word 2: VLE32_V v1, a0 -> opcode 0x07
    uint32_t w2 = static_cast<uint32_t>(code[8]) | (static_cast<uint32_t>(code[9]) << 8) |
                  (static_cast<uint32_t>(code[10]) << 16) | (static_cast<uint32_t>(code[11]) << 24);
    EXPECT_EQ(w2 & 0x7F, 0x07u);
    EXPECT_EQ((w2 >> 7) & 0x1F, 1u);
    EXPECT_EQ((w2 >> 12) & 0x7, 6u);    // e32
    EXPECT_EQ((w2 >> 15) & 0x1F, 10u);  // a0
    EXPECT_EQ((w2 >> 25) & 0x7F, 0x01u);

    // Word 3: VSE32_V v1, a0 -> opcode 0x27
    uint32_t w3 = static_cast<uint32_t>(code[12]) | (static_cast<uint32_t>(code[13]) << 8) |
                  (static_cast<uint32_t>(code[14]) << 16) | (static_cast<uint32_t>(code[15]) << 24);
    EXPECT_EQ(w3 & 0x7F, 0x27u);
    EXPECT_EQ((w3 >> 7) & 0x1F, 1u);
    EXPECT_EQ((w3 >> 12) & 0x7, 6u);    // e32
    EXPECT_EQ((w3 >> 15) & 0x1F, 10u);  // a0
    EXPECT_EQ((w3 >> 25) & 0x7F, 0x01u);
}

namespace
{

std::vector<uint32_t> runRiscV64PipelineAndEmit(MirBuilderContext *ctx,
                                                MirFunction *fn,
                                                RiscV64TargetDesc &target,
                                                std::vector<std::string> *outMnemonics = nullptr)
{
    if (!fn->getCallingConv())
        fn->setCallingConv(target.getDefaultCallingConv());
    MirPassManager pm(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    pm.setActiveFunction(fn);
    pm.setTestMode();
    pm.addPass<CodeFlowAnalysisPass>(ctx);
    pm.addPass<LivenessAnalysisPass>(ctx);

    MirLegalizerPass legPass(ctx, &target);
    EXPECT_TRUE(pm.runPass(&legPass, ctx).m_succeeded);

    MirAbiLowererPass abiPass(ctx);
    EXPECT_TRUE(pm.runPass(&abiPass, ctx).m_succeeded);

    MirInstructionSelectorPass iselPass(ctx, &target);
    auto iselRes = pm.runPass(&iselPass, ctx);
    if (!iselRes.m_succeeded)
    {
        for (MirBlock *blk : fn->getBlocks())
            for (MirInstruction *inst : blk->getInstructions())
                if (!inst->isErased() && !inst->isSelected() && !inst->getTargetDesc())
                    ADD_FAILURE() << "Unselected op: " << static_cast<int>(inst->getOpCode());
    }
    EXPECT_TRUE(iselRes.m_succeeded);

    MirRegisterAllocatorPass raPass(ctx, &target, /*coalescing=*/true);
    EXPECT_TRUE(pm.runPass(&raPass, ctx).m_succeeded);

    std::pmr::unordered_map<SectionType, CodeSection *> sections(ctx->getGlobalAllocator());
    Helpers::ObjectFormat::CreateElfSections(sections, ctx->getGlobalAllocator());
    CodeEmitterContext emitCtx(ctx->getDiagCollector(), sections, ctx->getGlobalAllocator());

    auto emitter = target.createCodeEmitter();
    EXPECT_NE(emitter, nullptr);

    emitter->beginFunction(&emitCtx, fn);
    for (MirBlock *blk : fn->getBlocks())
    {
        emitter->bindLabel(blk->getId());
        for (MirInstruction *inst : blk->getInstructions())
        {
            if (inst->isErased() || !inst->getTargetDesc())
                continue;
            if (outMnemonics)
                outMnemonics->emplace_back(inst->getTargetDesc()->getName());
            std::vector<MirOperand *> ops;
            ops.reserve(inst->getOperandCount());
            for (size_t i = 0; i < inst->getOperandCount(); ++i)
                ops.push_back(inst->getOperand(i));
            emitter->emitInst(inst->getTargetDesc(), ops);
        }
    }
    emitter->endFunction(&emitCtx, fn);

    CodeSection *textSec = sections[SectionType::Text];
    textSec->finalize();
    std::span<const uint8_t> bytes = textSec->getData();
    std::vector<uint32_t> words;
    for (size_t i = 0; i + 4 <= bytes.size(); i += 4)
    {
        uint32_t w = static_cast<uint32_t>(bytes[i]) | (static_cast<uint32_t>(bytes[i + 1]) << 8) |
                     (static_cast<uint32_t>(bytes[i + 2]) << 16) | (static_cast<uint32_t>(bytes[i + 3]) << 24);
        words.push_back(w);
    }
    return words;
}

} // namespace

// End-to-end MIR -> Legalize -> ISel -> RA -> Emit test for Bitmanip patterns (enabled vs disabled + multi-use safety).
TEST_F(EzCodeEmitterTestSuite, TestRiscV64BitmanipEndToEndPipeline)
{
    auto *ctx = getBuilderCtx();
    auto *tt = ctx->getTypeTable();
    MirOperandBuilder ob(ctx);

    auto buildBitmanipFn = [&](const char *name, RiscV64TargetDesc &target, bool includeShifts) -> MirFunction *
    {
        MirFunctionBuilder fb(ctx);
        MirFunction *fn = fb.build(tt->_void(), {}, name);
        MirBlock *entry = fn->getEntryPoint();
        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);

        MirRegisterClass *gpr64 = target.getGprClass();
        MirRegisterClass *gpr32 = target.getAvailableRegisterBanks()[0]->getClass("GPR32");

        MirRegister *x = ob.buildVReg(tt->i64(), "x");
        MirRegister *y = ob.buildVReg(tt->i64(), "y");
        MirRegister *w = ob.buildVReg(tt->i32(), "w");
        MirRegister *h = ob.buildVReg(tt->i16(), "h");
        MirRegister *b = ob.buildVReg(tt->i8(), "b");
        MirRegister *pOut = ob.buildVReg(tt->getPtr(tt->_void()), "pOut");

        MirRegister *a0 = ob.buildPhysReg(tt->i64(), 10, "a0", gpr64);
        MirRegister *a1 = ob.buildPhysReg(tt->i64(), 11, "a1", gpr64);
        MirRegister *a2 = ob.buildPhysReg(tt->i32(), 12, "a2", gpr32);
        MirRegister *a3 = ob.buildPhysReg(tt->i16(), 13, "a3", gpr32);
        MirRegister *a4 = ob.buildPhysReg(tt->i8(), 14, "a4", gpr32);
        MirRegister *a5 = ob.buildPhysReg(tt->getPtr(tt->_void()), 15, "a5", gpr64);
        ib.MOV(x, a0);
        ib.MOV(y, a1);
        ib.MOV(w, a2);
        ib.MOV(h, a3);
        ib.MOV(b, a4);
        ib.MOV(pOut, a5);

        MirRegister *acc = ob.buildVReg(tt->i64(), "acc0");
        ib.ADD(acc, x, y);

        if (includeShifts)
        {
            // SH2ADD: (x << 2) + y
            MirRegister *sh2 = ob.buildVReg(tt->i64(), "sh2");
            ib.SHL(sh2, x, ob.buildInt(tt->i64(), FlexInt(2, 64)));
            MirRegister *s2a = ob.buildVReg(tt->i64(), "s2a");
            ib.ADD(s2a, sh2, y);

            // Multi-use ZEXT + SHL: z = zext(w), s = z << 2, u1 = s + y, u2 = s + z
            MirRegister *z = ob.buildVReg(tt->i64(), "z");
            ib.ZEXT(z, w);
            MirRegister *sz = ob.buildVReg(tt->i64(), "sz");
            ib.SHL(sz, z, ob.buildInt(tt->i64(), FlexInt(2, 64)));
            MirRegister *u1 = ob.buildVReg(tt->i64(), "u1");
            ib.ADD(u1, sz, y);
            MirRegister *u2 = ob.buildVReg(tt->i64(), "u2");
            ib.ADD(u2, sz, z);

            // RORI: (x << 5) | (x >> 59)
            MirRegister *rl = ob.buildVReg(tt->i64(), "rl");
            ib.SHL(rl, x, ob.buildInt(tt->i64(), FlexInt(5, 64)));
            MirRegister *rr = ob.buildVReg(tt->i64(), "rr");
            ib.SHR(rr, x, ob.buildInt(tt->i64(), FlexInt(59, 64)));
            MirRegister *rot = ob.buildVReg(tt->i64(), "rot");
            ib.OR(rot, rl, rr);

            MirRegister *t1 = ob.buildVReg(tt->i64(), "t1");
            ib.ADD(t1, s2a, u1);
            MirRegister *t2 = ob.buildVReg(tt->i64(), "t2");
            ib.ADD(t2, u2, rot);
            MirRegister *t3 = ob.buildVReg(tt->i64(), "t3");
            ib.ADD(t3, t1, t2);
            MirRegister *nextAcc = ob.buildVReg(tt->i64(), "acc_sh");
            ib.ADD(nextAcc, acc, t3);
            acc = nextAcc;
        }

        // ANDN: x & ~y
        MirRegister *ny = ob.buildVReg(tt->i64(), "ny");
        ib.XOR(ny, y, ob.buildInt(tt->i64(), FlexInt(-1, 64)));
        MirRegister *an = ob.buildVReg(tt->i64(), "an");
        ib.AND(an, x, ny);

        // BSETI: x | (1 << 7)
        MirRegister *bs = ob.buildVReg(tt->i64(), "bs");
        ib.OR(bs, x, ob.buildInt(tt->i64(), FlexInt(128, 64)));

        // ZEXT_H & SEXT_B
        MirRegister *zh = ob.buildVReg(tt->i64(), "zh");
        ib.ZEXT(zh, h);
        MirRegister *sb = ob.buildVReg(tt->i64(), "sb");
        ib.SEXT(sb, b);

        MirRegister *acc1 = ob.buildVReg(tt->i64(), "acc1");
        ib.ADD(acc1, an, bs);
        MirRegister *acc2 = ob.buildVReg(tt->i64(), "acc2");
        ib.ADD(acc2, zh, sb);
        MirRegister *acc3 = ob.buildVReg(tt->i64(), "acc3");
        ib.ADD(acc3, acc1, acc2);
        MirRegister *ret = ob.buildVReg(tt->i64(), "ret");
        ib.ADD(ret, acc, acc3);
        ib.STORE(pOut, ret);
        ib.RET();
        return fn;
    };

    // 1. Default (Bitmanip disabled): none of SH2ADD/ANDN/RORI/BSETI/ZEXT_H/SEXT_B may fire
    {
        RiscV64TargetDesc targetDisabled(ctx);
        targetDisabled.initialize();
        ctx->setDefaultCallingConvention(targetDisabled.getDefaultCallingConv());
        MirFunction *fnDisabled = buildBitmanipFn("bitmanip_disabled", targetDisabled, /*includeShifts=*/false);

        std::vector<std::string> mnemonics;
        auto words = runRiscV64PipelineAndEmit(ctx, fnDisabled, targetDisabled, &mnemonics);
        EXPECT_FALSE(words.empty());
        for (const auto &m : mnemonics)
        {
            EXPECT_NE(m, "SH2ADD");
            EXPECT_NE(m, "ANDN");
            EXPECT_NE(m, "RORI");
            EXPECT_NE(m, "BSETI");
            EXPECT_NE(m, "ZEXT_H");
            EXPECT_NE(m, "SEXT_B");
        }
    }

    // 2. Enabled (+zba,+zbb,+zbc,+zbs): Bitmanip instructions fire and multi-use producers survive
    {
        RiscV64TargetDesc targetEnabled(ctx);
        targetEnabled.initialize();
        ctx->setDefaultCallingConvention(targetEnabled.getDefaultCallingConv());
        ASSERT_TRUE(targetEnabled.applyFeatures(std::vector<std::string>{ "+zba", "+zbb", "+zbc", "+zbs" }));
        MirFunction *fnEnabled = buildBitmanipFn("bitmanip_enabled", targetEnabled, /*includeShifts=*/true);

        std::vector<std::string> mnemonics;
        auto words = runRiscV64PipelineAndEmit(ctx, fnEnabled, targetEnabled, &mnemonics);
        EXPECT_FALSE(words.empty());

        auto hasInst = [&](std::string_view name)
        { return std::find(mnemonics.begin(), mnemonics.end(), name) != mnemonics.end(); };

        EXPECT_TRUE(hasInst("SH2ADD"));
        EXPECT_TRUE(hasInst("ANDN"));
        EXPECT_TRUE(hasInst("RORI"));
        EXPECT_TRUE(hasInst("BSETI"));
        EXPECT_TRUE(hasInst("ZEXT_H"));
        EXPECT_TRUE(hasInst("SEXT_B"));
    }
}

// End-to-end MIR -> Legalize -> ISel -> RA -> Emit test for 128-bit and 256-bit RVV SIMD.
TEST_F(EzCodeEmitterTestSuite, TestRiscV64Rvv128And256EndToEndPipeline)
{
    auto *ctx = getBuilderCtx();
    auto *tt = ctx->getTypeTable();
    MirOperandBuilder ob(ctx);

    RiscV64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getDefaultCallingConv());
    ASSERT_TRUE(target.hasExtension("rv64v"));

    MirType *ptrTy = tt->getPtr(tt->_void());
    MirFunctionBuilder fb(ctx);
    MirFunction *fn = fb.build(tt->_void(), {}, "rvv_kernel");
    MirBlock *entry = fn->getEntryPoint();
    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);

    MirRegister *p128 = ob.buildVReg(ptrTy, "p128");
    MirRegister *p256 = ob.buildVReg(ptrTy, "p256");
    MirRegister *p32x8 = ob.buildVReg(ptrTy, "p32x8");
    MirRegister *sI32 = ob.buildVReg(tt->i32(), "si32");
    MirRegister *sF32 = ob.buildVReg(tt->f32(), "sf32");

    MirRegisterClass *gpr64 = target.getGprClass();
    MirRegisterClass *gpr32 = target.getAvailableRegisterBanks()[0]->getClass("GPR32");
    MirRegisterClass *fpr32 = target.getAvailableRegisterBanks()[1]->getClass("FPR32");

    ib.MOV(p128, ob.buildPhysReg(ptrTy, 10, "a0", gpr64));
    ib.MOV(p256, ob.buildPhysReg(ptrTy, 11, "a1", gpr64));
    ib.MOV(p32x8, ob.buildPhysReg(ptrTy, 12, "a2", gpr64));
    ib.MOV(sI32, ob.buildPhysReg(tt->i32(), 13, "a3", gpr32));
    ib.MOV(sF32, ob.buildPhysReg(tt->f32(), 10, "fa0", fpr32));

    // 128-bit v4i32: VLOAD, VBROADCAST, VADD, VSUB, VNEG, VNOT, VANDN, VINSERT, VSHUFFLE, VEXTRACT, VSTORE
    MirRegister *v128a = ob.buildVReg(tt->v4i32(), "v128a");
    ib.VLOAD(v128a, p128);
    MirRegister *v128b = ob.buildVReg(tt->v4i32(), "v128b");
    ib.VBROADCAST(v128b, sI32);
    MirRegister *v128add = ob.buildVReg(tt->v4i32(), "v128add");
    ib.VADD(v128add, v128a, v128b);
    MirRegister *v128sub = ob.buildVReg(tt->v4i32(), "v128sub");
    ib.VSUB(v128sub, v128add, v128b);
    MirRegister *v128neg = ob.buildVReg(tt->v4i32(), "v128neg");
    ib.VNEG(v128neg, v128sub);
    MirRegister *v128not = ob.buildVReg(tt->v4i32(), "v128not");
    ib.VNOT(v128not, v128neg);
    MirRegister *v128andn = ob.buildVReg(tt->v4i32(), "v128andn");
    ib.VANDN(v128andn, v128not, v128a);
    MirRegister *v128ins = ob.buildVReg(tt->v4i32(), "v128ins");
    ib.VINSERT(v128ins, v128andn, sI32, ob.buildInt(tt->i64(), FlexInt(2)));
    MirRegister *v128shuf = ob.buildVReg(tt->v4i32(), "v128shuf");
    ib.VSHUFFLE(v128shuf, v128ins, v128a, ob.buildInt(tt->i64(), FlexInt(0x1B)));
    MirRegister *ext128 = ob.buildVReg(tt->i32(), "ext128");
    ib.VEXTRACT(ext128, v128shuf, ob.buildInt(tt->i64(), FlexInt(1)));
    ib.VSTORE(p128, v128shuf);

    // 128-bit v4f32: VBROADCAST + VADD
    MirRegister *vf128 = ob.buildVReg(tt->v4f32(), "vf128");
    ib.VBROADCAST(vf128, sF32);
    MirRegister *vf128sum = ob.buildVReg(tt->v4f32(), "vf128sum");
    ib.VADD(vf128sum, vf128, vf128);
    ib.VSTORE(p128, vf128sum);

    // 256-bit v8i32 & v8f32 (LMUL=m2 -> even VR256 registers)
    MirRegister *v256a = ob.buildVReg(tt->v8i32(), "v256a");
    ib.VLOAD(v256a, p256);
    MirRegister *v256b = ob.buildVReg(tt->v8i32(), "v256b");
    ib.VBROADCAST(v256b, ext128);
    MirRegister *v256sum = ob.buildVReg(tt->v8i32(), "v256sum");
    ib.VADD(v256sum, v256a, v256b);
    ib.VSTORE(p256, v256sum);

    MirRegister *vf256 = ob.buildVReg(tt->v8f32(), "vf256");
    ib.VLOAD(vf256, p256);
    MirRegister *vf256neg = ob.buildVReg(tt->v8f32(), "vf256neg");
    ib.VNEG(vf256neg, vf256);
    ib.VSTORE(p256, vf256neg);

    // 256-bit v32i8 (vl=32 -> must emit VSETVLI, not VSETIVLI)
    MirRegister *v32 = ob.buildVReg(tt->v32i8(), "v32");
    ib.VLOAD(v32, p32x8);
    MirRegister *v32b = ob.buildVReg(tt->v32i8(), "v32b");
    ib.VNOT(v32b, v32);
    ib.VSTORE(p32x8, v32b);

    ib.RET();

    std::vector<std::string> mnemonics;
    auto words = runRiscV64PipelineAndEmit(ctx, fn, target, &mnemonics);
    EXPECT_FALSE(words.empty());

    auto hasInst = [&](std::string_view name)
    { return std::find(mnemonics.begin(), mnemonics.end(), name) != mnemonics.end(); };

    EXPECT_TRUE(hasInst("VSETIVLI"));
    EXPECT_TRUE(hasInst("VSETVLI"));
    EXPECT_TRUE(hasInst("VADD_VV"));
    EXPECT_TRUE(hasInst("VSUB_VV"));
    EXPECT_TRUE(hasInst("VRSUB_VI"));
    EXPECT_TRUE(hasInst("VXOR_VI"));
    EXPECT_TRUE(hasInst("VAND_VV"));
    EXPECT_TRUE(hasInst("VMV_V_X"));
    EXPECT_TRUE(hasInst("VFMV_V_F"));
    EXPECT_TRUE(hasInst("VSLIDEDOWN_VI"));
    EXPECT_TRUE(hasInst("VMV_X_S"));
    EXPECT_TRUE(hasInst("VSLIDEUP_VI"));
    EXPECT_TRUE(hasInst("VRGATHER_VV"));
    EXPECT_TRUE(hasInst("VFADD_VV"));
    EXPECT_TRUE(hasInst("VFNEG_V"));
    EXPECT_TRUE(hasInst("VLE32_V"));
    EXPECT_TRUE(hasInst("VSE32_V"));
    EXPECT_TRUE(hasInst("VLE8_V"));
    EXPECT_TRUE(hasInst("VSE8_V"));

    // Verify all VR256 registers allocated by RA are even (LMUL=m2 alignment)
    for (MirBlock *blk : fn->getBlocks())
    {
        for (MirInstruction *inst : blk->getInstructions())
        {
            if (inst->isErased())
                continue;
            for (size_t i = 0; i < inst->getOperandCount(); ++i)
            {
                if (auto *r = inst->getOperand(i)->get<MirRegister>())
                {
                    if (r->getRegClass() && std::string_view(r->getRegClass()->getName()) == "VR256")
                    {
                        const MirRegisterDescriptor *found = nullptr;
                        for (const auto &[regName, desc] : r->getRegClass()->getRegs())
                        {
                            if (desc && desc->m_id == r->getRegId())
                            {
                                found = desc;
                                break;
                            }
                        }
                        ASSERT_NE(found, nullptr);
                        EXPECT_EQ(found->m_hwEncoding % 2, 0u) << "VR256 must use even physical registers";
                    }
                }
            }
        }
    }

    // Verify at least one VSETIVLI has tail-undisturbed (tu: bit 7 of vtypei == 0, i.e., bit 27 of word == 0)
    bool foundTuVsetivli = false;
    for (uint32_t w : words)
    {
        if ((w & 0x7Fu) == 0x57u && ((w >> 12) & 0x7u) == 0x7u && ((w >> 30) & 0x3u) == 0x3u)
        {
            uint32_t vtypei = (w >> 20) & 0x3FFu;
            if ((vtypei & 0x40u) == 0u) // vta == 0 (tail-undisturbed)
                foundTuVsetivli = true;
        }
    }
    EXPECT_TRUE(foundTuVsetivli);
}

// Regression test for RISC-V 64 MOV_ADDR, selectShift, selectUnary, and selectImmFallback
// (including SUB -2048 boundary, INT32_MAX 0x7FFFFFFF 64-bit materialization, and full 64-bit immediates).
TEST_F(EzCodeEmitterTestSuite, TestRiscV64MovAddrShiftUnaryAndImmFallback)
{
    auto *ctx = getBuilderCtx();
    auto *tt = getTypeTable();
    RiscV64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getDefaultCallingConv());

    MirOperandBuilder ob(ctx);
    MirRegister *p0 = ob.buildVReg(tt->i64(), "p0");
    MirRegister *p1 = ob.buildVReg(tt->i64(), "p1");

    MirFunctionBuilder fb(ctx);
    MirFunction *helperFn = fb.declare(tt->i64(), std::initializer_list<MirType *>{}, "rv64_helper_sym", MirLinkage::External);
    MirFunction *fn = fb.build(tt->i64(), { p0, p1 }, "rv64_movaddr_shift_imm");
    MirBlock *entry = fn->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);

    // 1. MOV_ADDR with function reference
    MirRegister *fnAddr = ob.buildVReg(tt->i64(), "fn_addr");
    ib.MOV_ADDR(fnAddr, ob.buildRef(helperFn));

    // 2. selectShift: SHL/SHR/SAR with immediate and register shift amounts, plus 64-bit imm src1
    MirRegister *sh1 = ob.buildVReg(tt->i64(), "sh1");
    ib.SHL(sh1, p0, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(5))));

    MirRegister *sh2 = ob.buildVReg(tt->i64(), "sh2");
    ib.SHR(sh2, sh1, p1);

    MirRegister *sh3 = ob.buildVReg(tt->i64(), "sh3");
    ib.SAR(sh3, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(0x123456789ABCDEF0LL))), p1);

    // 3. selectUnary: NEG and NOT
    MirRegister *negv = ob.buildVReg(tt->i64(), "negv");
    ib.NEG(negv, sh2);

    MirRegister *notv = ob.buildVReg(tt->i64(), "notv");
    ib.NOT(notv, negv);

    // 4. selectImmFallback:
    //    - SUB with +2048 -> fits in ADDI -2048
    //    - SUB with -2048 -> -(-2048) = +2048 does NOT fit in simm12, must materialize
    //    - ADD with INT32_MAX (0x7FFFFFFF) on i64 -> must use full 64-bit path (SLLI64ri), not LUI+ADDI64ri
    //    - ADD with large 64-bit immediate 0x0123456789ABCDEF
    MirRegister *subPos = ob.buildVReg(tt->i64(), "sub_pos2048");
    ib.SUB(subPos, notv, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(2048))));

    MirRegister *subNeg = ob.buildVReg(tt->i64(), "sub_neg2048");
    ib.SUB(subNeg, subPos, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(-2048))));

    MirRegister *addMax32 = ob.buildVReg(tt->i64(), "add_max32");
    ib.ADD(addMax32, subNeg, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(0x7FFFFFFFLL))));

    MirRegister *addBig64 = ob.buildVReg(tt->i64(), "add_big64");
    ib.ADD(addBig64, addMax32, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(0x0123456789ABCDEFLL))));

    MirRegister *acc1 = ob.buildVReg(tt->i64(), "acc1");
    ib.XOR(acc1, addBig64, sh3);

    MirRegister *acc2 = ob.buildVReg(tt->i64(), "acc2");
    ib.ADD(acc2, acc1, fnAddr);

    ib.RET(acc2);

    std::vector<std::string> mnemonics;
    auto words = runRiscV64PipelineAndEmit(ctx, fn, target, &mnemonics);
    EXPECT_FALSE(words.empty());

    auto hasInst = [&](std::string_view name)
    { return std::find(mnemonics.begin(), mnemonics.end(), name) != mnemonics.end(); };

    EXPECT_TRUE(hasInst("SLLI64ri"));
    EXPECT_TRUE(hasInst("SRL64rr"));
    EXPECT_TRUE(hasInst("SRA64rr"));
    EXPECT_TRUE(hasInst("SUB64rr"));
    EXPECT_TRUE(hasInst("XORI64ri"));
    EXPECT_TRUE(hasInst("ADDI64ri"));
}

// Verifies RISC-V compare-and-branch fusion (with fallthrough JAL elision / inversion),
// simm12 immediate ALU folding, and single-use LOAD + ZEXT/SEXT folding into LHU/LH.
TEST_F(EzCodeEmitterTestSuite, TestRiscV64CompareBranchSimm12AndLoadExtFold)
{
    auto *ctx = getBuilderCtx();
    auto *tt = getTypeTable();
    RiscV64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getDefaultCallingConv());

    auto *gpr64 = target.getAvailableRegisterBanks()[0]->getClass("GPR64");
    ASSERT_NE(gpr64, nullptr);

    MirOperandBuilder ob(ctx);
    MirFunctionBuilder fb(ctx);
    MirFunction *fn = fb.build(tt->i64(), {}, "rv64_opt_test");
    MirBlock *entry = fn->getEntryPoint();
    MirBlockBuilder bb(ctx, fn);
    MirBlock *trueBlk = bb.build(nullptr, "true_next");
    MirBlock *falseBlk = bb.build(nullptr, "false_far");

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirType *ptrI16 = tt->getPtr(tt->i16());
    MirRegister *p = ob.buildVReg(ptrI16, "p");
    ib.MOV(p, ob.buildPhysReg(ptrI16, 10, "a0", gpr64));
    MirRegister *ld = ob.buildVReg(tt->i16(), "ld");
    ib.LOAD(ld, p);
    MirRegister *zext = ob.buildVReg(tt->i64(), "zext");
    ib.ZEXT(zext, ld);
    MirRegister *c = ob.buildVReg(tt->i64(), "c");
    ib.MOV(c, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(7), 64)));
    MirRegister *xored = ob.buildVReg(tt->i64(), "xored");
    ib.XOR(xored, zext, c);
    MirRegister *b = ob.buildVReg(tt->i64(), "b");
    ib.MOV(b, ob.buildPhysReg(tt->i64(), 11, "a1", gpr64));
    MirRegister *cmp = ob.buildVReg(tt->i64(), "cmp");
    ib.CMP_SLT(cmp, xored, b);
    ib.BR_COND(cmp, ob.buildRef(trueBlk), ob.buildRef(falseBlk));

    MirInstructionBuilder ibT(ctx, trueBlk, InsertionType::Append);
    ibT.RET();
    MirInstructionBuilder ibF(ctx, falseBlk, InsertionType::Append);
    ibF.RET();

    ASSERT_TRUE(target.getInstructionSelector()->selectFunction(ctx, fn));

    std::vector<std::string> entryInsts;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getTargetDesc() && inst->getTargetDesc()->getName())
        {
            entryInsts.emplace_back(inst->getTargetDesc()->getName());
        }
    }
    auto has = [&](std::string_view n)
    { return std::find(entryInsts.begin(), entryInsts.end(), n) != entryInsts.end(); };

    EXPECT_TRUE(has("LHU"));
    EXPECT_FALSE(has("SLLI64ri"));
    EXPECT_FALSE(has("SRLI64ri"));
    EXPECT_TRUE(has("XORI64ri"));
    EXPECT_FALSE(has("XOR64rr"));
    // trueBlk is nextBlock -> inverted BGE to falseBlk with no trailing JAL!
    EXPECT_TRUE(has("BGE"));
    EXPECT_FALSE(has("SLT64rr"));
    EXPECT_FALSE(has("JAL"));
}

// Verifies RV64 32-bit ordered comparisons emit ADDI32ri (sext.w) canonicalization before
// 64-bit BLTU/SLTIU so upper 32 garbage bits cannot corrupt 32-bit comparisons.
TEST_F(EzCodeEmitterTestSuite, TestRiscV64OrderedCmp32Canonicalization)
{
    auto *ctx = getBuilderCtx();
    auto *tt = getTypeTable();
    RiscV64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getDefaultCallingConv());

    auto *gpr32 = target.getAvailableRegisterBanks()[0]->getClass("GPR32");
    ASSERT_NE(gpr32, nullptr);

    // Case 1: 32-bit CMP_ULT with 0xFFFFFFFF (-1 in simm12) -> ADDI32ri (sext.w) + SLTIU64ri
    {
        MirOperandBuilder ob(ctx);
        MirFunctionBuilder fb(ctx);
        MirFunction *fn = fb.build(tt->i32(), {}, "rv64_cmp32_sltiu");
        MirBlock *entry = fn->getEntryPoint();

        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        MirRegister *a = ob.buildVReg(tt->i32(), "a");
        ib.MOV(a, ob.buildPhysReg(tt->i32(), 10, "a0", gpr32));
        MirRegister *res = ob.buildVReg(tt->i32(), "res");
        ib.CMP_ULT(res, a, ob.buildInt(tt->i32(), FlexInt(static_cast<int64_t>(0xFFFFFFFFu), 32)));
        ib.MOV(ob.buildPhysReg(tt->i32(), 10, "a0", gpr32), res);
        ib.RET();

        ASSERT_TRUE(target.getInstructionSelector()->selectFunction(ctx, fn));

        std::vector<std::string> insts;
        for (MirInstruction *inst : entry->getInstructions())
        {
            if (inst->getTargetDesc() && inst->getTargetDesc()->getName())
            {
                insts.emplace_back(inst->getTargetDesc()->getName());
            }
        }
        auto has = [&](std::string_view n) { return std::find(insts.begin(), insts.end(), n) != insts.end(); };
        EXPECT_TRUE(has("ADDI32ri"));
        EXPECT_TRUE(has("SLTIU64ri"));
    }

    // Case 2: 32-bit CMP_ULT + BR_COND -> ADDI32ri (sext.w) on both operands + BLTU
    {
        MirOperandBuilder ob(ctx);
        MirFunctionBuilder fb(ctx);
        MirFunction *fn = fb.build(tt->_void(), {}, "rv64_cmp32_br");
        MirBlock *entry = fn->getEntryPoint();
        MirBlockBuilder bb(ctx, fn);
        MirBlock *falseBlk = bb.build(nullptr, "false_next");
        MirBlock *trueBlk = bb.build(nullptr, "true_far");

        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        MirRegister *a = ob.buildVReg(tt->i32(), "a");
        MirRegister *b = ob.buildVReg(tt->i32(), "b");
        ib.MOV(a, ob.buildPhysReg(tt->i32(), 10, "a0", gpr32));
        ib.MOV(b, ob.buildPhysReg(tt->i32(), 11, "a1", gpr32));
        MirRegister *c = ob.buildVReg(tt->i32(), "c");
        ib.CMP_ULT(c, a, b);
        ib.BR_COND(c, ob.buildRef(trueBlk), ob.buildRef(falseBlk));

        MirInstructionBuilder ibF(ctx, falseBlk, InsertionType::Append);
        ibF.RET();
        MirInstructionBuilder ibT(ctx, trueBlk, InsertionType::Append);
        ibT.RET();

        ASSERT_TRUE(target.getInstructionSelector()->selectFunction(ctx, fn));

        size_t addi32Count = 0;
        bool hasBltu = false;
        for (MirInstruction *inst : entry->getInstructions())
        {
            if (inst->getTargetDesc() && inst->getTargetDesc()->getName())
            {
                std::string_view n(inst->getTargetDesc()->getName());
                if (n == "ADDI32ri")
                    ++addi32Count;
                if (n == "BLTU")
                    hasBltu = true;
            }
        }
        EXPECT_GE(addi32Count, 2u);
        EXPECT_TRUE(hasBltu);
    }
}
