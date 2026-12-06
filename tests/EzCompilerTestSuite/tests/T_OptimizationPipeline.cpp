#include "EzCompilerTestSuite.h"
#include "FrontendAdapter.h"
#include <fstream>
#include <filesystem>
#include <string>

using namespace EzCompiler;

// Helper to count lines or instruction occurrences in assembly dump
static size_t countLines(const std::string &text)
{
    size_t count = 0;
    for (char c : text)
    {
        if (c == '\n')
        {
            count++;
        }
    }
    return count;
}

// Verifies that compiling at -O0 preserves unoptimized patterns whereas -O2 optimizes them.
TEST_F(EzCompilerTestSuite, TestOptimizationPipeline_O0VsO2_ArithmeticOptimization)
{
    const std::string mirPath = "test_opt_arith.mir";
    if (std::filesystem::exists(mirPath))
    {
        std::filesystem::remove(mirPath);
    }

    std::string_view mirContent = R"mir(
fn @calc_opt(i64 %a) -> i64 {
entry:
    %zero = MOV i64 0;
    %sum = ADD i64 %a, %zero;
    RET i64 %sum;
}
)mir";

    {
        std::ofstream out(mirPath);
        out << mirContent;
    }

    std::string asmO0;
    std::string asmO2;

    // Run with -O0
    {
        CommandLineOptions options;
        options.inputFilePath = mirPath;
        options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
        options.optLevel = OptimizationLevel::O0;
        options.emissionStage = EmissionStage::Assembly;

        DriverContext ctx(options);
        ASSERT_TRUE(ctx.initialize());
        ASSERT_TRUE(MirModuleLoader::loadMirFile(ctx, mirPath, *ctx.getBuilderContext()));

        CompilationPipeline pipeline(ctx);
        EXPECT_TRUE(pipeline.runPipeline());
        asmO0 = pipeline.dumpAssembly();
        EXPECT_FALSE(asmO0.empty());
    }

    // Run with -O2
    {
        CommandLineOptions options;
        options.inputFilePath = mirPath;
        options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
        options.optLevel = OptimizationLevel::O2;
        options.emissionStage = EmissionStage::Assembly;

        DriverContext ctx(options);
        ASSERT_TRUE(ctx.initialize());
        ASSERT_TRUE(MirModuleLoader::loadMirFile(ctx, mirPath, *ctx.getBuilderContext()));

        CompilationPipeline pipeline(ctx);
        EXPECT_TRUE(pipeline.runPipeline());
        asmO2 = pipeline.dumpAssembly();
        EXPECT_FALSE(asmO2.empty());
    }

    std::filesystem::remove(mirPath);

    // -O2 should eliminate the redundant add with zero / intermediate copies
    EXPECT_LE(countLines(asmO2), countLines(asmO0));
}

