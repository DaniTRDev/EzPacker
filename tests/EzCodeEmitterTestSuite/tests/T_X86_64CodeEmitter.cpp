#include "EzCodeEmitterTestSuite.h"
#include "Helpers.h"
#include "X86_64CodeEmitter.h"
#include "Encoding/X86_64EncodingDesc.h"
#include "X86_64TargetDesc.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirRegisterBank.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "AbiLowerer/MirAbiLowererPass.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "InstructionSelector/MirInstructionSelectorPass.h"
#include "MirPasses/MirPassManager.h"
#include "x86_64EncodingTable.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

using namespace EzCodeEmitter;
using namespace EzTargets::X86_64;

// Emits MOV/ADD/RET through the x86-64 emitter and verifies the exact sequence of machine bytes.
TEST_F(EzCodeEmitterTestSuite, TestFullEmitterIntegration)
{
    std::pmr::unordered_map<SectionType, CodeSection *> sections(getAllocator());
    Helpers::ObjectFormat::CreateElfSections(sections, getAllocator());

    CodeEmitterContext context(getDiagCollector(), sections, getAllocator());

    X86_64CodeEmitter emitter;
    emitter.setEncodingResolver([](const MirTargetInstructionDesc *desc) -> const EncodingDesc *
                                { return findEncodingDesc(desc->getName()); });
    emitter.beginFunction(&context, "main");

    MirOperandBuilder opBuilder(getBuilderCtx());
    auto *i64 = getTypeTable()->i64();

    // vreg0 (RAX)
    MirRegister *vreg0 = opBuilder.buildVReg(i64);
    // Force vreg0 to physical ID 0 (RAX)
    vreg0->setRef(MirRegisterRef(0, /*isVirtual=*/false));

    // 1. MOV64ri: RAX = 42
    MirTargetInstructionDesc descMOV64ri("MOV64ri", 100);
    MirInteger *imm42 = opBuilder.buildInt(i64, FlexInt(42, 64));
    MirOperand *opsMov[] = { vreg0, imm42 };
    emitter.emitInst(&descMOV64ri, opsMov);

    // 2. ADD64ri: RAX = RAX + 10
    MirTargetInstructionDesc descADD64ri("ADD64ri", 101);
    MirInteger *imm10 = opBuilder.buildInt(i64, FlexInt(10, 64));
    MirOperand *opsAdd[] = { vreg0, vreg0, imm10 };
    emitter.emitInst(&descADD64ri, opsAdd);

    // 3. RET
    MirTargetInstructionDesc descRET("RET", 102);
    emitter.emitInst(&descRET, {});

    emitter.endFunction(&context);

    CodeSection *textSec = sections[SectionType::Text];
    textSec->finalize();

    std::span<const uint8_t> code = textSec->getData();
    // MOV RAX, 42: 48 C7 C0 2A 00 00 00 (7 bytes)
    // ADD RAX, 10: 48 83 C0 0A (4 bytes)
    // RET: C3 (1 byte)
    // Total = 12 bytes
    ASSERT_EQ(code.size(), 12u);

    // Check MOV
    EXPECT_EQ(code[0], 0x48);
    EXPECT_EQ(code[1], 0xC7);
    EXPECT_EQ(code[2], 0xC0);
    EXPECT_EQ(code[3], 42);

    // Check ADD
    EXPECT_EQ(code[7], 0x48);
    EXPECT_EQ(code[8], 0x83);
    EXPECT_EQ(code[9], 0xC0);
    EXPECT_EQ(code[10], 10);

    // Check RET
    EXPECT_EQ(code[11], 0xC3);
}

