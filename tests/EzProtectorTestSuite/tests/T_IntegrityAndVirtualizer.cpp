#include "EzProtectorTestSuite.h"
#include "CodeSection.h"
#include "Core/ProtectionContext.h"
#include "Integrity/IntegrityEngine.h"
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
    EXPECT_EQ(ctx.getIntegrityManifest()[0].size, 4U);
    EXPECT_EQ(ctx.getIntegrityManifest()[0].expectedDigest, IntegrityEngine::computeCrc32c(insns));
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
