#include "EzProtectorTestSuite.h"
#include "CodeSection.h"
#include "Core/ProtectionContext.h"
#include "Integrity/IntegrityEngine.h"
#include "Integrity/SectionEncryptionPass.h"
#include "Pipeline/ProtectionPipeline.h"
#include "Virtualizer/VmOpcodeTable.h"
#include <array>
#include <memory_resource>
#include <set>

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, Crc32cAndFnv1a64MatchKnownTestVectors)
{
    constexpr std::string_view kCrcVec = "123456789";
    const std::span<const uint8_t> crcBytes(reinterpret_cast<const uint8_t *>(kCrcVec.data()), kCrcVec.size());
    EXPECT_EQ(IntegrityEngine::computeCrc32c(crcBytes), 0xE3069283U);

    EXPECT_EQ(IntegrityEngine::computeFnv1a64({}), 14695981039346656037ULL);

    constexpr std::string_view kFoobar = "foobar";
    const std::span<const uint8_t> foobarBytes(reinterpret_cast<const uint8_t *>(kFoobar.data()), kFoobar.size());
    EXPECT_EQ(IntegrityEngine::computeFnv1a64(foobarBytes), 0x85944171f73967e8ULL);
}

TEST_F(EzProtectorTestSuite, IntegrityManifestPassHashesCodeSection)
{
    std::pmr::monotonic_buffer_resource arena;
    CodeSection textSec(SectionFlags{ true, false, true },
                        SectionType::Text,
                        16,
                        TargetEndianness::Little,
                        0x90,
                        ".text",
                        &arena);
    const std::array<uint8_t, 4> insns{ 0x55, 0x48, 0x89, 0xE5 };
    textSec.emitBytes(insns.data(), insns.size());
    textSec.finalize();

    ProtectionContext ctx(TargetPlatformSpec::fromTriple("x86_64-unknown-linux-gnu"),
                          ProtectionPolicy::fromPreset(ProtectionLevel::Balanced, 77));

    ProtectionPipeline pipeline;
    pipeline.addPass(std::make_unique<IntegrityManifestPass>());
    std::string err;
    ASSERT_TRUE(pipeline.buildSchedule(err)) << err;

    std::array<CodeSection *, 1> sections{ &textSec };
    ASSERT_TRUE(pipeline.executeOnSections(sections, ctx));
    ASSERT_EQ(ctx.getIntegrityManifest().size(), 1U);
    EXPECT_EQ(ctx.getIntegrityManifest()[0].sectionName, ".text");
    EXPECT_EQ(ctx.getIntegrityManifest()[0].sectionType, SectionType::Text);
    EXPECT_EQ(ctx.getIntegrityManifest()[0].size, 4U);
    EXPECT_EQ(ctx.getIntegrityManifest()[0].expectedDigest, IntegrityEngine::computeCrc32c(insns));
}

TEST_F(EzProtectorTestSuite, IntegrityClassifiesByAbstractedTypeAndDetectsTamper)
{
    std::pmr::monotonic_buffer_resource arena;
    CodeSection customCode(SectionFlags{ true, false, true },
                           SectionType::Text,
                           16,
                           TargetEndianness::Little,
                           0x90,
                           "__CUSTOM_CODE",
                           &arena);
    const std::array<uint8_t, 4> codeBytes{ 0x55, 0x48, 0x89, 0xE5 };
    customCode.emitBytes(codeBytes.data(), codeBytes.size());
    customCode.finalize();

    CodeSection customRo(SectionFlags{ true, false, false },
                         SectionType::ReadOnly,
                         8,
                         TargetEndianness::Little,
                         0x00,
                         "__CUSTOM_RO",
                         &arena);
    const std::array<uint8_t, 4> roBytes{ 0xDE, 0xAD, 0xBE, 0xEF };
    customRo.emitBytes(roBytes.data(), roBytes.size());
    customRo.finalize();

    CodeSection rwData(SectionFlags{ true, true, false },
                       SectionType::Data,
                       8,
                       TargetEndianness::Little,
                       0x00,
                       ".data",
                       &arena);
    const std::array<uint8_t, 4> rwBytes{ 0x01, 0x02, 0x03, 0x04 };
    rwData.emitBytes(rwBytes.data(), rwBytes.size());
    rwData.finalize();

    ProtectionContext ctx(TargetPlatformSpec::fromTriple("x86_64-unknown-linux-gnu"),
                          ProtectionPolicy::fromPreset(ProtectionLevel::Balanced, 77));

    ProtectionPipeline pipeline;
    pipeline.addPass(std::make_unique<IntegrityManifestPass>());
    std::string err;
    ASSERT_TRUE(pipeline.buildSchedule(err)) << err;

    std::array<CodeSection *, 3> sections{ &customCode, &customRo, &rwData };
    ASSERT_TRUE(pipeline.executeOnSections(sections, ctx));
    ASSERT_EQ(ctx.getIntegrityManifest().size(), 2U);
    EXPECT_EQ(ctx.getIntegrityManifest()[0].sectionType, SectionType::Text);
    EXPECT_EQ(ctx.getIntegrityManifest()[1].sectionType, SectionType::ReadOnly);

    std::string mismatch;
    EXPECT_TRUE(IntegrityEngine::verifyManifest(sections, ctx.getIntegrityManifest(), mismatch)) << mismatch;

    customCode.getMutableData()[0] ^= 0xFF;
    EXPECT_FALSE(IntegrityEngine::verifyManifest(sections, ctx.getIntegrityManifest(), mismatch));
    EXPECT_NE(mismatch.find("__CUSTOM_CODE"), std::string::npos);
}

