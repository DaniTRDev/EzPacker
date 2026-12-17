#include "EzProtectorTestSuite.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "EzProtectorRuntime.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Integrity/SectionEncryptionPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"
#include "Virtualizer/VmBytecodeEngine.h"
#include "Virtualizer/VmOpcodeTable.h"
#include <array>
#include <cstring>
#include <memory_resource>
#include <vector>

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, CRuntimeIntegrityAndStringDecryption)
{
    constexpr const char *kCrcVec = "123456789";
    EXPECT_EQ(__ezprot_crc32c(reinterpret_cast<const uint8_t *>(kCrcVec), 9), 0xE3069283U);

    constexpr const char *kFnvVec = "foobar";
    EXPECT_EQ(__ezprot_fnv1a64(reinterpret_cast<const uint8_t *>(kFnvVec), 6), 0x85944171f73967e8ULL);

    EXPECT_EQ(__ezprot_verify_region(reinterpret_cast<const uint8_t *>(kCrcVec), 9, 0xE3069283U, EZPROT_ALGO_CRC32C),
              EZPROT_OK);
    EXPECT_EQ(__ezprot_verify_region(reinterpret_cast<const uint8_t *>(kCrcVec), 9, 0x12345678U, EZPROT_ALGO_CRC32C),
              EZPROT_ERR_TAMPER);

    // Encrypt with C++ SectionEncryptionPass::applyKeystream, decrypt with C __ezprot_decrypt_string.
    const std::string secret = "SecretLicenseKey-2026";
    std::vector<uint8_t> encrypted(secret.begin(), secret.end());
    constexpr uint64_t kSeed = 0xCAFEBABE12345678ULL;
    SectionEncryptionPass::applyKeystream(encrypted, kSeed);
    EXPECT_NE(std::string(encrypted.begin(), encrypted.end()), secret);

    char decrypted[64];
    __ezprot_decrypt_string(decrypted, encrypted.data(), encrypted.size(), kSeed);
    EXPECT_STREQ(decrypted, secret.c_str());

    __ezprot_wipe_buffer(reinterpret_cast<volatile uint8_t *>(decrypted), sizeof(decrypted));
    for (char ch : decrypted)
    {
        EXPECT_EQ(ch, '\0');
    }
}

TEST_F(EzProtectorTestSuite, CRuntimeExecutesPolymorphicVmBytecodeBitExact)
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
    MirFunction *fn = fnBuilder.build(i64, { a, b }, "c_rt_vm", MirLinkage::External);
    MirBlock *entry = fn->getBlocks().front();

    MirInstructionBuilder ib(&mirCtx, entry, InsertionType::Append);
    MirRegister *sum = opBuilder.buildVReg(i64, "sum");
    MirRegister *diff = opBuilder.buildVReg(i64, "diff");
    MirRegister *res = opBuilder.buildVReg(i64, "res");
    ib.build(MirInstructionOpCode::ADD, nullptr, { sum, a, b });
    ib.build(MirInstructionOpCode::SUB, nullptr, { diff, a, b });
    ib.build(MirInstructionOpCode::XOR, nullptr, { res, sum, diff });
    ib.build(MirInstructionOpCode::RET, nullptr, { res });

    DeterministicRng rng(0x99887766ULL);
    const VmOpcodeTable table = VmOpcodeTable::generate(rng, true);
    std::array<uint8_t, 256> decodeTable{};
    table.exportDecodeTable(decodeTable);

    VmCompileOptions opts;
    opts.enableMba = true;
    opts.enableConstantEncryption = true;
    opts.enableOpaquePredicates = true;
    std::string err;
    auto modOpt = VmBytecodeCompiler::compile(*fn, table, opts, err, &mirCtx);
    ASSERT_TRUE(modOpt.has_value()) << err;

    EzProtVmModule cMod{};
    cMod.bytecode = modOpt->encryptedBytecode.data();
    cMod.bytecode_len = modOpt->encryptedBytecode.size();
    cMod.rolling_key_seed = modOpt->rollingKeySeed;
    cMod.expected_crc32c = modOpt->bytecodeCrc32c;
    cMod.param_count = modOpt->paramCount;
    cMod.local_slot_count = modOpt->localSlotCount;
    cMod.decode_table = decodeTable.data();

    const std::array<uint64_t, 2> args{ 42ULL, 17ULL };
    const EzProtVmExecResult execRes = __ezprot_vm_execute(&cMod, args.data(), args.size());
    EXPECT_EQ(execRes.status, EZPROT_OK);
    EXPECT_EQ(execRes.value, (42ULL + 17ULL) ^ (42ULL - 17ULL));

    // Tamper 1 byte -> C runtime must return EZPROT_ERR_TAMPER.
    std::vector<uint8_t> tampered = modOpt->encryptedBytecode;
    tampered[0] ^= 0x01U;
    cMod.bytecode = tampered.data();
    const EzProtVmExecResult tamperRes = __ezprot_vm_execute(&cMod, args.data(), args.size());
    EXPECT_EQ(tamperRes.status, EZPROT_ERR_TAMPER);
}
