#include "CFrontend/EdgFrontendAdapter.h"
#include "CommandLineOptions.h"
#include "CompilationPipeline.h"
#include "DriverContext.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "GlobalVar/MirGlobalVar.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "EzTargetsX86_64Registration.h"
#include "FrontendAdapter.h"
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

TEST(EdgFrontendTest, CompilesBasicCFunction)
{
    EzTargets::X86_64::registerTarget();
    EzCompiler::CommandLineOptions opts;
    opts.freestanding = true;
    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        int add(int a, int b) {
            return a + b;
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_add.c"));
    EXPECT_FALSE(ctx.getBuilderContext()->getFunctions().empty());
}

TEST(EdgFrontendTest, CompilesCppClassAndVirtualDispatch)
{
    EzTargets::X86_64::registerTarget();
    EzCompiler::CommandLineOptions opts;
    opts.freestanding = true;
    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        struct Base {
            int x;
            virtual int get() const { return x; }
        };
        struct Derived : Base {
            int get() const override { return x + 10; }
        };
        template <typename T>
        T identity(T v) { return v; }

        int test_cpp() {
            Derived d;
            d.x = 32;
            Base *b = &d;
            return identity(b->get());
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_cpp.cpp"));
    EXPECT_FALSE(ctx.getBuilderContext()->getFunctions().empty());
}

TEST(EdgFrontendTest, LowersGnuStatementExpressionAndLogicalOr)
{
    EzTargets::X86_64::registerTarget();
    EzCompiler::CommandLineOptions opts;
    opts.freestanding = true;
    opts.optLevel = EzCompiler::OptimizationLevel::O0;
    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        #define my_min(a,b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a < _b ? _a : _b; })
        unsigned int test_stmt_expr(signed char a, unsigned int b, unsigned int c) {
            unsigned int lhs = (unsigned int)((!((_Bool)a)) || ((_Bool)b));
            return my_min(lhs, c);
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_stmt_expr.c"));

    bool sawCmpUlt = false;
    for (MirFunction *fn : ctx.getBuilderContext()->getFunctions())
    {
        for (MirBlock *bb : fn->getBlocks())
        {
            for (MirInstruction *inst : bb->getInstructions())
            {
                if (inst->getOpCode() == MirInstructionOpCode::CMP_ULT)
                {
                    sawCmpUlt = true;
                }
            }
        }
    }
    EXPECT_TRUE(sawCmpUlt) << "GNU statement expression ({ ... }) result expression was not lowered";

    EzCompiler::CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());
}

TEST(EdgFrontendTest, LowersSmallAndLargeStructReturnsWithSret)
{
    EzTargets::X86_64::registerTarget();
    EzCompiler::CommandLineOptions opts;
    opts.freestanding = true;
    opts.optLevel = EzCompiler::OptimizationLevel::O2;
    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        struct SmallPair { int q; int r; };
        struct BigRes { unsigned long long value; int status; unsigned int pc; };

        struct SmallPair make_small(int a, int b) {
            struct SmallPair p;
            p.q = a / b;
            p.r = a % b;
            return p;
        }
        struct BigRes make_big(unsigned long long v) {
            struct BigRes r;
            r.value = v;
            r.status = 0;
            r.pc = 7;
            return r;
        }
        unsigned long long caller(int x) {
            struct SmallPair s = make_small(x, 3);
            struct BigRes b = make_big((unsigned long long)(s.q + s.r));
            return b.value + (unsigned long long)b.pc;
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_struct_ret.c"));

    EzCompiler::CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());
}

TEST(EdgFrontendTest, SerializesSparseArrayInitRepeatAndLocalAddresses)
{
    EzTargets::X86_64::registerTarget();
    EzCompiler::CommandLineOptions opts;
    opts.freestanding = true;
    opts.optLevel = EzCompiler::OptimizationLevel::O0;
    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        struct Sparse { int arr[8]; };
        struct Sparse g_sparse = { .arr = { [0] = 1, [5] = 25, [7] = 49 } };
        struct Node { struct Node *next; int val; };
        int use_local_ptr(void) {
            struct Node n2 = { 0, 200 };
            struct Node n1 = { &n2, 100 };
            return n1.next->val + g_sparse.arr[5];
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_sparse.c"));

    const MirGlobalVar *gSparse = nullptr;
    for (const MirGlobalVar *gv : ctx.getBuilderContext()->getGlobalVars())
    {
        if (gv && gv->getName() == "g_sparse")
        {
            gSparse = gv;
            break;
        }
    }
    ASSERT_NE(gSparse, nullptr);
    const auto &raw = gSparse->getRawBytes();
    ASSERT_GE(raw.size(), 32u);
    auto readI32 = [&](size_t idx) -> int32_t {
        int32_t v = 0;
        std::memcpy(&v, raw.data() + idx * 4, 4);
        return v;
    };
    EXPECT_EQ(readI32(0), 1);
    EXPECT_EQ(readI32(1), 0);
    EXPECT_EQ(readI32(4), 0);
    EXPECT_EQ(readI32(5), 25);
    EXPECT_EQ(readI32(6), 0);
    EXPECT_EQ(readI32(7), 49);

    EzCompiler::CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());
}

TEST(EdgFrontendTest, LowersBuiltinAllocaToDalloc)
{
    EzTargets::X86_64::registerTarget();
    EzCompiler::CommandLineOptions opts;
    opts.freestanding = true;
    opts.optLevel = EzCompiler::OptimizationLevel::O0;
    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        int use_alloca(int n) {
            char *p = (char *)__builtin_alloca((unsigned long long)n);
            p[0] = 42;
            return (int)p[0];
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_alloca.c"));

    bool sawDalloc = false;
    bool hasDynAllocs = false;
    for (MirFunction *fn : ctx.getBuilderContext()->getFunctions())
    {
        if (fn->getAnalysisData() && fn->getAnalysisData()->m_hasDynamicAllocs)
        {
            hasDynAllocs = true;
        }
        for (MirBlock *bb : fn->getBlocks())
        {
            for (MirInstruction *inst : bb->getInstructions())
            {
                if (inst->getOpCode() == MirInstructionOpCode::DALLOC)
                {
                    sawDalloc = true;
                }
            }
        }
    }
    EXPECT_TRUE(sawDalloc);
    EXPECT_TRUE(hasDynAllocs);

    EzCompiler::CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());
}

TEST(EdgFrontendTest, CppPodClassNamespaceAndConstexpr)
{
    EzCompiler::CommandLineOptions opts;
    opts.inputFilePath = "test_cpp_pod.cpp";
    opts.target = EzCore::TargetTriple::parse("x86_64-pc-windows-coff");
    opts.optLevel = EzCompiler::OptimizationLevel::O1;

    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        namespace math {
            constexpr int kBias = 7;
            class Vec2 {
            public:
                int x;
                int y;
            };
        }
        extern "C" int dot_plus_bias(const math::Vec2 *a, const math::Vec2 *b) {
            return a->x * b->x + a->y * b->y + math::kBias;
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_cpp_pod.cpp"));
    ASSERT_FALSE(ctx.getBuilderContext()->getFunctions().empty());

    EzCompiler::CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());
}

TEST(EdgFrontendTest, CppReferencesAndDefaultArgs)
{
    EzCompiler::CommandLineOptions opts;
    opts.inputFilePath = "test_cpp_refs.cpp";
    opts.target = EzCore::TargetTriple::parse("x86_64-pc-windows-coff");
    opts.optLevel = EzCompiler::OptimizationLevel::O1;

    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    EzCompiler::EdgFrontendAdapter adapter;
    const char *src = R"(
        static void add_inplace(int &dst, int delta = 5) {
            dst += delta;
        }
        extern "C" int bump_value(int v) {
            add_inplace(v);
            add_inplace(v, 10);
            return v;
        }
    )";
    ASSERT_TRUE(adapter.compileStringToMir(ctx, src, *ctx.getBuilderContext(), "test_cpp_refs.cpp"));
    ASSERT_FALSE(ctx.getBuilderContext()->getFunctions().empty());

    EzCompiler::CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());
}