// Verifies that generic peephole eliminates dead code following a terminator.
TEST_F(EzCompilerTestSuite, TestOptimizationPipeline_DeadCodeElimination)
{
    const std::string mirPath = "test_dead_code.mir";
    if (std::filesystem::exists(mirPath))
    {
        std::filesystem::remove(mirPath);
    }

    std::string_view mirContent = R"mir(
fn @dead_code_fn(i64 %a) -> i64 {
entry:
    RET i64 %a;
    %dead = ADD i64 %a, 1;
    RET i64 %dead;
}
)mir";

    {
        std::ofstream out(mirPath);
        out << mirContent;
    }

    CommandLineOptions options;
    options.inputFilePath = mirPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O2;
    options.emissionStage = EmissionStage::GenericMir;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());
    ASSERT_TRUE(MirModuleLoader::loadMirFile(ctx, mirPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    std::string mirDump = pipeline.dumpCurrentMir();
    EXPECT_FALSE(mirDump.empty());

    // After RET, dead instructions should have been pruned
    auto firstRet = mirDump.find("RET");
    ASSERT_NE(firstRet, std::string::npos);
    auto secondRet = mirDump.find("RET", firstRet + 3);
    EXPECT_EQ(secondRet, std::string::npos);

    std::filesystem::remove(mirPath);
}

// Verifies that redundant fall-through jumps are eliminated at -O2.
TEST_F(EzCompilerTestSuite, TestOptimizationPipeline_FallThroughJumpElimination)
{
    const std::string mirPath = "test_fallthrough.mir";
    if (std::filesystem::exists(mirPath))
    {
        std::filesystem::remove(mirPath);
    }

    std::string_view mirContent = R"mir(
fn @fallthrough_fn(i64 %a) -> i64 {
entry:
    BR label %next_bb;

next_bb:
    RET i64 %a;
}
)mir";

    {
        std::ofstream out(mirPath);
        out << mirContent;
    }

    CommandLineOptions options;
    options.inputFilePath = mirPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O2;
    options.emissionStage = EmissionStage::GenericMir;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());
    ASSERT_TRUE(MirModuleLoader::loadMirFile(ctx, mirPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    std::string mirDump = pipeline.dumpCurrentMir();
    EXPECT_FALSE(mirDump.empty());

    // The redundant JMP to next_bb should have been removed by MirPeepholePass
    EXPECT_EQ(mirDump.find("JMP"), std::string::npos);

    std::filesystem::remove(mirPath);
}

// Verifies register coalescing minimizes move instructions in copy-heavy functions.
TEST_F(EzCompilerTestSuite, TestOptimizationPipeline_CoalescingCopyChains)
{
    const std::string mirPath = "test_copy_chain.mir";
    if (std::filesystem::exists(mirPath))
    {
        std::filesystem::remove(mirPath);
    }

    std::string_view mirContent = R"mir(
fn @copy_chain(i64 %a) -> i64 {
entry:
    %v1 = MOV i64 %a;
    %v2 = MOV i64 %v1;
    %v3 = MOV i64 %v2;
    RET i64 %v3;
}
)mir";

    {
        std::ofstream out(mirPath);
        out << mirContent;
    }

    std::string asmO0;
    std::string asmO2;

    // Run with -O0 (no coalescing, no peephole)
    {
        CommandLineOptions options;
        options.inputFilePath = mirPath;
        options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
        options.optLevel = OptimizationLevel::O0;
        options.emissionStage = EmissionStage::Assembly;

        DriverContext ctx(options);
        ASSERT_TRUE(ctx.initialize());
        ASSERT_TRUE(MirModuleLoader::loadMirFile(ctx, mirPath, *ctx.getBuilderContext()));

        CompilationPipeline pipeline(ctx);
        EXPECT_TRUE(pipeline.runPipeline());
        asmO0 = pipeline.dumpAssembly();
    }

    // Run with -O2 (coalescing enabled, peephole enabled)
    {
        CommandLineOptions options;
        options.inputFilePath = mirPath;
        options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
        options.optLevel = OptimizationLevel::O2;
        options.emissionStage = EmissionStage::Assembly;

        DriverContext ctx(options);
        ASSERT_TRUE(ctx.initialize());
        ASSERT_TRUE(MirModuleLoader::loadMirFile(ctx, mirPath, *ctx.getBuilderContext()));

        CompilationPipeline pipeline(ctx);
        EXPECT_TRUE(pipeline.runPipeline());
        asmO2 = pipeline.dumpAssembly();
    }

    std::filesystem::remove(mirPath);

    // -O2 should eliminate copies, leading to fewer instructions
    EXPECT_LT(countLines(asmO2), countLines(asmO0));
}

