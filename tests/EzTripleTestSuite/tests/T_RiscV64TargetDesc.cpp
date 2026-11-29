#include "EzTripleTestSuite.h"
#include "RiscV64TargetDesc.h"
#include "Descriptors/RiscV64ElfBinaryDesc.h"
#include "Descriptors/TargetRelocationResolver.h"
#include "GenericCodeEmitter.h"
#include "Operand/MirRegisterBank.h"
#include "Operand/MirRegisterClass.h"
#include "Operand/MirOperandBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "Function/CallingConvDesc.h"
#include "CodeSection.h"
#include "Legalizer/LegalityQuery.h"
#include "riscv64TargetInstructionTable.h"
#include "riscv64LegalizerRules.h"

using namespace EzTargets::RiscV64;

// Verifies basic descriptor metadata, stack slot size, PC register id, and GPR class.
TEST_F(EzTripleTestSuite, TestRiscV64TargetDescInitialization)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    EXPECT_STREQ(target.getName(), "riscv64");
    EXPECT_EQ(target.getStackSlotSize(), 8u);

    // Displacement type is i64
    EXPECT_EQ(target.getMemOperandDisplacementType(), getBuilderCtx()->getTypeTable()->i64());

    // PC instruction pointer register
    MirRegisterRef pc = target.getInstructionPtrReg();
    EXPECT_EQ(pc.getId(), 32u);

    // GPR class
    MirRegisterClass *gpr = target.getGprClass();
    ASSERT_NE(gpr, nullptr);
    EXPECT_STREQ(gpr->getName(), "GPR64");
}

// Verifies the GPR, FPR, and VR banks expose their classes, register counts, and lookups.
TEST_F(EzTripleTestSuite, TestRiscV64RegisterBanksAndClasses)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    auto banks = target.getAvailableRegisterBanks();
    ASSERT_EQ(banks.size(), 3u);

    // GPR Bank
    MirRegisterBank *gprBank = banks[0];
    ASSERT_NE(gprBank, nullptr);
    EXPECT_STREQ(gprBank->getName(), "GPR");

    MirRegisterClass *gpr64 = gprBank->getClass("GPR64");
    MirRegisterClass *gpr32 = gprBank->getClass("GPR32");
    ASSERT_NE(gpr64, nullptr);
    ASSERT_NE(gpr32, nullptr);

    EXPECT_EQ(gpr64->getRegs().size(), 32u);
    EXPECT_EQ(gpr32->getRegs().size(), 32u);

    // Verify key ABI registers by lookup
    EXPECT_NE(gpr64->getReg("zero"), nullptr);
    EXPECT_NE(gpr64->getReg("ra"), nullptr);
    EXPECT_NE(gpr64->getReg("sp"), nullptr);
    EXPECT_NE(gpr64->getReg("s0"), nullptr);
    EXPECT_NE(gpr64->getReg("a0"), nullptr);

    // FPR Bank
    MirRegisterBank *fprBank = banks[1];
    ASSERT_NE(fprBank, nullptr);
    EXPECT_STREQ(fprBank->getName(), "FPR");

    MirRegisterClass *fpr64 = fprBank->getClass("FPR64");
    MirRegisterClass *fpr32 = fprBank->getClass("FPR32");
    ASSERT_NE(fpr64, nullptr);
    ASSERT_NE(fpr32, nullptr);

    EXPECT_EQ(fpr64->getRegs().size(), 32u);
    EXPECT_EQ(fpr32->getRegs().size(), 32u);
    EXPECT_NE(fpr64->getReg("ft0"), nullptr);
    EXPECT_NE(fpr64->getReg("fa0"), nullptr);

    // VR Bank
    MirRegisterBank *vrBank = banks[2];
    ASSERT_NE(vrBank, nullptr);
    EXPECT_STREQ(vrBank->getName(), "VR");

    MirRegisterClass *vr128 = vrBank->getClass("VR128");
    ASSERT_NE(vr128, nullptr);
    EXPECT_EQ(vr128->getRegs().size(), 32u);
    EXPECT_NE(vr128->getReg("v0"), nullptr);
    EXPECT_NE(vr128->getReg("v1"), nullptr);
    EXPECT_NE(vr128->getReg("v31"), nullptr);

    // Verify TargetDesc accessor for VR128
    EXPECT_EQ(target.getVr128Class(), vr128);
}

// Verifies calling convention descriptor properties and callee-saved registers.
TEST_F(EzTripleTestSuite, TestRiscV64CallingConvention)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    CallingConvDesc *cc = target.getDefaultCallingConv();
    ASSERT_NE(cc, nullptr);
    EXPECT_STREQ(cc->getName(), "LP64D");
    EXPECT_EQ(cc->getStackAlignment(), 16u);
    EXPECT_TRUE(cc->doesStackGrowsDownwards());

    // Callee-saved registers
    auto &calleeSaved = cc->getCalleeSavedRegs(target.getGprClass());
    EXPECT_GE(calleeSaved.size(), 12u);
    bool hasS0 = false;
    for (const auto &reg : calleeSaved)
    {
        if (reg.getId() == 8u)
        {
            hasS0 = true;
            break;
        }
    }
    EXPECT_TRUE(hasS0);
}

