#include "EzProtectorTestSuite.h"
#include "Target/PlatformBackendFactory.h"
#include "Target/TargetPlatformSpec.h"

using namespace EzProtector;

TEST_F(EzProtectorTestSuite, ParsesWindowsAndLinuxTriplesCrossPlatform)
{
    const auto winSpec = TargetPlatformSpec::fromTriple("x86_64-pc-windows-msvc");
    EXPECT_TRUE(winSpec.isSupported());
    EXPECT_EQ(winSpec.arch, TargetArch::X86_64);
    EXPECT_EQ(winSpec.os, TargetOs::Windows);
    EXPECT_EQ(winSpec.format, BinaryFormat::CoffPe);

    const auto linuxSpec = TargetPlatformSpec::fromTriple("x86_64-unknown-linux-gnu");
    EXPECT_TRUE(linuxSpec.isSupported());
    EXPECT_EQ(linuxSpec.arch, TargetArch::X86_64);
    EXPECT_EQ(linuxSpec.os, TargetOs::Linux);
    EXPECT_EQ(linuxSpec.format, BinaryFormat::Elf64);

    const auto rvSpec = TargetPlatformSpec::fromTriple("riscv64-unknown-linux-gnu");
    EXPECT_TRUE(rvSpec.isSupported());
    EXPECT_EQ(rvSpec.arch, TargetArch::RiscV64);
    EXPECT_EQ(rvSpec.os, TargetOs::Linux);
    EXPECT_EQ(rvSpec.format, BinaryFormat::Elf64);

    const auto host = TargetPlatformSpec::detectHost();
    EXPECT_TRUE(host.isSupported());
}

TEST_F(EzProtectorTestSuite, WindowsAndLinuxBackendsBothInstantiateOnAnyHost)
{
    auto winBackend = PlatformBackendFactory::create(TargetPlatformSpec::fromTriple("x86_64-pc-windows-msvc"));
    ASSERT_NE(winBackend, nullptr);
    EXPECT_EQ(winBackend->getOs(), TargetOs::Windows);
    EXPECT_EQ(winBackend->getBinaryFormat(), BinaryFormat::CoffPe);
    EXPECT_EQ(winBackend->getCapabilities().memoryProtectApiName, "VirtualProtect");
    EXPECT_EQ(winBackend->getCapabilities().initHookSectionName, ".CRT$XCU");
    EXPECT_FALSE(winBackend->getAvailableAntiDebugChecks().empty());

    auto linuxBackend = PlatformBackendFactory::create(TargetPlatformSpec::fromTriple("x86_64-unknown-linux-gnu"));
    ASSERT_NE(linuxBackend, nullptr);
    EXPECT_EQ(linuxBackend->getOs(), TargetOs::Linux);
    EXPECT_EQ(linuxBackend->getBinaryFormat(), BinaryFormat::Elf64);
    EXPECT_EQ(linuxBackend->getCapabilities().memoryProtectApiName, "mprotect");
    EXPECT_EQ(linuxBackend->getCapabilities().initHookSectionName, ".init_array");
    EXPECT_FALSE(linuxBackend->getAvailableAntiDebugChecks().empty());
}
