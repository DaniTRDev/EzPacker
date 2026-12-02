#include "EzProtectorTestSuite.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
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

    // Apply MIR-level MBA + ConstantEncryption + VM-level MBA + OpaquePredicates + DebugInfo.
    ProtectionPolicy policy = ProtectionPolicy::fromPreset(ProtectionLevel::Maximum, 0xDEADBEEFULL);
    policy.obfuscation.mbaDepth = 1;
    policy.enableDebugInfo = true;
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

    ASSERT_EQ(pCtx.getVirtualizedModules().size(), 1U);
    ASSERT_TRUE(pCtx.getVmOpcodeTable().has_value());
    const auto &mod = pCtx.getVirtualizedModules()[0];
    const auto &table = *pCtx.getVmOpcodeTable();

    EXPECT_GT(mod.mbaExpansions, 0U);
    EXPECT_GT(mod.encryptedConstants, 0U);
    EXPECT_GT(mod.opaquePredicates, 0U);
    EXPECT_FALSE(mod.debugMappings.empty());
    EXPECT_FALSE(pCtx.getDebugInfo().getEvents().empty());

    const std::array<std::pair<uint64_t, uint64_t>, 4> vectors{
        { { 0ULL, 0ULL }, { 10ULL, 3ULL }, { 0x12345678ULL, 0x9ABCDEF0ULL }, { ~0ULL, 42ULL } }
    };
    for (const auto &[va, vb] : vectors)
    {
        const uint64_t expected = ((va + vb) ^ (va - vb)) + 0x1234ULL;
        const std::array<uint64_t, 2> args{ va, vb };
        uint64_t actual = 0;
        ASSERT_TRUE(VmInterpreter::execute(mod, table, args, actual, err)) << err;
        EXPECT_EQ(actual, expected);
    }

    // Tamper detection: flip 1 byte in encryptedBytecode.
    VmBytecodeModule tampered = mod;
    ASSERT_FALSE(tampered.encryptedBytecode.empty());
    tampered.encryptedBytecode[0] ^= 0x01U;
    uint64_t dummy = 0;
    const std::array<uint64_t, 2> args{ 1ULL, 2ULL };
    EXPECT_FALSE(VmInterpreter::execute(tampered, table, args, dummy, err));
    EXPECT_NE(err.find("integrity"), std::string::npos);
}

TEST_F(EzProtectorTestSuite, VirtualizerHandlesMultiBlockLoopPhiAndComparisons)
{
    std::pmr::monotonic_buffer_resource arena;
    DiagnosticCollector diags;
    MirTypeTable typeTable(&arena);
    typeTable.initialize(64);
    MirBuilderContext mirCtx(nullptr, &diags, &typeTable, &arena);

    MirType *i64 = typeTable.i64();
    MirType *i1 = typeTable.i1();
    MirOperandBuilder opBuilder(&mirCtx);
    MirRegister *n = opBuilder.buildVReg(i64, "n");

    MirFunctionBuilder fnBuilder(&mirCtx);
    MirFunction *fn = fnBuilder.build(i64, { n }, "sum_loop", MirLinkage::External);
    MirBlock *entry = fn->getBlocks().front();
    MirBlockBuilder blkBuilder(&mirCtx, fn);
    MirBlock *header = blkBuilder.build(nullptr, "header");
    MirBlock *body = blkBuilder.build(nullptr, "body");
    MirBlock *exitBlk = blkBuilder.build(nullptr, "exit");

    header->setPredecessors({ entry, body });

    MirRegister *zero = opBuilder.buildVReg(i64, "zero");
    MirRegister *iPhi = opBuilder.buildVReg(i64, "i");
    MirRegister *accPhi = opBuilder.buildVReg(i64, "acc");
    MirRegister *cond = opBuilder.buildVReg(i1, "cond");
    MirRegister *iNext = opBuilder.buildVReg(i64, "iNext");
    MirRegister *accNext = opBuilder.buildVReg(i64, "accNext");

    {
        MirInstructionBuilder b(&mirCtx, entry, InsertionType::Append);
        b.build(MirInstructionOpCode::MOV, nullptr, { zero, opBuilder.buildInt(i64, FlexInt(int64_t{ 0 }, 64)) });
        b.build(MirInstructionOpCode::JMP, nullptr, { opBuilder.buildRef(header) });
    }
    {
        MirInstructionBuilder b(&mirCtx, header, InsertionType::Append);
        b.build(MirInstructionOpCode::PHI, nullptr, { iPhi, zero, iNext });
        b.build(MirInstructionOpCode::PHI, nullptr, { accPhi, zero, accNext });
        b.build(MirInstructionOpCode::CMP_SLT, nullptr, { cond, iPhi, n });
        b.build(MirInstructionOpCode::BR_COND, nullptr, { cond, opBuilder.buildRef(body), opBuilder.buildRef(exitBlk) });
    }
    {
        MirInstructionBuilder b(&mirCtx, body, InsertionType::Append);
        b.build(MirInstructionOpCode::ADD, nullptr, { accNext, accPhi, iPhi });
        b.build(MirInstructionOpCode::ADD, nullptr, { iNext, iPhi, opBuilder.buildInt(i64, FlexInt(int64_t{ 1 }, 64)) });
        b.build(MirInstructionOpCode::JMP, nullptr, { opBuilder.buildRef(header) });
    }
    {
        MirInstructionBuilder b(&mirCtx, exitBlk, InsertionType::Append);
        b.build(MirInstructionOpCode::RET, nullptr, { accPhi });
    }

    DeterministicRng rng(0x11223344ULL);
    const VmOpcodeTable table = VmOpcodeTable::generate(rng, true);
    VmCompileOptions opts;
    opts.enableMba = true;
    opts.enableConstantEncryption = true;
    opts.enableOpaquePredicates = true;
    opts.enableDebugInfo = true;

    std::string err;
    auto modOpt = VmBytecodeCompiler::compile(*fn, table, opts, err, &mirCtx);
    ASSERT_TRUE(modOpt.has_value()) << err;

    for (uint64_t vn : { 0ULL, 1ULL, 5ULL, 10ULL, 100ULL })
    {
        const uint64_t expected = (vn * (vn - 1)) / 2;
        const std::array<uint64_t, 1> args{ vn };
        uint64_t actual = 0;
        ASSERT_TRUE(VmInterpreter::execute(*modOpt, table, args, actual, err)) << err;
        EXPECT_EQ(actual, expected);
    }
}

