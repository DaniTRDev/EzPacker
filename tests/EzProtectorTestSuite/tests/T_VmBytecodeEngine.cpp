#include "EzProtectorTestSuite.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Pipeline/ProtectionPassRegistry.h"
#include "Pipeline/ProtectionPipeline.h"
#include "Type/MirTypeTable.h"
#include "Virtualizer/VmBytecodeEngine.h"
#include "Virtualizer/VmOpcodeTable.h"
#include <array>
#include <memory_resource>

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, ObfuscatedMirCompilesToPolymorphicVmAndExecutesBitExact)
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
    MirFunction *fn = fnBuilder.build(i64, { a, b }, "vm_kernel", MirLinkage::External);
    ASSERT_NE(fn, nullptr);
    MirBlock *entry = fn->getBlocks().front();
    ASSERT_NE(entry, nullptr);

    // Computes: ((a + b) ^ (a - b)) + 0x1234
    MirInstructionBuilder instBuilder(&mirCtx, entry, InsertionType::Append);
    MirRegister *sum = opBuilder.buildVReg(i64, "sum");
    MirRegister *diff = opBuilder.buildVReg(i64, "diff");
    MirRegister *xored = opBuilder.buildVReg(i64, "xored");
    MirRegister *c = opBuilder.buildVReg(i64, "c");
    MirRegister *out = opBuilder.buildVReg(i64, "out");

    instBuilder.build(MirInstructionOpCode::ADD, nullptr, { sum, a, b });
    instBuilder.build(MirInstructionOpCode::SUB, nullptr, { diff, a, b });
    instBuilder.build(MirInstructionOpCode::XOR, nullptr, { xored, sum, diff });
    instBuilder.build(MirInstructionOpCode::MOV, nullptr, { c, opBuilder.buildInt(i64, FlexInt(int64_t{ 0x1234 }, 64)) });
    instBuilder.build(MirInstructionOpCode::ADD, nullptr, { out, xored, c });
    instBuilder.build(MirInstructionOpCode::RET, nullptr, { out });

    // Apply MBA + ConstantEncryption before VM compilation.
    ProtectionPolicy policy = ProtectionPolicy::fromPreset(ProtectionLevel::Balanced, 0xDEADBEEFULL);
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

    // Compile obfuscated MIR into polymorphic VM bytecode.
    DeterministicRng vmRng(0xBADC0FFEEULL);
    const VmOpcodeTable table = VmOpcodeTable::generate(vmRng, true);
    auto modOpt = VmBytecodeCompiler::compile(*fn, table, err);
    ASSERT_TRUE(modOpt.has_value()) << err;

    const std::array<std::pair<uint64_t, uint64_t>, 4> vectors{
        { { 0ULL, 0ULL }, { 10ULL, 3ULL }, { 0x12345678ULL, 0x9ABCDEF0ULL }, { ~0ULL, 42ULL } }
    };
    for (const auto &[va, vb] : vectors)
    {
        const uint64_t expected = ((va + vb) ^ (va - vb)) + 0x1234ULL;
        const std::array<uint64_t, 2> args{ va, vb };
        uint64_t actual = 0;
        ASSERT_TRUE(VmInterpreter::execute(*modOpt, table, args, actual, err)) << err;
        EXPECT_EQ(actual, expected);
    }

    // Tamper detection: flip 1 byte in encryptedBytecode.
    VmBytecodeModule tampered = *modOpt;
    ASSERT_FALSE(tampered.encryptedBytecode.empty());
    tampered.encryptedBytecode[0] ^= 0x01U;
    uint64_t dummy = 0;
    const std::array<uint64_t, 2> args{ 1ULL, 2ULL };
    EXPECT_FALSE(VmInterpreter::execute(tampered, table, args, dummy, err));
    EXPECT_NE(err.find("integrity"), std::string::npos);
}