// WEI-03: an instruction the encoding table cannot resolve must throw instead of vanishing.
TEST_F(EzCodeEmitterTestSuite, TestEmitterRejectsUnknownEncoding)
{
    std::pmr::unordered_map<SectionType, CodeSection *> sections(getAllocator());
    Helpers::ObjectFormat::CreateElfSections(sections, getAllocator());

    CodeEmitterContext context(getDiagCollector(), sections, getAllocator());

    X86_64CodeEmitter emitter;
    emitter.setEncodingResolver([](const MirTargetInstructionDesc *desc) -> const EncodingDesc *
                                { return findEncodingDesc(desc->getName()); });
    emitter.beginFunction(&context, "bad");

    MirTargetInstructionDesc unknown("NOT_A_REAL_INSTRUCTION", 999);
    EXPECT_THROW(emitter.emitInst(&unknown, {}), std::runtime_error);
}

// Verifies XOR32zero/XOR64zero emit compact 32-bit xorl for low regs, high regs (REX.RB),
// and narrow i8/i16 operands (never emitting byte 0x30 or 16-bit 0x66 prefix).
TEST_F(EzCodeEmitterTestSuite, TestXorZeroEncodingLowHighAndNarrowTypes)
{
    std::pmr::unordered_map<SectionType, CodeSection *> sections(getAllocator());
    Helpers::ObjectFormat::CreateElfSections(sections, getAllocator());

    CodeEmitterContext context(getDiagCollector(), sections, getAllocator());

    X86_64CodeEmitter emitter;
    emitter.setEncodingResolver([](const MirTargetInstructionDesc *desc) -> const EncodingDesc *
                                { return findEncodingDesc(desc->getName()); });
    emitter.beginFunction(&context, "xor_zero_enc");

    MirOperandBuilder ob(getBuilderCtx());
    auto *i8 = getTypeTable()->i8();
    auto *i16 = getTypeTable()->i16();
    auto *i32 = getTypeTable()->i32();
    auto *i64 = getTypeTable()->i64();

    MirRegister *eax = ob.buildVReg(i32);
    eax->setRef(MirRegisterRef(0, /*isVirtual=*/false));

    MirRegister *r8d = ob.buildVReg(i32);
    r8d->setRef(MirRegisterRef(8, /*isVirtual=*/false));

    MirRegister *rax = ob.buildVReg(i64);
    rax->setRef(MirRegisterRef(0, /*isVirtual=*/false));

    MirRegister *r11 = ob.buildVReg(i64);
    r11->setRef(MirRegisterRef(11, /*isVirtual=*/false));

    MirRegister *sil = ob.buildVReg(i8);
    sil->setRef(MirRegisterRef(6, /*isVirtual=*/false));

    MirRegister *dx = ob.buildVReg(i16);
    dx->setRef(MirRegisterRef(2, /*isVirtual=*/false));

    MirTargetInstructionDesc descXor32("XOR32zero", 37);
    MirTargetInstructionDesc descXor64("XOR64zero", 38);

    MirOperand *opEax[] = { eax };
    MirOperand *opR8d[] = { r8d };
    MirOperand *opRax[] = { rax };
    MirOperand *opR11[] = { r11 };
    MirOperand *opSil[] = { sil };
    MirOperand *opDx[] = { dx };

    emitter.emitInst(&descXor32, opEax); // 31 c0
    emitter.emitInst(&descXor32, opR8d); // 45 31 c0
    emitter.emitInst(&descXor64, opRax); // 31 c0
    emitter.emitInst(&descXor64, opR11); // 45 31 db
    emitter.emitInst(&descXor32, opSil); // 31 f6 (NOT 40 30 f6)
    emitter.emitInst(&descXor32, opDx);  // 31 d2 (NOT 66 31 d2)

    emitter.endFunction(&context);

    CodeSection *textSec = sections[SectionType::Text];
    textSec->finalize();
    std::span<const uint8_t> code = textSec->getData();

    const std::vector<uint8_t> expected = {
        0x31, 0xC0,       // xorl %eax, %eax
        0x45, 0x31, 0xC0, // xorl %r8d, %r8d
        0x31, 0xC0,       // xorl %eax, %eax (zero-extends %rax)
        0x45, 0x31, 0xDB, // xorl %r11d, %r11d
        0x31, 0xF6,       // xorl %esi, %esi (for i8 operand)
        0x31, 0xD2        // xorl %edx, %edx (for i16 operand)
    };
    ASSERT_EQ(code.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_EQ(code[i], expected[i]) << "Mismatch at byte " << i;
    }
}