// Verifies ELF binary descriptor initialization and object format.
TEST_F(EzTripleTestSuite, TestRiscV64ElfBinaryDescriptor)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    TargetBinaryDesc *elf = target.getElfBinaryDesc();
    ASSERT_NE(elf, nullptr);
    EXPECT_STREQ(elf->getName(), "riscv64-elf");
    EXPECT_TRUE(elf->isLittleEndian());
    EXPECT_NE(elf->getSection(SectionType::Text), nullptr);
    EXPECT_NE(elf->getSection(SectionType::Data), nullptr);
    EXPECT_NE(elf->getSection(SectionType::ReadOnly), nullptr);
    EXPECT_NE(elf->getSection(SectionType::NonInitialized), nullptr);
}

// Verifies that code emitter, instruction selector, frame lowerer, and register allocator subsystems exist.
TEST_F(EzTripleTestSuite, TestRiscV64TargetSubsystems)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    EXPECT_NE(target.getLegalizer(), nullptr);
    EXPECT_NE(target.getLegalizerInfo(), nullptr);
    EXPECT_NE(target.getInstructionSelector(), nullptr);
    EXPECT_NE(target.getRegisterAllocator(), nullptr);
    EXPECT_NE(target.getFrameLowerer(), nullptr);

    // Target instruction retrieval
    auto *descADD64rr = riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADD64rr);
    ASSERT_NE(descADD64rr, nullptr);
    EXPECT_STREQ(descADD64rr->getName(), "ADD64rr");

    auto *descRET = riscv64TargetInst::getTargetDesc(riscv64TargetInst::RET);
    ASSERT_NE(descRET, nullptr);
    EXPECT_STREQ(descRET->getName(), "RET");
}

// Verifies Bitmanip extension descriptors (default disabled + toggle) and VR256 16 even registers.
TEST_F(EzTripleTestSuite, TestRiscV64BitmanipExtensionsAndVR256)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    for (const char *ext : { "zba", "zbb", "zbc", "zbs" })
    {
        EXPECT_TRUE(target.isExtensionSupported(ext)) << ext;
        EXPECT_FALSE(target.hasExtension(ext)) << ext;
    }

    EXPECT_TRUE(target.setExtension("zba", true));
    EXPECT_TRUE(target.hasExtension("zba"));
    EXPECT_TRUE(target.applyFeatures(std::vector<std::string>{ "+zbb", "+zbc", "+zbs", "-zba" }));
    EXPECT_FALSE(target.hasExtension("zba"));
    EXPECT_TRUE(target.hasExtension("zbb"));
    EXPECT_TRUE(target.hasExtension("zbc"));
    EXPECT_TRUE(target.hasExtension("zbs"));

    auto banks = target.getAvailableRegisterBanks();
    ASSERT_EQ(banks.size(), 3u);
    MirRegisterBank *vrBank = banks[2];
    ASSERT_NE(vrBank, nullptr);

    MirRegisterClass *vr256 = vrBank->getClass("VR256");
    ASSERT_NE(vr256, nullptr);
    EXPECT_EQ(vr256->getRegs().size(), 16u);
    for (uint32_t i = 0; i < 32; ++i)
    {
        std::string name = "v" + std::to_string(i);
        if ((i % 2) == 0)
        {
            auto *reg = vr256->getReg(name);
            ASSERT_NE(reg, nullptr) << name;
            EXPECT_EQ(reg->m_hwEncoding, i);
        }
        else
        {
            EXPECT_EQ(vr256->getReg(name), nullptr) << name;
        }
    }
}

