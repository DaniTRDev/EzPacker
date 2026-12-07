#include "EzCompilerTestSuite.h"
#include "CFrontend/CFrontendAdapter.h"
#include "DriverContext.h"
#include "Builder/MirBuilderContext.h"
#include "Block/MirBlock.h"
#include "Function/MirFunction.h"
#include "GlobalVar/MirGlobalVar.h"
#include "MirPasses/Passes/MirVerifierPass.h"
#include "Type/MirTypeTable.h"
#include <memory>

using namespace EzCompiler;

class CFrontendAdapterTest : public EzCompilerTestSuite
{
  protected:
    std::unique_ptr<DriverContext> createDriverContext()
    {
        CommandLineOptions options;
        options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
        options.optLevel = OptimizationLevel::O0;
        options.emissionStage = EmissionStage::GenericMir;

        auto ctx = std::make_unique<DriverContext>(options);
        EXPECT_TRUE(ctx->initialize());
        return ctx;
    }

    void verifyMir(MirBuilderContext *bCtx)
    {
        MirVerifierPass verifier(bCtx);
        for (auto it = bCtx->getFunctions().begin(); it != bCtx->getFunctions().end(); ++it)
        {
            verifier.run(it, nullptr);
            EXPECT_TRUE(verifier.getResult().isValid());
            EXPECT_EQ(verifier.getResult().m_errorCount, 0u);
        }
    }
};

TEST_F(CFrontendAdapterTest, CompilesSimpleReturn)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = "int main() { return 42; }";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "main.c");
    ASSERT_TRUE(success);

    // Verify MIR function exists
    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    MirFunction *func = bCtx->getFunctions().front();
    ASSERT_NE(func, nullptr);
    EXPECT_EQ(std::string_view(func->getName()), "main");
    EXPECT_EQ(func->getReturnType()->getId(), ctx->getTypeTable()->i32()->getId());
    EXPECT_GT(func->getBlockCount(), 0u);

    // Run MIR Verifier Pass
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesArithmeticAndLocals)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int compute(int a, int b) {
            int x = a + b * 3;
            int y = x / 2 - 1;
            return y;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "compute.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    MirFunction *func = bCtx->getFunctions().front();
    ASSERT_NE(func, nullptr);
    EXPECT_EQ(std::string_view(func->getName()), "compute");
    EXPECT_EQ(func->getParamCount(), 2u);

    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesIfElseAndLoops)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int gcd(int a, int b) {
            while (b != 0) {
                int t = b;
                b = a % b;
                a = t;
            }
            return a;
        }

        int max(int a, int b) {
            if (a > b) {
                return a;
            } else {
                return b;
            }
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "control_flow.c");
    ASSERT_TRUE(success);

    EXPECT_EQ(bCtx->getFunctions().size(), 2u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesGlobalVariablesAndCalls)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int global_val = 123;

        int helper(int x) {
            return x + global_val;
        }

        int caller() {
            global_val = 456;
            return helper(10);
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "globals.c");
    ASSERT_TRUE(success);

    // Verify global variable registration
    bool foundGlobal = false;
    for (MirGlobalVar *gv : bCtx->getGlobalVars())
    {
        if (gv && std::string_view(gv->getName()) == "global_val")
        {
            foundGlobal = true;
            break;
        }
    }
    EXPECT_TRUE(foundGlobal);

    // Verify functions
    EXPECT_EQ(bCtx->getFunctions().size(), 2u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, ReportsSyntaxErrorGracefully)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *badCode = "int invalid( { return ; "; // syntax error

    bool success = adapter.compileStringToMir(*ctx, badCode, *bCtx, "bad.c");
    EXPECT_FALSE(success);
}