// Verifies x86-64 compare-and-branch fusion and fallthrough jump elision (both non-inverted and inverted).
TEST_F(EzCodeEmitterTestSuite, TestCompareBranchFusionAndFallthroughElision)
{
    auto *ctx = getBuilderCtx();
    auto *tt = getTypeTable();
    X86_64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getSysVCallingConv());

    auto *gpr32 = target.getAvailableRegisterBanks()[0]->getClass("GPR32");
    ASSERT_NE(gpr32, nullptr);

    // Case 1: falseBlock is next block -> CMP32rr + JL (no SETL, no XOR32zero, no TEST32rr, no JMP)
    {
        MirOperandBuilder ob(ctx);
        MirFunctionBuilder fb(ctx);
        MirFunction *fn = fb.build(tt->_void(), {}, "cmp_br_false_next");
        MirBlock *entry = fn->getEntryPoint();
        MirBlockBuilder bb(ctx, fn);
        MirBlock *falseBlk = bb.build(nullptr, "false_next");
        MirBlock *trueBlk = bb.build(nullptr, "true_far");

        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        MirRegister *a = ob.buildVReg(tt->i32(), "a");
        MirRegister *b = ob.buildVReg(tt->i32(), "b");
        ib.MOV(a, ob.buildPhysReg(tt->i32(), 7, "edi", gpr32));
        ib.MOV(b, ob.buildPhysReg(tt->i32(), 6, "esi", gpr32));
        MirRegister *cond = ob.buildVReg(tt->i32(), "c");
        ib.CMP_SLT(cond, a, b);
        ib.BR_COND(cond, ob.buildRef(trueBlk), ob.buildRef(falseBlk));

        MirInstructionBuilder ibF(ctx, falseBlk, InsertionType::Append);
        ibF.RET();

        MirInstructionBuilder ibT(ctx, trueBlk, InsertionType::Append);
        ibT.RET();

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

        EXPECT_TRUE(has("CMP32rr"));
        EXPECT_TRUE(has("JL"));
        EXPECT_FALSE(has("SETL"));
        EXPECT_FALSE(has("TEST32rr"));
        EXPECT_FALSE(has("JMP"));
    }

    // Case 2: trueBlock is next block -> CMP32rr + JGE (inverted, no JMP)
    {
        MirOperandBuilder ob(ctx);
        MirFunctionBuilder fb(ctx);
        MirFunction *fn = fb.build(tt->_void(), {}, "cmp_br_true_next");
        MirBlock *entry = fn->getEntryPoint();
        MirBlockBuilder bb(ctx, fn);
        MirBlock *trueBlk = bb.build(nullptr, "true_next");
        MirBlock *falseBlk = bb.build(nullptr, "false_far");

        MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
        MirRegister *a = ob.buildVReg(tt->i32(), "a");
        MirRegister *b = ob.buildVReg(tt->i32(), "b");
        ib.MOV(a, ob.buildPhysReg(tt->i32(), 7, "edi", gpr32));
        ib.MOV(b, ob.buildPhysReg(tt->i32(), 6, "esi", gpr32));
        MirRegister *cond = ob.buildVReg(tt->i32(), "c");
        ib.CMP_SLT(cond, a, b);
        ib.BR_COND(cond, ob.buildRef(trueBlk), ob.buildRef(falseBlk));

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

        EXPECT_TRUE(has("CMP32rr"));
        EXPECT_TRUE(has("JGE"));
        EXPECT_FALSE(has("JL"));
        EXPECT_FALSE(has("SETL"));
        EXPECT_FALSE(has("JMP"));
    }
}