TEST_F(EzProtectorTestSuite, SectionEncryptionPassRoundTripsByAbstractedType)
{
    std::pmr::monotonic_buffer_resource arena;
    CodeSection codeSec(SectionFlags{ true, false, true },
                        SectionType::Text,
                        16,
                        TargetEndianness::Little,
                        0x90,
                        "__ENCRYPTED_TEXT",
                        &arena);
    const std::array<uint8_t, 8> original{ 0x55, 0x48, 0x89, 0xE5, 0xB8, 0x2A, 0x00, 0x00 };
    codeSec.emitBytes(original.data(), original.size());
    codeSec.finalize();

    ProtectionPolicy policy = ProtectionPolicy::fromPreset(ProtectionLevel::Maximum, 0x55AA55AAULL);
    ProtectionContext ctx(TargetPlatformSpec::fromTriple("x86_64-pc-windows-msvc"), policy);

    ProtectionPipeline pipeline;
    pipeline.addPass(std::make_unique<IntegrityManifestPass>());
    pipeline.addPass(std::make_unique<SectionEncryptionPass>());
    std::string err;
    ASSERT_TRUE(pipeline.buildSchedule(err)) << err;

    std::array<CodeSection *, 1> sections{ &codeSec };
    ASSERT_TRUE(pipeline.executeOnSections(sections, ctx));
    ASSERT_EQ(ctx.getIntegrityManifest().size(), 1U);
    ASSERT_EQ(ctx.getEncryptedSections().size(), 1U);

    // Ciphertext must differ from original plaintext.
    const auto encryptedView = codeSec.getData();
    EXPECT_NE(std::vector<uint8_t>(encryptedView.begin(), encryptedView.end()),
              std::vector<uint8_t>(original.begin(), original.end()));

    // Symmetric keystream decryption restores exact plaintext & pre-encryption manifest digest.
    SectionEncryptionPass::applyKeystream(codeSec.getMutableData(), ctx.getEncryptedSections()[0].keySeed);
    EXPECT_TRUE(IntegrityEngine::verifyManifest(sections, ctx.getIntegrityManifest(), err)) << err;
}

TEST_F(EzProtectorTestSuite, VmOpcodeTableIsDeterministicBijection)
{
    DeterministicRng rng1(9999);
    DeterministicRng rng2(9999);

    const auto t1 = VmOpcodeTable::generate(rng1, true);
    const auto t2 = VmOpcodeTable::generate(rng2, true);

    EXPECT_EQ(t1.getRollingKeySeed(), t2.getRollingKeySeed());

    std::set<uint8_t> seen;
    for (size_t i = 0; i < VmOpcodeTable::kOpCount; ++i)
    {
        const auto op = static_cast<VmCanonicalOp>(i);
        const uint8_t enc1 = t1.encode(op);
        const uint8_t enc2 = t2.encode(op);
        EXPECT_EQ(enc1, enc2);
        EXPECT_TRUE(seen.insert(enc1).second);

        const auto dec = t1.decode(enc1);
        ASSERT_TRUE(dec.has_value());
        EXPECT_EQ(*dec, op);
    }
}