TEST_F(EzProtectorTestSuite, VirtualizerHandlesNestedRttiExceptionsAndDebugMappings)
{
    std::pmr::monotonic_buffer_resource arena;
    DiagnosticCollector diags;
    MirTypeTable typeTable(&arena);
    typeTable.initialize(64);
    MirBuilderContext mirCtx(nullptr, &diags, &typeTable, &arena);

    MirType *i64 = typeTable.i64();
    MirOperandBuilder opBuilder(&mirCtx);
    MirRegister *excOut = opBuilder.buildVReg(i64, "excOut");
    MirRegister *innerOut = opBuilder.buildVReg(i64, "innerOut");

    MirFunctionBuilder fnBuilder(&mirCtx);
    MirFunction *fn = fnBuilder.build(i64, {}, "nested_try_catch", MirLinkage::External);
    MirBlock *entry = fn->getBlocks().front();
    MirBlockBuilder blkBuilder(&mirCtx, fn);
    MirBlock *outerTry = blkBuilder.build(nullptr, "outerTry");
    MirBlock *innerTry = blkBuilder.build(nullptr, "innerTry");
    MirBlock *innerCatch = blkBuilder.build(nullptr, "innerCatch");
    MirBlock *outerCatch = blkBuilder.build(nullptr, "outerCatch");

    {
        MirInstructionBuilder b(&mirCtx, entry, InsertionType::Append);
        b.build(MirInstructionOpCode::TRY, nullptr, { opBuilder.buildRef(outerTry), opBuilder.buildRef(outerCatch) });
    }
    {
        MirInstructionBuilder b(&mirCtx, outerTry, InsertionType::Append);
        b.build(MirInstructionOpCode::TRY, nullptr, { opBuilder.buildRef(innerTry), opBuilder.buildRef(innerCatch) });
    }
    {
        MirInstructionBuilder b(&mirCtx, innerTry, InsertionType::Append);
        // Throw payload 0x777 with RTTI 0x2002 (should skip innerCatch 0x1001 and land in outerCatch 0x2002).
        b.build(MirInstructionOpCode::THROW, nullptr, { opBuilder.buildInt(i64, FlexInt(int64_t{ 0x777 }, 64)),
                                                       opBuilder.buildInt(i64, FlexInt(int64_t{ 0x2002 }, 64)) });
    }
    {
        MirInstructionBuilder b(&mirCtx, innerCatch, InsertionType::Append);
        b.build(MirInstructionOpCode::CATCH, nullptr, { innerOut, opBuilder.buildInt(i64, FlexInt(int64_t{ 0x1001 }, 64)) });
        b.build(MirInstructionOpCode::RET, nullptr, { opBuilder.buildInt(i64, FlexInt(int64_t{ 0xBAD }, 64)) });
    }
    {
        MirInstructionBuilder b(&mirCtx, outerCatch, InsertionType::Append);
        b.build(MirInstructionOpCode::CATCH, nullptr, { excOut, opBuilder.buildInt(i64, FlexInt(int64_t{ 0x2002 }, 64)) });
        b.build(MirInstructionOpCode::RET, nullptr, { excOut });
    }

    DeterministicRng rng(0xFEEDFACEULL);
    const VmOpcodeTable table = VmOpcodeTable::generate(rng, true);
    VmCompileOptions opts;
    opts.enableMba = true;
    opts.enableConstantEncryption = true;
    opts.enableOpaquePredicates = true;
    opts.enableDebugInfo = true;

    std::string err;
    auto modOpt = VmBytecodeCompiler::compile(*fn, table, opts, err, &mirCtx);
    ASSERT_TRUE(modOpt.has_value()) << err;

    uint64_t actual = 0;
    ASSERT_TRUE(VmInterpreter::execute(*modOpt, table, {}, actual, err)) << err;
    EXPECT_EQ(actual, 0x777ULL);
}

