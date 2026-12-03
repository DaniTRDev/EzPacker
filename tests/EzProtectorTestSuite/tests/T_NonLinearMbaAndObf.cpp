#include "EzProtectorTestSuite.h"
#include "Core/DeterministicRng.h"
#include "EzProtectorRuntime.h"
#include "Mir/NonLinearMbaEngine.h"
#include "Target/AntiDisassemblyPass.h"
#include <array>
#include <cstdint>

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, PermutationPolynomialHenselInverseRoundTrips)
{
    DeterministicRng rng(0xFEEDFACE12345678ULL);
    for (uint32_t width : { 8u, 16u, 32u, 64u })
    {
        const PermutationPolynomial poly = PermutationPolynomial::generate(rng, width);
        const uint64_t mask = NonLinearMbaEngine::maskForWidth(width);
        for (uint64_t x : std::array<uint64_t, 5>{ 0ULL, 1ULL, 42ULL, 0xDEADBEEFULL, mask })
        {
            const uint64_t xm = x & mask;
            const uint64_t y = poly.eval(xm);
            const uint64_t inv = poly.evalInverse(y);
            EXPECT_EQ(inv, xm) << "Failed for width=" << width;
        }
    }
}

TEST_F(EzProtectorTestSuite, AntiDisassemblyVerifierRejectsRopAndAllowsCetSafeCode)
{
    const std::array<uint8_t, 6> cleanCode = { 0x48, 0x89, 0xC8, 0x48, 0x01, 0xD0 };
    EXPECT_TRUE(AntiDisassemblyPass::verifyNoRopOrShadowStackViolation(cleanCode));

    const std::array<uint8_t, 4> pushRaxRet = { 0x90, 0x50, 0xC3, 0x90 };
    EXPECT_FALSE(AntiDisassemblyPass::verifyNoRopOrShadowStackViolation(pushRaxRet));

    const std::array<uint8_t, 6> pushImmRet = { 0x68, 0x11, 0x22, 0x33, 0x44, 0xC3 };
    EXPECT_FALSE(AntiDisassemblyPass::verifyNoRopOrShadowStackViolation(pushImmRet));
}

TEST_F(EzProtectorTestSuite, PolymorphicStringDecryptRoundTripsAndWipes)
{
    const uint8_t plain[] = "EzProtector_Secret_Literal";
    const size_t len = sizeof(plain);
    for (uint8_t cipherId = 0; cipherId < 4; ++cipherId)
    {
        uint8_t enc[sizeof(plain)]{};
        uint64_t state = 0x123456789ULL ^ cipherId;
        const uint64_t seed = state;
        for (size_t i = 0; i < len; ++i)
        {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            const uint8_t k = static_cast<uint8_t>((state >> ((i & 7U) * 8U)) & 0xFFU);
            if (cipherId == 0) enc[i] = plain[i] ^ k;
            else if (cipherId == 1) enc[i] = static_cast<uint8_t>((plain[i] + k) & 0xFFU);
            else if (cipherId == 2) enc[i] = static_cast<uint8_t>(((plain[i] ^ k) + static_cast<uint8_t>(i * 13U)) & 0xFFU);
            else enc[i] = static_cast<uint8_t>(((plain[i] << 3) | (plain[i] >> 5)) ^ k);
        }

        char dec[sizeof(plain)]{};
        __ezprot_decrypt_string_poly(dec, enc, len, seed, cipherId);
        EXPECT_STREQ(dec, reinterpret_cast<const char *>(plain));

        __ezprot_wipe_buffer(reinterpret_cast<volatile uint8_t *>(dec), len);
        for (size_t i = 0; i < len; ++i)
        {
            EXPECT_EQ(dec[i], 0);
        }
    }
}