TEST_F(CFrontendAdapterTest, CompilesStandaloneKernelWithoutStandardLibrary)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        // Freestanding standalone device driver routine
        struct UartDriver {
            unsigned int rx_fifo;
            unsigned int tx_fifo;
            unsigned int status;
            unsigned int control;
        };

        static unsigned int s_tx_counter = 0;

        int uart_transmit_byte(struct UartDriver *dev, unsigned int byte_val) {
            if (!dev)
                return -1;
            while ((dev->status & 0x01) == 0) {
                // busy wait
            }
            dev->tx_fifo = byte_val & 0xFF;
            s_tx_counter = s_tx_counter + 1;
            return 0;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "uart_driver.c");
    ASSERT_TRUE(success);

    // Verify MIR function generated
    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    MirFunction *func = bCtx->getFunctions().front();
    ASSERT_NE(func, nullptr);
    EXPECT_EQ(std::string_view(func->getName()), "uart_transmit_byte");
    EXPECT_EQ(func->getParamCount(), 2u);

    // Verify static global counter variable
    bool foundCounter = false;
    for (MirGlobalVar *gv : bCtx->getGlobalVars())
    {
        if (gv && std::string_view(gv->getName()) == "s_tx_counter")
        {
            foundCounter = true;
            EXPECT_EQ(gv->getLinkage(), MirLinkage::Internal);
            break;
        }
    }
    EXPECT_TRUE(foundCounter);

    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesFreestandingKernelWithStdintAndStddef)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        #include <stdint.h>
        #include <stddef.h>
        #include <stdbool.h>

        struct PacketHeader {
            uint32_t magic;
            uint16_t length;
            uint16_t sequence;
        };

        static uint32_t s_packet_count = 0;

        bool process_packet(struct PacketHeader *pkt) {
            if (pkt == NULL)
                return false;

            if (pkt->magic == 0xDEADBEEF) {
                s_packet_count = s_packet_count + 1;
                return true;
            }
            return false;
        }

        uint32_t get_total_packets(void) {
            return s_packet_count;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "kernel_net.c");
    ASSERT_TRUE(success);

    // Verify functions
    EXPECT_EQ(bCtx->getFunctions().size(), 2u);

    bool foundProcess = false;
    bool foundGetTotal = false;
    for (MirFunction *fn : bCtx->getFunctions())
    {
        if (fn && std::string_view(fn->getName()) == "process_packet")
            foundProcess = true;
        if (fn && std::string_view(fn->getName()) == "get_total_packets")
            foundGetTotal = true;
    }
    EXPECT_TRUE(foundProcess);
    EXPECT_TRUE(foundGetTotal);

    // Verify global variable s_packet_count
    bool foundGlobal = false;
    for (MirGlobalVar *gv : bCtx->getGlobalVars())
    {
        if (gv && std::string_view(gv->getName()) == "s_packet_count")
        {
            foundGlobal = true;
            EXPECT_EQ(gv->getLinkage(), MirLinkage::Internal);
            break;
        }
    }
    EXPECT_TRUE(foundGlobal);

    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesSwitchCaseWithDefaultAndRanges)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int test_switch(int x) {
            int res = 0;
            switch (x) {
                case 1:
                    res = 10;
                    break;
                case 2 ... 5:
                    res = 20;
                    break;
                case 10:
                    res = 30;
                default:
                    res = res + 5;
                    break;
            }
            return res;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "switch.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    MirFunction *func = bCtx->getFunctions().front();
    ASSERT_NE(func, nullptr);
    EXPECT_GT(func->getBlockCount(), 4u);

    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesGotoAndLabels)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int test_goto(int n) {
            int sum = 0;
            int i = 0;
        loop_start:
            if (i >= n)
                goto loop_end;
            sum = sum + i;
            i = i + 1;
            goto loop_start;
        loop_end:
            return sum;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "goto.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    MirFunction *func = bCtx->getFunctions().front();
    ASSERT_NE(func, nullptr);

    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesLabelsAsValuesAndComputedGoto)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int test_computed_goto(int op) {
            void *dispatch_table[2];
            dispatch_table[0] = &&do_add;
            dispatch_table[1] = &&do_sub;
            int val = 10;
            if (op == 0)
                goto *dispatch_table[0];
            else
                goto *dispatch_table[1];

        do_add:
            val = val + 5;
            return val;

        do_sub:
            val = val - 5;
            return val;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "computed_goto.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    MirFunction *func = bCtx->getFunctions().front();
    ASSERT_NE(func, nullptr);

    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesVariableLengthArraysAndAlloca)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int test_vla(int n) {
            int arr[n];
            for (int i = 0; i < n; i = i + 1) {
                arr[i] = i * 2;
            }
            return arr[0] + arr[n - 1];
        }

        void *test_alloca(int sz) {
            return __builtin_alloca(sz);
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "vla.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 2u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesStructPartialInitializerMemzero)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        struct LargeBuffer {
            int a;
            int b;
            int c;
            int d;
        };

        int test_init_memzero() {
            struct LargeBuffer buf = { 42 };
            return buf.a + buf.b;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "memzero.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesInlineAssemblyAndSystemInstructions)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        void test_system_ops(void) {
            __asm__("nop");
            __asm__("pause");
            __asm__("cli");
            __asm__("sti");
            __asm__("syscall");
            __asm__("hlt");
            __asm__("wbinvd");
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "system_asm.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 1u);
    MirFunction *fn = bCtx->getFunctions().front();
    ASSERT_NE(fn, nullptr);
    ASSERT_NE(fn->getEntryPoint(), nullptr);
    EXPECT_GT(fn->getEntryPoint()->getInstrCount(), 5u);

    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, ReportsErrorOnUnrecognizedInlineAssembly)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *badCode = R"c(
        void test_bad_asm(void) {
            __asm__("this_is_an_invalid_instruction_xyz");
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, badCode, *bCtx, "bad_asm.c");
    EXPECT_FALSE(success);
}