TEST_F(EzProtectorTestSuite, VirtualizerHandlesSimdMemorySelectAndHostCall)
{
    std::pmr::monotonic_buffer_resource arena;
    DiagnosticCollector diags;
    MirTypeTable typeTable(&arena);
    typeTable.initialize(64);
    MirBuilderContext mirCtx(nullptr, &diags, &typeTable, &arena);

    MirType *i64 = typeTable.i64();
    MirOperandBuilder opBuilder(&mirCtx);
    MirRegister *x = opBuilder.buildVReg(i64, "x");

    MirFunctionBuilder fnBuilder(&mirCtx);
    MirFunction *fn = fnBuilder.build(i64, { x }, "simd_mem_call", MirLinkage::External);
    MirBlock *entry = fn->getBlocks().front();

    MirRegister *ptr = opBuilder.buildVReg(i64, "ptr");
    MirRegister *loaded = opBuilder.buildVReg(i64, "loaded");
    MirRegister *vec1 = opBuilder.buildVReg(i64, "vec1");
    MirRegister *vec2 = opBuilder.buildVReg(i64, "vec2");
    MirRegister *vsum = opBuilder.buildVReg(i64, "vsum");
    MirRegister *lane0 = opBuilder.buildVReg(i64, "lane0");
    MirRegister *callRes = opBuilder.buildVReg(i64, "callRes");
    MirRegister *finalRes = opBuilder.buildVReg(i64, "finalRes");

    {
        MirInstructionBuilder b(&mirCtx, entry, InsertionType::Append);
        b.build(MirInstructionOpCode::ALLOC, nullptr, { ptr });
        b.build(MirInstructionOpCode::STORE, nullptr, { ptr, x });
        b.build(MirInstructionOpCode::LOAD, nullptr, { loaded, ptr });
        b.build(MirInstructionOpCode::VBROADCAST, nullptr, { vec1, loaded });
        b.build(MirInstructionOpCode::VBROADCAST, nullptr, { vec2, opBuilder.buildInt(i64, FlexInt(int64_t{ 5 }, 64)) });
        b.build(MirInstructionOpCode::VADD, nullptr, { vsum, vec1, vec2 });
        b.build(MirInstructionOpCode::VEXTRACT, nullptr, { lane0, vsum, opBuilder.buildInt(i64, FlexInt(int64_t{ 0 }, 64)) });
        b.build(MirInstructionOpCode::CALL, nullptr, { callRes, opBuilder.buildRtSymbol("double_it"), lane0 });
        b.build(MirInstructionOpCode::SELECT, nullptr, { finalRes, opBuilder.buildInt(i64, FlexInt(int64_t{ 1 }, 64)), callRes, lane0 });
        b.build(MirInstructionOpCode::RET, nullptr, { finalRes });
    }

    DeterministicRng rng(0xABCDEFULL);
    const VmOpcodeTable table = VmOpcodeTable::generate(rng, true);
    std::string err;
    auto modOpt = VmBytecodeCompiler::compile(*fn, table, VmCompileOptions{}, err, &mirCtx);
    ASSERT_TRUE(modOpt.has_value()) << err;

    VmExecutionEnv env;
    env.hostFunctions["double_it"] = [](std::span<const VmValue> args) {
        return VmValue::fromU64(args[0].asU64() * 2ULL);
    };

    const std::array<VmValue, 1> args{ VmValue::fromU64(10ULL) };
    VmValue out;
    ASSERT_TRUE(VmInterpreter::execute(*modOpt, table, args, out, err, env)) << err;
    EXPECT_EQ(out.asU64(), 30ULL); // (10 + 5) * 2
}
