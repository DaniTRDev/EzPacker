#include "EzProtectorTestSuite.h"
#include "Core/DeterministicRng.h"
#include "Core/ProtectionPolicy.h"

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, RngReproducibilityAndDomainSeparation)
{
    DeterministicRng rngA(0x123456789ABCDEF0ULL);
    DeterministicRng rngB(0x123456789ABCDEF0ULL);

    for (int i = 0; i < 32; ++i)
    {
        EXPECT_EQ(rngA.nextU64(), rngB.nextU64());
    }

    auto sub1 = rngA.deriveSubRng("fn_alpha");
    auto sub2 = rngB.deriveSubRng("fn_alpha");
    auto subOther = rngA.deriveSubRng("fn_beta");

    EXPECT_EQ(sub1.nextU64(), sub2.nextU64());
    EXPECT_NE(sub1.nextU64(), subOther.nextU64());
}

TEST_F(EzProtectorTestSuite, PolicyPresetsAndWildcardRules)
{
    auto none = ProtectionPolicy::fromPreset(ProtectionLevel::None);
    EXPECT_FALSE(none.obfuscation.enableMba);
    EXPECT_FALSE(none.virtualization.enabled);
    EXPECT_FALSE(none.integrity.enabled);

    auto maxPolicy = ProtectionPolicy::fromPreset(ProtectionLevel::Maximum, 42);
    EXPECT_TRUE(maxPolicy.obfuscation.enableMba);
    EXPECT_EQ(maxPolicy.obfuscation.mbaDepth, 3U);
    EXPECT_TRUE(maxPolicy.virtualization.enabled);
    EXPECT_TRUE(maxPolicy.integrity.enabled);
    EXPECT_TRUE(maxPolicy.antiDebug.enabled);

    maxPolicy.rules.push_back({ "sqlite3_*", ProtectionLevel::Light, false, true });
    EXPECT_TRUE(maxPolicy.matchesSymbol("sqlite3_open"));
    EXPECT_FALSE(maxPolicy.matchesSymbol("other_func"));

    auto resolved = maxPolicy.resolveRuleForSymbol("sqlite3_exec");
    ASSERT_TRUE(resolved.has_value());
    EXPECT_TRUE(resolved->exclude);
}

TEST_F(EzProtectorTestSuite, PolicyValidationRejectsInvalidBounds)
{
    auto policy = ProtectionPolicy::fromPreset(ProtectionLevel::Balanced);
    policy.obfuscation.mbaDepth = 99;
    policy.obfuscation.cffProbability = 1.5;
    policy.integrity.guardDensity = -0.1;
    policy.rules.push_back({ "", std::nullopt, false, false });

    std::vector<std::string> errors;
    EXPECT_FALSE(policy.validate(errors));
    EXPECT_EQ(errors.size(), 4U);
}
