#include "EzCompilerTestSuite.h"

using namespace EzCompiler;

// Verifies parsing 4-component, 2-component, and host triples into arch/vendor/sys/abi with derived predicates.
TEST_F(EzCompilerTestSuite, TestTargetTripleParsing)
{
    // 4 components
    EzCore::TargetTriple t1 = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    EXPECT_EQ(t1.getArch(), "x86_64");
    EXPECT_EQ(t1.getVendor(), "unknown");
    EXPECT_EQ(t1.getSys(), "linux");
    EXPECT_EQ(t1.getAbi(), "gnu");
    EXPECT_TRUE(t1.isX86_64());
    EXPECT_TRUE(t1.isLinux());
    EXPECT_TRUE(t1.isElf());
    EXPECT_FALSE(t1.isWindows());
    EXPECT_FALSE(t1.isCoff());

    // Windows MSVC
    EzCore::TargetTriple t2 = EzCore::TargetTriple::parse("x86_64-pc-windows-msvc");
    EXPECT_EQ(t2.getArch(), "x86_64");
    EXPECT_EQ(t2.getVendor(), "pc");
    EXPECT_EQ(t2.getSys(), "windows");
    EXPECT_EQ(t2.getAbi(), "msvc");
    EXPECT_TRUE(t2.isX86_64());
    EXPECT_TRUE(t2.isWindows());
    EXPECT_TRUE(t2.isCoff());
    EXPECT_FALSE(t2.isLinux());

    // 2 components
    EzCore::TargetTriple tElf = EzCore::TargetTriple::parse("x86_64-elf");
    EXPECT_TRUE(tElf.isElf());
    EXPECT_FALSE(tElf.isWindows());

    EzCore::TargetTriple tCoff = EzCore::TargetTriple::parse("x86_64-coff");
    EXPECT_TRUE(tCoff.isCoff());
    EXPECT_TRUE(tCoff.isWindows());

    // Host triple
    EzCore::TargetTriple host = EzCore::TargetTriple::getHostTriple();
    EXPECT_FALSE(host.getArch().empty());
    EXPECT_TRUE(host.isX86_64());
}

// Verifies resolving Linux and Windows triples selects the expected target descriptor, calling convention, and binary
// descriptor.
TEST_F(EzCompilerTestSuite, TestTargetResolverResolution)
{
    CommandLineOptions optLinux;
    optLinux.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");

    DriverContext ctxLinux(optLinux);
    EXPECT_TRUE(ctxLinux.initialize());
    ASSERT_NE(ctxLinux.getTargetDesc(), nullptr);
    ASSERT_NE(ctxLinux.getCallingConv(), nullptr);
    ASSERT_NE(ctxLinux.getBinaryDesc(), nullptr);

    EXPECT_STREQ(ctxLinux.getTargetDesc()->getName(), "x86_64");
    EXPECT_STREQ(ctxLinux.getCallingConv()->getName(), "SysV_AMD64");
    EXPECT_STREQ(ctxLinux.getBinaryDesc()->getName(), "x86_64-elf");

    CommandLineOptions optWin;
    optWin.target = EzCore::TargetTriple::parse("x86_64-pc-windows-msvc");

    DriverContext ctxWin(optWin);
    EXPECT_TRUE(ctxWin.initialize());
    ASSERT_NE(ctxWin.getTargetDesc(), nullptr);
    ASSERT_NE(ctxWin.getCallingConv(), nullptr);
    ASSERT_NE(ctxWin.getBinaryDesc(), nullptr);

    EXPECT_STREQ(ctxWin.getTargetDesc()->getName(), "x86_64");
    EXPECT_STREQ(ctxWin.getCallingConv()->getName(), "Win64");
    EXPECT_STREQ(ctxWin.getBinaryDesc()->getName(), "x86_64-coff");
}

// Verifies target features specified via CommandLineOptions are applied to the resolved TargetDesc.
TEST_F(EzCompilerTestSuite, TestTargetResolverFeatures)
{
    // Test 1: Enable AVX
    {
        CommandLineOptions opt;
        opt.target = EzCore::TargetTriple::parse("x86_64-pc-windows-msvc");
        opt.targetFeatures = {"+avx"};

        DriverContext ctx(opt);
        EXPECT_TRUE(ctx.initialize());
        ASSERT_NE(ctx.getTargetDesc(), nullptr);

        EXPECT_TRUE(ctx.getTargetDesc()->hasExtension("sse2"));
        EXPECT_TRUE(ctx.getTargetDesc()->hasExtension("avx"));
        EXPECT_FALSE(ctx.getTargetDesc()->hasExtension("avx2"));
    }

    // Test 2: Enable AVX2 then disable AVX (avx2 must be torn down recursively)
    {
        CommandLineOptions opt;
        opt.target = EzCore::TargetTriple::parse("x86_64-pc-windows-msvc");
        opt.targetFeatures = {"+avx2", "-avx"};

        DriverContext ctx(opt);
        EXPECT_TRUE(ctx.initialize());
        ASSERT_NE(ctx.getTargetDesc(), nullptr);

        EXPECT_FALSE(ctx.getTargetDesc()->hasExtension("avx2"));
        EXPECT_FALSE(ctx.getTargetDesc()->hasExtension("avx"));
        EXPECT_TRUE(ctx.getTargetDesc()->hasExtension("sse2"));
    }

    // Test 3: Disable baseline SSE (sse2 also disabled because sse2 implies sse)
    {
        CommandLineOptions opt;
        opt.target = EzCore::TargetTriple::parse("x86_64-pc-windows-msvc");
        opt.targetFeatures = {"-sse"};

        DriverContext ctx(opt);
        EXPECT_TRUE(ctx.initialize());
        ASSERT_NE(ctx.getTargetDesc(), nullptr);

        EXPECT_FALSE(ctx.getTargetDesc()->hasExtension("sse"));
        EXPECT_FALSE(ctx.getTargetDesc()->hasExtension("sse2"));
    }
}