// Verifies 256-bit vector legalizer queries (LMUL=m2) for arithmetic, shuffle, and memory ops.
TEST_F(EzTripleTestSuite, TestRiscV64Vector256LegalizerQueries)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    auto *legalizerInfo = target.getLegalizerInfo();
    ASSERT_NE(legalizerInfo, nullptr);

    auto *tt = getBuilderCtx()->getTypeTable();
    constexpr uint8_t ptrCompactId = 3;

    auto checkBinary = [&](MirInstructionOpCode op, MirType *ty)
    {
        LegalityQuery q{};
        q.m_opcode = op;
        q.m_operandCount = 3;
        q.m_compactIds[0] = ty->getCompactId();
        q.m_compactIds[1] = ty->getCompactId();
        q.m_compactIds[2] = ty->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(q).isLegal()) << ty->getName();
    };

    for (MirType *vec256 : { tt->v32i8(), tt->v16i16(), tt->v8i32(), tt->v4i64(), tt->v8f32(), tt->v4f64() })
    {
        checkBinary(MirInstructionOpCode::VADD, vec256);
        checkBinary(MirInstructionOpCode::VSUB, vec256);
        checkBinary(MirInstructionOpCode::VANDN, vec256);

        LegalityQuery qUnary{};
        qUnary.m_opcode = MirInstructionOpCode::VNEG;
        qUnary.m_operandCount = 2;
        qUnary.m_compactIds[0] = vec256->getCompactId();
        qUnary.m_compactIds[1] = vec256->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(qUnary).isLegal()) << vec256->getName();

        LegalityQuery qVnot{};
        qVnot.m_opcode = MirInstructionOpCode::VNOT;
        qVnot.m_operandCount = 2;
        qVnot.m_compactIds[0] = vec256->getCompactId();
        qVnot.m_compactIds[1] = vec256->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(qVnot).isLegal()) << vec256->getName();

        LegalityQuery qBcast{};
        qBcast.m_opcode = MirInstructionOpCode::VBROADCAST;
        qBcast.m_operandCount = 2;
        qBcast.m_compactIds[0] = vec256->getCompactId();
        qBcast.m_compactIds[1] = tt->i32()->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(qBcast).isLegal()) << vec256->getName();

        LegalityQuery qExtract{};
        qExtract.m_opcode = MirInstructionOpCode::VEXTRACT;
        qExtract.m_operandCount = 3;
        qExtract.m_compactIds[0] = tt->i32()->getCompactId();
        qExtract.m_compactIds[1] = vec256->getCompactId();
        qExtract.m_compactIds[2] = tt->i64()->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(qExtract).isLegal()) << vec256->getName();

        LegalityQuery qInsert{};
        qInsert.m_opcode = MirInstructionOpCode::VINSERT;
        qInsert.m_operandCount = 4;
        qInsert.m_compactIds[0] = vec256->getCompactId();
        qInsert.m_compactIds[1] = vec256->getCompactId();
        qInsert.m_compactIds[2] = tt->i32()->getCompactId();
        qInsert.m_compactIds[3] = tt->i64()->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(qInsert).isLegal()) << vec256->getName();

        LegalityQuery qShuffle{};
        qShuffle.m_opcode = MirInstructionOpCode::VSHUFFLE;
        qShuffle.m_operandCount = 4;
        qShuffle.m_compactIds[0] = vec256->getCompactId();
        qShuffle.m_compactIds[1] = vec256->getCompactId();
        qShuffle.m_compactIds[2] = vec256->getCompactId();
        qShuffle.m_compactIds[3] = tt->i64()->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(qShuffle).isLegal()) << vec256->getName();

        LegalityQuery qLoad{};
        qLoad.m_opcode = MirInstructionOpCode::VLOAD;
        qLoad.m_operandCount = 2;
        qLoad.m_compactIds[0] = vec256->getCompactId();
        qLoad.m_compactIds[1] = ptrCompactId;
        EXPECT_TRUE(legalizerInfo->query(qLoad).isLegal()) << vec256->getName();

        LegalityQuery qStore{};
        qStore.m_opcode = MirInstructionOpCode::VSTORE;
        qStore.m_operandCount = 2;
        qStore.m_compactIds[0] = ptrCompactId;
        qStore.m_compactIds[1] = vec256->getCompactId();
        EXPECT_TRUE(legalizerInfo->query(qStore).isLegal()) << vec256->getName();
    }
}

// Verifies RISC-V ELF .text uses 4-byte alignment and 0x00 padding (never x86 0x90 padding).
TEST_F(EzTripleTestSuite, TestRiscV64ElfTextAlignmentAndPadByte)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    auto *binDesc = target.getElfBinaryDesc();
    ASSERT_NE(binDesc, nullptr);
    EXPECT_EQ(binDesc->getFunctionAlignment(), 4u);

    auto *textSec = binDesc->getSection(SectionType::Text);
    ASSERT_NE(textSec, nullptr);
    EXPECT_EQ(textSec->getAlignment(), 4u);
    EXPECT_EQ(textSec->getPadByte(), 0x00u);
}

// Verifies RISC-V register allocator permanently reserves x0 (zero), x3 (gp), and x4 (tp).
TEST_F(EzTripleTestSuite, TestRiscV64ReservedRegistersZeroGpTp)
{
    RiscV64TargetDesc target(getBuilderCtx());
    target.initialize();

    auto *ra = target.getRegisterAllocator();
    ASSERT_NE(ra, nullptr);

    std::pmr::unordered_set<MirRegisterRef> reserved(std::pmr::get_default_resource());
    ra->collectTargetReservedRegs(&target, reserved);

    auto banks = target.getAvailableRegisterBanks();
    ASSERT_FALSE(banks.empty());
    MirRegisterBank *gprBank = banks[0];
    ASSERT_NE(gprBank, nullptr);

    for (const char *clsName : { "GPR64", "GPR32" })
    {
        MirRegisterClass *cls = gprBank->getClass(clsName);
        ASSERT_NE(cls, nullptr) << clsName;
        EXPECT_TRUE(reserved.contains(MirRegisterRef::preg(cls->getReg("zero")))) << clsName;
        EXPECT_TRUE(reserved.contains(MirRegisterRef::preg(cls->getReg("gp")))) << clsName;
        EXPECT_TRUE(reserved.contains(MirRegisterRef::preg(cls->getReg("tp")))) << clsName;
        EXPECT_FALSE(reserved.contains(MirRegisterRef::preg(cls->getReg("t0")))) << clsName;
    }
}