// Verifies X86_64CodeEmitter emits 2-byte rel8 short branches for intra-function JMP/Jcc
// and records post-relaxation offsets for subsequent CALL relocations and block labels.
TEST_F(EzCodeEmitterTestSuite, TestBranchRelaxerShortAndRelocOffsets)
{
    std::pmr::unordered_map<SectionType, CodeSection *> sections(getAllocator());
    Helpers::ObjectFormat::CreateElfSections(sections, getAllocator());
    CodeEmitterContext context(getDiagCollector(), sections, getAllocator());

    X86_64CodeEmitter emitter;
    emitter.setEncodingResolver([](const MirTargetInstructionDesc *desc) -> const EncodingDesc *
                                { return findEncodingDesc(desc->getName()); });

    MirBuilderContext *ctx = getBuilderCtx();
    X86_64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getSysVCallingConv());
    MirOperandBuilder ob(ctx);
    MirFunctionBuilder fb(ctx);
    MirFunction *fn = fb.build(getTypeTable()->_void(), {}, "relax_fn");
    MirFunction *callee = fb.build(getTypeTable()->_void(), {}, "ext_callee");
    MirBlockBuilder bb(ctx, fn);
    MirBlock *targetBlk = bb.build(nullptr, "target_blk");

    MirReference *blkRef = ob.buildRef(targetBlk);
    MirReference *calleeRef = ob.buildRef(callee);

    MirTargetInstructionDesc descJE("JE", 1);
    MirTargetInstructionDesc descJMP("JMP", 2);
    MirTargetInstructionDesc descCALL("CALL", 3);
    MirTargetInstructionDesc descRET("RET", 4);

    emitter.beginFunction(&context, fn);
    MirOperand *jeOps[] = { blkRef };
    emitter.emitInst(&descJE, jeOps);   // 2 bytes: 74 <disp8>
    MirOperand *jmpOps[] = { blkRef };
    emitter.emitInst(&descJMP, jmpOps); // 2 bytes: EB <disp8>
    emitter.bindLabel(targetBlk->getId());
    MirOperand *callOps[] = { calleeRef };
    emitter.emitInst(&descCALL, callOps); // 5 bytes: E8 00 00 00 00 at offset 4
    emitter.emitInst(&descRET, {});       // 1 byte: C3 at offset 9
    emitter.endFunction(&context, fn);

    CodeSection *textSec = sections[SectionType::Text];
    textSec->finalize();

    std::span<const uint8_t> code = textSec->getData();
    ASSERT_EQ(code.size(), 10u);
    EXPECT_EQ(code[0], 0x74); // JE rel8
    EXPECT_EQ(code[1], 0x02); // skips 2-byte JMP
    EXPECT_EQ(code[2], 0xEB); // JMP rel8
    EXPECT_EQ(code[3], 0x00); // target immediately follows
    EXPECT_EQ(code[4], 0xE8); // CALL rel32
    EXPECT_EQ(code[9], 0xC3); // RET

    // Verify CALL relocation was recorded at exact post-relaxation offset 4 (not pre-relaxation 11).
    const auto &relocMap = context.getRelocations();
    auto it = relocMap.find(textSec);
    ASSERT_NE(it, relocMap.end());
    ASSERT_EQ(it->second.size(), 1u);
    EXPECT_EQ(it->second[0]->m_relocType, TargetCodeRelocationType::BranchRel32);
    EXPECT_EQ(it->second[0]->m_address, 4u);
}