// Verifies byte-for-byte identical assembly output between -j 1 and -j 4 across -O0, -O2,
// -O2 -g2 (ELF), and -O0 (Windows PE/COFF) on a multi-function module with loops and spills.
TEST_F(EzCompilerTestSuite, TestParallelPipelineDeterminism_J1VsJ4)
{
    const std::string cPath = "test_parallel_determinism.c";
    if (std::filesystem::exists(cPath))
    {
        std::filesystem::remove(cPath);
    }

    std::string_view cContent = R"c(
long long leaf_helper(long long x, long long y) {
    return (x + y) * 3LL + (x ^ y);
}

long long loop_pressure(long long n, long long seed) {
    long long v0 = seed + 1, v1 = seed + 2, v2 = seed + 3, v3 = seed + 4;
    long long v4 = seed + 5, v5 = seed + 6, v6 = seed + 7, v7 = seed + 8;
    long long v8 = seed + 9, v9 = seed + 10, v10 = seed + 11, v11 = seed + 12;
    long long v12 = seed + 13, v13 = seed + 14, v14 = seed + 15, v15 = seed + 16;
    long long v16 = seed + 17, v17 = seed + 18, v18 = seed + 19, v19 = seed + 20;
    long long acc = 0;
    for (long long i = 0; i < n; ++i) {
        long long c = leaf_helper(v0 + i, v1 - i);
        acc += v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9
             + v10 + v11 + v12 + v13 + v14 + v15 + v16 + v17 + v18 + v19 + c;
    }
    return acc;
}

long long f_third(long long a) {
    return loop_pressure(a, 7);
}

long long f_fourth(long long a, long long b) {
    long long x = f_third(a);
    return leaf_helper(x, b);
}
)c";

    {
        std::ofstream out(cPath);
        out << cContent;
    }

    auto compileWith = [&](const std::string &triple, OptimizationLevel opt, EzCore::Debug::DebugLevel dbg, size_t jobs) -> std::string
    {
        CommandLineOptions options;
        options.inputFilePath = cPath;
        options.target = EzCore::TargetTriple::parse(triple);
        options.optLevel = opt;
        options.debugLevel = dbg;
        options.emissionStage = EmissionStage::Assembly;
        options.jobs = jobs;

        DriverContext ctx(options);
        if (!ctx.initialize())
            return {};
        MirModuleLoader loader;
        if (!loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()))
            return {};

        CompilationPipeline pipeline(ctx);
        if (!pipeline.runPipeline())
            return {};
        return pipeline.dumpAssembly();
    };

    struct Case
    {
        std::string triple;
        OptimizationLevel opt;
        EzCore::Debug::DebugLevel dbg;
    };
    const Case cases[] = {
        { "x86_64-unknown-linux-gnu", OptimizationLevel::O0, EzCore::Debug::DebugLevel::None },
        { "x86_64-unknown-linux-gnu", OptimizationLevel::O2, EzCore::Debug::DebugLevel::None },
        { "x86_64-unknown-linux-gnu", OptimizationLevel::O2, EzCore::Debug::DebugLevel::Full },
        { "x86_64-windows-msvc", OptimizationLevel::O0, EzCore::Debug::DebugLevel::None },
    };

    for (const auto &c : cases)
    {
        std::string asmJ1 = compileWith(c.triple, c.opt, c.dbg, 1);
        std::string asmJ4 = compileWith(c.triple, c.opt, c.dbg, 4);
        ASSERT_FALSE(asmJ1.empty());
        EXPECT_EQ(asmJ1, asmJ4) << "Non-deterministic output for " << c.triple;
    }

    std::filesystem::remove(cPath);
}

// Verifies parallel pipeline handles verification failures gracefully without races or crashes.
TEST_F(EzCompilerTestSuite, TestParallelPipelineErrorPathDeterminism)
{
    const std::string mirPath = "test_parallel_error_path.mir";
    if (std::filesystem::exists(mirPath))
    {
        std::filesystem::remove(mirPath);
    }

    // %bad has a type/size mismatch (i32 vs i64) to trigger input verification failure in parallel.
    std::string_view mirContent = R"mir(
fn @ok_fn1(i64 %a) -> i64 {
entry:
    %r = ADD i64 %a, 1;
    RET i64 %r;
}

fn @bad_fn(i32 %a) -> i64 {
entry:
    %r = ADD i64 %a, 1;
    RET i64 %r;
}

fn @ok_fn2(i64 %b) -> i64 {
entry:
    %r = MUL i64 %b, 2;
    RET i64 %r;
}
)mir";

    {
        std::ofstream out(mirPath);
        out << mirContent;
    }

    for (size_t jobs : { 1u, 4u })
    {
        CommandLineOptions options;
        options.inputFilePath = mirPath;
        options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
        options.optLevel = OptimizationLevel::O0;
        options.emissionStage = EmissionStage::Assembly;
        options.jobs = jobs;

        DriverContext ctx(options);
        ASSERT_TRUE(ctx.initialize());
        ASSERT_TRUE(MirModuleLoader::loadMirFile(ctx, mirPath, *ctx.getBuilderContext()));

        CompilationPipeline pipeline(ctx);
        EXPECT_FALSE(pipeline.runPipeline());
    }

    std::filesystem::remove(mirPath);
}

