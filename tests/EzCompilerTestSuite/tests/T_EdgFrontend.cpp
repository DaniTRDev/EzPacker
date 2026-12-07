#include "CFrontend/EdgFrontendAdapter.h"
#include "CommandLineOptions.h"
#include "DriverContext.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "EzTargetsX86_64Registration.h"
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
