#include "EzProtectorTestSuite.h"
#include "Core/DeterministicRng.h"
#include "Core/ProtectionPolicy.h"
#include "EzProtectorRuntime.h"
#include "Virtualizer/VmOpcodeTable.h"
#include <array>
#include <cstdint>

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, FastVmExecutesRegisterBytecode)
{
    std::array<uint8_t, 256> decodeTable{};
    decodeTable.fill(EZPROT_OP_UNMAPPED);
    decodeTable[0x10] = EZPROT_OP_ADD;
    decodeTable[0x11] = EZPROT_OP_XOR;
    decodeTable[0x12] = EZPROT_OP_RET;

    auto insn = [](uint8_t op, uint8_t dst, uint8_t s1, uint8_t s2) -> uint32_t {
        return static_cast<uint32_t>(op) | (static_cast<uint32_t>(dst) << 8) |
               (static_cast<uint32_t>(s1) << 16) | (static_cast<uint32_t>(s2) << 24);
    };

    const uint32_t prog[] = {
        insn(0x10, 2, 0, 1), // r2 = r0 + r1
        insn(0x11, 3, 2, 0), // r3 = r2 ^ r0
        insn(0x12, 3, 0, 0), // ret r3
    };

    EzProtVmFastModule mod{};
    mod.insns = prog;
    mod.insn_count = 3;
    mod.param_count = 2;
    mod.reg_count = 4;
    mod.decode_table = decodeTable.data();

    const uint64_t args[2] = { 17ULL, 25ULL };
    const EzProtVmExecResult res = __ezprot_vm_execute_fast(&mod, args, 2);
    EXPECT_EQ(res.status, EZPROT_OK);
    EXPECT_EQ(res.value, (17ULL + 25ULL) ^ 17ULL);
}

TEST_F(EzProtectorTestSuite, PerFunctionOpcodeTablesResistCiaAcrossFunctions)
{
    DeterministicRng rng(0x123456789ABCDEF0ULL);
    auto r1 = rng.deriveSubRng("fn_alpha");
    auto r2 = rng.deriveSubRng("fn_beta");

    const VmOpcodeTable t1 = VmOpcodeTable::generate(r1, true);
    const VmOpcodeTable t2 = VmOpcodeTable::generate(r2, true);

    EXPECT_NE(t1.getRollingKeySeed(), t2.getRollingKeySeed());
    EXPECT_NE(t1.encode(VmCanonicalOp::Add), t2.encode(VmCanonicalOp::Add));
}

TEST_F(EzProtectorTestSuite, PolicyValidationRejectsAcgWithVehOrRepairingGuards)
{
    ProtectionPolicy p = ProtectionPolicy::fromPreset(ProtectionLevel::Balanced);
    p.memory.strictAcg = true;
    p.memory.profile = MemoryProtectionProfile::OptInVehPageCrypto;
    p.integrity.enableRepairingGuards = true;

    std::vector<std::string> errors;
    EXPECT_FALSE(p.validate(errors));
    EXPECT_GE(errors.size(), 2U);
}

TEST_F(EzProtectorTestSuite, RuntimeSha256MatchesNistVectorForAbc)
{
    const uint8_t msg[3] = { 'a', 'b', 'c' };
    uint8_t digest[32]{};
    __ezprot_sha256(msg, 3, digest);

    // SHA-256("abc") = ba7816bf 8f01cfea 414140de 5dae2223 b00361a3 96177a9c b410ff61 f20015ad
    EXPECT_EQ(digest[0], 0xBA);
    EXPECT_EQ(digest[1], 0x78);
    EXPECT_EQ(digest[2], 0x16);
    EXPECT_EQ(digest[3], 0xBF);
    EXPECT_EQ(digest[31], 0xAD);
}