// Verifies middle-end GVN/LICM/CFG-simplify/AA determinism across -O1/-O2/-Os and -j 1 vs -j 2.
TEST_F(EzCompilerTestSuite, TestMiddleEndOptLevelsDeterminism)
{
    const std::string cPath = "test_middle_end_det.c";
    {
        std::ofstream out(cPath);
        out << R"c(
int mutate(int *p) { *p = 77; return *p; }
int compute(int n, int d, int cond) {
    int arr[4] = { 10, 20, 30, 40 };
    int esc = n + 5;
    int no_esc = n + 10;
    int neg = -5;
    int *p = cond ? &arr[0] : &arr[1];
    *p = 99;
    mutate(&esc);
    int acc = esc + no_esc + neg + arr[0] + arr[1];
    for (int i = 0; i < n; ++i) {
        int inv = (n * 3) + 7;
        if (d != 0) acc += 100 / d;
        acc += inv + i;
    }
    return acc;
}
)c";
    }

    auto compileAsm = [&](const char *triple, OptimizationLevel opt, size_t jobs) -> std::string
    {
        CommandLineOptions options;
        options.inputFilePath = cPath;
        options.target = EzCore::TargetTriple::parse(triple);
        options.optLevel = opt;
        options.emissionStage = EmissionStage::Assembly;
        options.jobs = jobs;

        DriverContext ctx(options);
        if (!ctx.initialize())
            return {};
        MirModuleLoader loader;
        if (!loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()))
            return {};

        CompilationPipeline pipeline(ctx);
        if (!pipeline.runPipeline())
            return {};
        return pipeline.dumpAssembly();
    };

    for (OptimizationLevel opt : { OptimizationLevel::O1, OptimizationLevel::O2, OptimizationLevel::Os })
    {
        for (const char *triple : { "x86_64-unknown-linux-gnu", "x86_64-pc-windows-msvc" })
        {
            std::string asm1 = compileAsm(triple, opt, 1);
            std::string asm2 = compileAsm(triple, opt, 2);
            ASSERT_FALSE(asm1.empty()) << "Empty assembly for " << triple;
            EXPECT_EQ(asm1, asm2) << "Non-deterministic middle-end output for " << triple;
        }
    }

    std::filesystem::remove(cPath);
}

TEST_F(EzCompilerTestSuite, TestX86SibAddressingEndToEndAndRemat)
{
    const std::string cPath = "test_sib_e2e_m3.c";
    {
        std::ofstream out(cPath);
        out << R"c(
long long read_scaled_i64(const long long *arr, long long i) {
    return arr[i + 3];
}
int read_scaled_i32(const int *arr, long long i) {
    return arr[i * 2 - 1];
}
long long high_pressure_remat(long long *buf, long long idx, long long seed) {
    long long c1 = 0x11111111LL, c2 = 0x22222222LL, c3 = 0x33333333LL, c4 = 0x44444444LL;
    long long v0 = seed + 1, v1 = seed + 2, v2 = seed + 3, v3 = seed + 4;
    long long v4 = seed + 5, v5 = seed + 6, v6 = seed + 7, v7 = seed + 8;
    long long v8 = seed + 9, v9 = seed + 10, v10 = seed + 11, v11 = seed + 12;
    long long v12 = seed + 13, v13 = seed + 14, v14 = seed + 15, v15 = seed + 16;
    long long x = buf[idx + 1];
    buf[idx + 1] = x + c1;
    return c1 + c2 + c3 + c4 + v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 +
           v8 + v9 + v10 + v11 + v12 + v13 + v14 + v15 + x;
}
)c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O2;
    options.emissionStage = EmissionStage::Assembly;
    options.jobs = 1;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());
    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    ASSERT_TRUE(pipeline.runPipeline());
    std::string asmText = pipeline.dumpAssembly();
    ASSERT_FALSE(asmText.empty());

    // Verify pointer ADD was folded into LOAD64/LOAD32 SIB addressing in read_scaled_i64/read_scaled_i32
    auto pos64 = asmText.find("read_scaled_i64:");
    ASSERT_NE(pos64, std::string::npos);
    auto ret64 = asmText.find("RET", pos64);
    ASSERT_NE(ret64, std::string::npos);
    std::string fn64 = asmText.substr(pos64, ret64 - pos64);
    EXPECT_EQ(fn64.find("ADD64rr"), std::string::npos)
            << "Expected pointer ADD64rr to fold into SIB LOAD64:\n"
            << fn64;
    EXPECT_NE(fn64.find("LOAD64"), std::string::npos);

    auto pos32 = asmText.find("read_scaled_i32:");
    ASSERT_NE(pos32, std::string::npos);
    auto ret32 = asmText.find("RET", pos32);
    ASSERT_NE(ret32, std::string::npos);
    std::string fn32 = asmText.substr(pos32, ret32 - pos32);
    EXPECT_EQ(fn32.find("ADD64rr"), std::string::npos)
            << "Expected pointer ADD64rr to fold into SIB LOAD32:\n"
            << fn32;
    EXPECT_NE(fn32.find("LOAD32"), std::string::npos);

    std::filesystem::remove(cPath);
}