// Regression test for O(N^2) statement line-offset scanning & per-statement path canonicalization
// introduced when mapping EDG statement sequence numbers to SourceManager byte offsets.
TEST(EdgFrontendTest, LargeTranslationUnitStatementLineMappingIsLinearTime)
{
    EzTargets::X86_64::registerTarget();
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "ezc_edg_line_map_regression";
    fs::create_directories(tempDir);
    const fs::path srcPath = tempDir / "large_line_map.c";

    {
        std::ofstream ofs(srcPath, std::ios::binary);
        ASSERT_TRUE(ofs.is_open());
        for (int i = 0; i < 25000; ++i)
        {
            ofs << "/* padding line to push statements deep into file */\n";
        }
        ofs << "int large_acc(int x) {\n";
        for (int i = 0; i < 3000; ++i)
        {
            ofs << "    x += " << (i % 7 + 1) << ";\n";
        }
        ofs << "    return x;\n}\n";
    }

    // Use forward-slash path form to ensure non-canonical Windows path strings do not trigger
    // repeated loadFile()/weakly_canonical() syscalls per statement.
    EzCompiler::CommandLineOptions opts;
    opts.freestanding = true;
    opts.inputFilePath = srcPath.generic_string();
    opts.optLevel = EzCompiler::OptimizationLevel::O0;

    EzCompiler::DriverContext ctx(opts);
    ASSERT_TRUE(ctx.initialize());

    const auto t0 = std::chrono::steady_clock::now();
    EzCompiler::MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, opts.inputFilePath, *ctx.getBuilderContext()));
    const double elapsedMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(elapsedMs, 3000.0) << "EDG statement line mapping regressed to quadratic latency";

    size_t maxLineSeen = 0;
    auto *sm = ctx.getSourceManager();
    ASSERT_NE(sm, nullptr);
    for (MirFunction *fn : ctx.getBuilderContext()->getFunctions())
    {
        for (MirBlock *bb : fn->getBlocks())
        {
            for (MirInstruction *inst : bb->getInstructions())
            {
                if (SourceReference *ref = inst->getSourceRef())
                {
                    if (const SourceLineRange *lr = sm->getReferenceLine(ref))
                    {
                        maxLineSeen = std::max(maxLineSeen, lr->m_lineNumber);
                    }
                }
            }
        }
    }
    EXPECT_GT(maxLineSeen, 27000U);

    std::error_code ec;
    fs::remove_all(tempDir, ec);
}
