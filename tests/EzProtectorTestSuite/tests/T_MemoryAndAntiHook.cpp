#include "EzProtectorTestSuite.h"
#include "EzProtectorPlatform.h"
#include "EzProtectorRuntime.h"
#include "EzProtectorSdk.h"
#include <array>
#include <cstdint>

extern "C" {
int __ezprot_scan_prologue_detour(const uint8_t *code, size_t len);
int __ezprot_has_spoof_gadget(const uint8_t *code, size_t len);
uint32_t __ezprot_normalize_and_crc32c(
    const uint8_t *image_bytes, size_t len, int64_t reloc_delta, const size_t *reloc_offsets, size_t reloc_count);
void __ezprot_taint_accumulate(uint32_t signal_id, uint32_t severity_weight);
int __ezprot_taint_is_compromised(void);
uint32_t __ezprot_evaluate_environment_risk(int enterprise_tolerance);
}

TEST_F(EzProtectorTestSuite, PolymorphicStateSdkRoundTripsAll16Variants)
{
    for (uint64_t salt = 0; salt < 32; ++salt)
    {
        EzProtObfState state{};
        const uint64_t secret = 0xCAFEBABE12345678ULL ^ (salt * 0x9E3779B97F4A7C15ULL);
        __ezprot_obf_store(&state, secret, salt);
        EXPECT_NE(state.encoded_value, secret);
        EXPECT_EQ(__ezprot_obf_load(&state), secret);
    }
}

TEST_F(EzProtectorTestSuite, PrologueScannerDetectsAllSevenHookPatterns)
{
    const std::array<uint8_t, 16> clean = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20 };
    EXPECT_EQ(__ezprot_scan_prologue_detour(clean.data(), clean.size()), 0);

    const std::array<uint8_t, 6> p1 = { 0xE9, 0x10, 0x00, 0x00, 0x00, 0x90 };
    const std::array<uint8_t, 6> p2 = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
    const std::array<uint8_t, 12> p3 = { 0x50, 0x48, 0xB8, 1, 2, 3, 4, 5, 6, 7, 8, 0xC3 };
    const std::array<uint8_t, 12> p4 = { 0x48, 0xB8, 1, 2, 3, 4, 5, 6, 7, 8, 0xFF, 0xE0 };
    const std::array<uint8_t, 6> p5 = { 0x68, 0x11, 0x22, 0x33, 0x44, 0xC3 };
    const std::array<uint8_t, 6> p6 = { 0xE8, 0x00, 0x00, 0x00, 0x00, 0x90 };
    const std::array<uint8_t, 6> p7 = { 0xEB, 0x05, 0x90, 0x90, 0x90, 0x90 };

    EXPECT_EQ(__ezprot_scan_prologue_detour(p1.data(), p1.size()), 1);
    EXPECT_EQ(__ezprot_scan_prologue_detour(p2.data(), p2.size()), 1);
    EXPECT_EQ(__ezprot_scan_prologue_detour(p3.data(), p3.size()), 1);
    EXPECT_EQ(__ezprot_scan_prologue_detour(p4.data(), p4.size()), 1);
    EXPECT_EQ(__ezprot_scan_prologue_detour(p5.data(), p5.size()), 1);
    EXPECT_EQ(__ezprot_scan_prologue_detour(p6.data(), p6.size()), 1);
    EXPECT_EQ(__ezprot_scan_prologue_detour(p7.data(), p7.size()), 1);
}

TEST_F(EzProtectorTestSuite, SpoofGadgetAndPeNormalizerWorkAccurately)
{
    const std::array<uint8_t, 4> gadget = { 0x90, 0xFF, 0x23, 0x90 };
    EXPECT_EQ(__ezprot_has_spoof_gadget(gadget.data(), gadget.size()), 1);

    std::array<uint8_t, 64> imgBase{};
    std::array<uint8_t, 64> imgRelocated{};
    const uint64_t origPtr = 0x140001000ULL;
    const int64_t delta = 0x20000000LL;
    const uint64_t relocPtr = static_cast<uint64_t>(static_cast<int64_t>(origPtr) + delta);
    for (size_t b = 0; b < 8; ++b)
    {
        imgBase[16 + b] = static_cast<uint8_t>((origPtr >> (b * 8)) & 0xFFU);
        imgRelocated[16 + b] = static_cast<uint8_t>((relocPtr >> (b * 8)) & 0xFFU);
    }
    const size_t relocOffsets[1] = { 16 };
    const uint32_t c1 = __ezprot_normalize_and_crc32c(imgBase.data(), imgBase.size(), 0, relocOffsets, 1);
    const uint32_t c2 = __ezprot_normalize_and_crc32c(imgRelocated.data(), imgRelocated.size(), delta, relocOffsets, 1);
    EXPECT_EQ(c1, c2);
}

TEST_F(EzProtectorTestSuite, EnterpriseEnvironmentAttestationHasZeroFalsePositives)
{
    const uint32_t risk = __ezprot_evaluate_environment_risk(1);
    EXPECT_EQ(risk, 0U);

    EzProtAttestationReport report{};
    const uint8_t nonce[4] = { 1, 2, 3, 4 };
    EXPECT_EQ(__ezprot_collect_attestation(nonce, 4, &report), 0);
    EXPECT_GE(report.sequence_number, 1ULL);
}