// Verifies x86-64 immediate folding (XOR/CMP with single-use MOV -> XOR32ri/CMP32ri)
// and single-use LOAD + ZEXT folding (-> MOVZX32_16m).
TEST_F(EzCodeEmitterTestSuite, TestX86ImmFoldAndLoadZextFold)
{
    auto *ctx = getBuilderCtx();
    auto *tt = getTypeTable();
    X86_64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getSysVCallingConv());

    auto *gpr32 = target.getAvailableRegisterBanks()[0]->getClass("GPR32");
    auto *gpr64 = target.getAvailableRegisterBanks()[0]->getClass("GPR64");
    ASSERT_NE(gpr32, nullptr);
    ASSERT_NE(gpr64, nullptr);

    MirOperandBuilder ob(ctx);
    MirFunctionBuilder fb(ctx);
    MirFunction *fn = fb.build(tt->i32(), {}, "x86_fold_test");
    MirBlock *entry = fn->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirType *ptrI16 = tt->getPtr(tt->i16());
    MirRegister *ptr = ob.buildVReg(ptrI16, "ptr");
    ib.MOV(ptr, ob.buildPhysReg(ptrI16, 7, "rdi", gpr64));
    MirRegister *ld = ob.buildVReg(tt->i16(), "ld");
    ib.LOAD(ld, ptr);
    MirRegister *zext = ob.buildVReg(tt->i32(), "zext");
    ib.ZEXT(zext, ld);
    MirRegister *cneg1 = ob.buildVReg(tt->i32(), "cneg1");
    ib.MOV(cneg1, ob.buildInt(tt->i32(), FlexInt(static_cast<int64_t>(-1), 32)));
    MirRegister *xored = ob.buildVReg(tt->i32(), "xored");
    ib.XOR(xored, zext, cneg1);
    ib.MOV(ob.buildPhysReg(tt->i32(), 0, "eax", gpr32), xored);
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

    EXPECT_TRUE(has("MOVZX32_16m"));
    EXPECT_FALSE(has("LOAD16"));
    EXPECT_FALSE(has("MOVZX32_16"));
    EXPECT_TRUE(has("XOR32ri"));
    EXPECT_FALSE(has("XOR32rr"));
    EXPECT_FALSE(has("MOV32ri"));
}

// Verifies x86-64 selectCMP with an out-of-range imm64 on LHS (e.g. 0x100000000 < vreg)
// swaps and materializes the imm64 cleanly instead of emitting unencodable CMP64rr(imm, reg).
TEST_F(EzCodeEmitterTestSuite, TestX86SelectCmpImm64OnLhs)
{
    auto *ctx = getBuilderCtx();
    auto *tt = getTypeTable();
    X86_64TargetDesc target(ctx);
    target.initialize();
    ctx->setDefaultCallingConvention(target.getSysVCallingConv());

    auto *gpr64 = target.getAvailableRegisterBanks()[0]->getClass("GPR64");
    auto *gpr32 = target.getAvailableRegisterBanks()[0]->getClass("GPR32");
    ASSERT_NE(gpr64, nullptr);
    ASSERT_NE(gpr32, nullptr);

    MirOperandBuilder ob(ctx);
    MirFunctionBuilder fb(ctx);
    MirFunction *fn = fb.build(tt->i32(), {}, "x86_cmp_imm64_lhs");
    MirBlock *entry = fn->getEntryPoint();

    MirInstructionBuilder ib(ctx, entry, InsertionType::Append);
    MirRegister *x = ob.buildVReg(tt->i64(), "x");
    ib.MOV(x, ob.buildPhysReg(tt->i64(), 7, "rdi", gpr64));
    MirRegister *dst = ob.buildVReg(tt->i32(), "dst");
    ib.CMP_SLT(dst, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(0x100000000LL), 64)), x);
    ib.MOV(ob.buildPhysReg(tt->i32(), 0, "eax", gpr32), dst);
    ib.RET();

    ASSERT_TRUE(target.getInstructionSelector()->selectFunction(ctx, fn));

    bool hasMov64ri = false;
    bool hasCmp64rr = false;
    bool hasSetg = false;
    for (MirInstruction *inst : entry->getInstructions())
    {
        if (inst->getTargetDesc() && inst->getTargetDesc()->getName())
        {
            std::string_view n(inst->getTargetDesc()->getName());
            if (n == "MOV64ri")
                hasMov64ri = true;
            if (n == "CMP64rr")
            {
                hasCmp64rr = true;
                ASSERT_GE(inst->getOperandCount(), 2u);
                EXPECT_EQ(inst->getOperand(0)->getType(), MirOperandType::Register);
                EXPECT_EQ(inst->getOperand(1)->getType(), MirOperandType::Register);
            }
            if (n == "SETG")
                hasSetg = true;
        }
    }
    EXPECT_TRUE(hasMov64ri);
    EXPECT_TRUE(hasCmp64rr);
    EXPECT_TRUE(hasSetg);
}