TEST_F(CFrontendAdapterTest, CompilesAtomicCompareAndSwapAndExchange)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int test_cas(int *ptr, int expected, int desired) {
            int old_val = expected;
            if (__builtin_compare_and_swap(ptr, &old_val, desired)) {
                return 1;
            }
            return 0;
        }

        int test_exchange(int *ptr, int new_val) {
            return __builtin_atomic_exchange(ptr, new_val);
        }

        int test_atomic_type(_Atomic int *counter) {
            *counter += 1;
            return *counter;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "atomics.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 3u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesBitfieldMemberAccessAndAssignment)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        struct Flags {
            unsigned int is_ready : 1;
            unsigned int mode : 3;
            int priority : 4;
            unsigned int tag : 8;
        };

        int test_bitfields(struct Flags *f) {
            f->is_ready = 1;
            f->mode = 5;
            f->priority = -2;
            int r = f->is_ready + f->mode + f->priority;
            return r;
        }

        int test_local_bitfields(void) {
            struct Flags f;
            f.is_ready = 0;
            f.mode = 7;
            f.priority = 3;
            return f.mode + f.priority;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "bitfields.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 2u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesIndirectFunctionCallsAndPointers)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int add_fn(int a, int b) {
            return a + b;
        }

        int test_func_ptr(int x, int y) {
            int (*fp)(int, int) = add_fn;
            return fp(x, y);
        }

        int test_indirect_call_deref(int x, int y) {
            int (*fp)(int, int) = &add_fn;
            return (*fp)(x, y);
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "func_ptr.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 3u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesFloatingPointAndNumericConversions)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        float test_int_to_float(int x) {
            return (float)x;
        }

        double test_float_to_double(float f) {
            return (double)f;
        }

        int test_double_to_int(double d) {
            return (int)d;
        }

        _Bool test_float_to_bool(float f) {
            return (_Bool)f;
        }

        float test_float_constants(void) {
            float a = (float)42;
            double b = (double)3.14f;
            int c = (int)9.99;
            return a + (float)b + (float)c;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "conversions.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 5u);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesFullCFrontendAstCoverage)
{
    auto ctx = createDriverContext();
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        int test_stmt_expr(int x) {
            int y = ({ int a = x * 2; int b = a + 3; b * 2; });
            return y;
        }

        int test_do_while(int n) {
            int sum = 0;
            int i = 0;
            do {
                sum += i;
                i++;
            } while (i < n);
            return sum;
        }

        int test_logical_and_or(int a, int b) {
            if ((a > 0 && b > 0) || (a < 0 && b < 0)) {
                return 1;
            }
            return 0;
        }

        int test_ternary_and_comma(int a, int b) {
            int x = (a++, (b > a) ? (b - a) : (a - b));
            return x;
        }

        int test_unary_ops(int a) {
            int neg = -a;
            int bitnot = ~a;
            int lognot = !a;
            ; // null statement
            return neg + bitnot + lognot;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "ast_coverage.c");
    ASSERT_TRUE(success);

    ASSERT_EQ(bCtx->getFunctions().size(), 5u);
    verifyMir(bCtx);
}
TEST_F(CFrontendAdapterTest, CompilesHostedStandardLibraryFunctions)
{
    CommandLineOptions options;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O0;
    options.emissionStage = EmissionStage::GenericMir;
    options.freestanding = false;
    options.noStdLib = false;

    auto ctx = std::make_unique<DriverContext>(options);
    ASSERT_TRUE(ctx->initialize());
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>

        int test_hosted_runtime(const char *msg) {
            size_t len = strlen(msg);
            char *buf = (char *)malloc(len + 1);
            if (!buf) {
                return -1;
            }
            strcpy(buf, msg);
            printf("Hosted output: %s\n", buf);
            free(buf);
            return 0;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "hosted_runtime.c");
    ASSERT_TRUE(success);

    // Verify test_hosted_runtime exists and functions from headers are lowered
    bool foundTestFn = false;
    for (auto *fn : bCtx->getFunctions())
    {
        if (std::string_view(fn->getName()) == "test_hosted_runtime")
        {
            foundTestFn = true;
            EXPECT_GT(fn->getBlockCount(), 0u);
        }
    }
    EXPECT_TRUE(foundTestFn);
    verifyMir(bCtx);
}

TEST_F(CFrontendAdapterTest, CompilesHostedHeadersCoverage)
{
    CommandLineOptions options;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O0;
    options.emissionStage = EmissionStage::GenericMir;
    options.freestanding = false;
    options.noStdLib = false;

    auto ctx = std::make_unique<DriverContext>(options);
    ASSERT_TRUE(ctx->initialize());
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        #include <assert.h>
        #include <ctype.h>
        #include <errno.h>
        #include <math.h>
        #include <stddef.h>
        #include <stdint.h>
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>
        #include <time.h>

        int run_c11_checks(int x) {
            int is_digit = isdigit(x);
            int is_alpha = isalpha(x);
            time_t t = time(NULL);
            assert(x >= 0);
            return is_digit + is_alpha + (int)t;
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "c11_checks.c");
    ASSERT_TRUE(success);
    verifyMir(bCtx);
}


TEST_F(CFrontendAdapterTest, CompilesHostedMuslPosixAndStdlibCoverage)
{
    CommandLineOptions options;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O0;
    options.emissionStage = EmissionStage::GenericMir;
    options.freestanding = false;
    options.noStdLib = false;

    auto ctx = std::make_unique<DriverContext>(options);
    ASSERT_TRUE(ctx->initialize());
    auto *bCtx = ctx->getBuilderContext();

    CFrontendAdapter adapter;
    const char *code = R"c(
        #include <errno.h>
        #include <inttypes.h>
        #include <stdarg.h>
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>
        #include <unistd.h>
        #include <fcntl.h>

        static void on_cleanup(void) {}

        static int int_cmp(const void *a, const void *b) {
            int va = *(const int *)a;
            int vb = *(const int *)b;
            return (va > vb) - (va < vb);
        }

        static int format_vargs(char *out, size_t sz, const char *fmt, ...) {
            va_list ap;
            va_start(ap, fmt);
            int n = vsnprintf(out, sz, fmt, ap);
            va_end(ap);
            return n;
        }

        int main(int argc, char **argv) {
            atexit(on_cleanup);
            errno = 0;
            char *endp = NULL;
            long parsed = strtol("0x2a", &endp, 0);
            int *arr = (int *)calloc(4, sizeof(int));
            arr = (int *)realloc(arr, 6 * sizeof(int));
            int key = 20;
            void *found = bsearch(&key, arr, 4, sizeof(int), int_cmp);
            memmove(arr + 1, arr, 2 * sizeof(int));
            char buf[64];
            format_vargs(buf, sizeof(buf), "%" PRId64 " %d", (int64_t)parsed, argc);
            pid_t pid = getpid();
            free(arr);
            return (found != NULL) + (int)pid + (argv != NULL ? 0 : 1);
        }
    )c";

    bool success = adapter.compileStringToMir(*ctx, code, *bCtx, "musl_coverage.c");
    ASSERT_TRUE(success);

    bool foundMain = false;
    for (auto *fn : bCtx->getFunctions())
    {
        if (std::string_view(fn->getName()) == "main")
        {
            foundMain = true;
            EXPECT_GT(fn->getBlockCount(), 0u);
        }
    }
    EXPECT_TRUE(foundMain);
    verifyMir(bCtx);
}
