#include "EzCompilerTestSuite.h"
#include "FrontendAdapter.h"
#include "CompilationPipeline.h"
#include "EmissionEngine.h"
#include "Block/MirBlock.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Type/MirType.h"
#include <fstream>
#include <filesystem>
#include <vector>

using namespace EzCompiler;

class CFrontendEndToEndTest : public EzCompilerTestSuite
{
  protected:
    void TearDown() override
    {
        for (const auto &p : m_cleanupPaths)
        {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
        EzCompilerTestSuite::TearDown();
    }

    void registerCleanup(const std::string &path)
    {
        m_cleanupPaths.push_back(path);
    }

  private:
    std::vector<std::string> m_cleanupPaths;
};

// Tests full end-to-end compilation of a .c source file to an ELF64 object file.
TEST_F(CFrontendEndToEndTest, TestFullCompilationCSourceToElf64)
{
    const std::string cPath = "test_c_source.c";
    const std::string outPath = "test_c_elf.o";
    registerCleanup(cPath);
    registerCleanup(outPath);

    {
        std::ofstream out(cPath);
        out << "int main() { return 42; }\n";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.outputFilePath = outPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O0;
    options.emissionStage = EmissionStage::Object;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    EmissionEngine emitter(ctx);
    EXPECT_TRUE(emitter.emitModule(*ctx.getBuilderContext(), outPath));

    ASSERT_TRUE(std::filesystem::exists(outPath));
    uintmax_t fileSize = std::filesystem::file_size(outPath);
    ASSERT_GE(fileSize, 64u);

    std::ifstream inFile(outPath, std::ios::binary);
    ASSERT_TRUE(inFile.is_open());

    std::vector<uint8_t> header(64);
    inFile.read(reinterpret_cast<char *>(header.data()), 64);
    inFile.close();

    // Verify ELF header
    EXPECT_EQ(header[0], 0x7F);
    EXPECT_EQ(header[1], 'E');
    EXPECT_EQ(header[2], 'L');
    EXPECT_EQ(header[3], 'F');
    EXPECT_EQ(header[4], 2); // 64-bit
    EXPECT_EQ(header[5], 1); // Little-endian
}

// Tests full end-to-end compilation of a .c source file to a COFF object file for Windows.
TEST_F(CFrontendEndToEndTest, TestFullCompilationCSourceToCoff)
{
    const std::string cPath = "test_c_calc.c";
    const std::string outPath = "test_c_coff.obj";
    registerCleanup(cPath);
    registerCleanup(outPath);

    {
        std::ofstream out(cPath);
        out << R"c(
            int calc(int a, int b) {
                int res = (a + b) * 2;
                return res;
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.outputFilePath = outPath;
    options.target = EzCore::TargetTriple::parse("x86_64-pc-windows-msvc");
    options.optLevel = OptimizationLevel::O0;
    options.emissionStage = EmissionStage::Object;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    EmissionEngine emitter(ctx);
    EXPECT_TRUE(emitter.emitModule(*ctx.getBuilderContext(), outPath));

    ASSERT_TRUE(std::filesystem::exists(outPath));
    uintmax_t fileSize = std::filesystem::file_size(outPath);
    ASSERT_GE(fileSize, 20u);

    std::ifstream inFile(outPath, std::ios::binary);
    ASSERT_TRUE(inFile.is_open());

    std::vector<uint8_t> header(20);
    inFile.read(reinterpret_cast<char *>(header.data()), 20);
    inFile.close();

    uint16_t machine = 0;
    std::memcpy(&machine, &header[0], 2);
    EXPECT_EQ(machine, 0x8664); // IMAGE_FILE_MACHINE_AMD64
}

// Tests C compilation with preprocessor includes (-I) and macro definitions (-D).
TEST_F(CFrontendEndToEndTest, TestCSourceWithPreprocessorMacrosAndIncludes)
{
    const std::string incDir = "test_c_inc_dir";
    const std::string headerPath = incDir + "/test_header.h";
    const std::string cPath = "test_macro.c";
    const std::string outPath = "test_macro.o";

    std::error_code ec;
    std::filesystem::create_directories(incDir, ec);

    registerCleanup(cPath);
    registerCleanup(outPath);
    registerCleanup(headerPath);
    registerCleanup(incDir);

    {
        std::ofstream hOut(headerPath);
        hOut << "#define HEADER_CONST 5\n";
    }

    {
        std::ofstream cOut(cPath);
        cOut << R"c(
            #include "test_header.h"
            #ifndef MULTIPLIER
            #define MULTIPLIER 1
            #endif

            int compute(int x) {
                return (x + HEADER_CONST) * MULTIPLIER;
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.outputFilePath = outPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.includePaths.push_back(incDir);
    options.macroDefines.push_back("MULTIPLIER=10");
    options.emissionStage = EmissionStage::Assembly;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    std::string asmOutput = pipeline.dumpAssembly();
    EXPECT_FALSE(asmOutput.empty());
    EXPECT_NE(asmOutput.find("compute"), std::string::npos);
}

// Tests C loops and conditionals through full O2 optimization pipeline.
TEST_F(CFrontendEndToEndTest, TestCSourceLoopsAndOptimizationO2)
{
    const std::string cPath = "test_fib.c";
    registerCleanup(cPath);

    {
        std::ofstream out(cPath);
        out << R"c(
            int fib(int n) {
                int a = 0;
                int b = 1;
                for (int i = 0; i < n; i = i + 1) {
                    int c = a + b;
                    a = b;
                    b = c;
                }
                return a;
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O2;
    options.emissionStage = EmissionStage::Assembly;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    std::string asmOutput = pipeline.dumpAssembly();
    EXPECT_FALSE(asmOutput.empty());
    EXPECT_NE(asmOutput.find("fib"), std::string::npos);
}

// Tests full end-to-end compilation of a C source file including freestanding headers to ELF64 object.
TEST_F(CFrontendEndToEndTest, TestFreestandingHeadersEndToEndToElf)
{
    const std::string cPath = "test_freestanding_elf.c";
    const std::string outPath = "test_freestanding_elf.o";
    registerCleanup(cPath);
    registerCleanup(outPath);

    {
        std::ofstream out(cPath);
        out << R"c(
            #include <stdint.h>
            #include <stddef.h>
            #include <stdbool.h>
            #include <limits.h>

            uint32_t process_stream(const uint8_t *buffer, size_t len) {
                if (buffer == NULL || len == 0)
                    return 0;

                uint32_t checksum = 0;
                for (size_t i = 0; i < len; i = i + 1) {
                    checksum = checksum + (uint32_t)buffer[i];
                }
                return checksum;
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.outputFilePath = outPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O1;
    options.emissionStage = EmissionStage::Object;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    EmissionEngine emitter(ctx);
    EXPECT_TRUE(emitter.emitModule(*ctx.getBuilderContext(), outPath));

    ASSERT_TRUE(std::filesystem::exists(outPath));
    uintmax_t fileSize = std::filesystem::file_size(outPath);
    ASSERT_GE(fileSize, 64u);

    std::ifstream inFile(outPath, std::ios::binary);
    ASSERT_TRUE(inFile.is_open());

    std::vector<uint8_t> header(64);
    inFile.read(reinterpret_cast<char *>(header.data()), 64);
    inFile.close();

    // Verify ELF header
    EXPECT_EQ(header[0], 0x7F);
    EXPECT_EQ(header[1], 'E');
    EXPECT_EQ(header[2], 'L');
    EXPECT_EQ(header[3], 'F');
    EXPECT_EQ(header[4], 2); // 64-bit
    EXPECT_EQ(header[5], 1); // Little-endian
}
// Tests full end-to-end compilation of a hosted C source file including C11 stdio/stdlib/string to an ELF64 object file.
TEST_F(CFrontendEndToEndTest, TestFullCompilationHostedCSourceToElf64)
{
    const std::string cPath = "test_hosted_elf.c";
    const std::string outPath = "test_hosted_elf.o";
    registerCleanup(cPath);
    registerCleanup(outPath);

    {
        std::ofstream out(cPath);
        out << R"c(
            #include <stdio.h>
            #include <stdlib.h>
            #include <string.h>

            int run_demo(const char *msg) {
                if (msg == NULL)
                    return -1;
                size_t len = strlen(msg);
                char *buf = (char *)malloc(len + 1);
                if (buf == NULL)
                    return -2;
                memcpy(buf, msg, len);
                buf[len] = '\0';
                int res = puts(buf);
                free(buf);
                return res;
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.outputFilePath = outPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O1;
    options.emissionStage = EmissionStage::Object;
    options.freestanding = false;
    options.noStdLib = false;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    EmissionEngine emitter(ctx);
    EXPECT_TRUE(emitter.emitModule(*ctx.getBuilderContext(), outPath));

    ASSERT_TRUE(std::filesystem::exists(outPath));
    uintmax_t fileSize = std::filesystem::file_size(outPath);
    ASSERT_GE(fileSize, 64u);

    std::ifstream inFile(outPath, std::ios::binary);
    ASSERT_TRUE(inFile.is_open());

    std::vector<uint8_t> header(64);
    inFile.read(reinterpret_cast<char *>(header.data()), 64);
    inFile.close();

    // Verify ELF header
    EXPECT_EQ(header[0], 0x7F);
    EXPECT_EQ(header[1], 'E');
    EXPECT_EQ(header[2], 'L');
    EXPECT_EQ(header[3], 'F');
    EXPECT_EQ(header[4], 2); // 64-bit
    EXPECT_EQ(header[5], 1); // Little-endian
}

// Tests full end-to-end compilation of a hosted C source file including C11 stdio/stdlib/string to a COFF object file.
TEST_F(CFrontendEndToEndTest, TestFullCompilationHostedCSourceToCoff)
{
    const std::string cPath = "test_hosted_coff.c";
    const std::string outPath = "test_hosted_coff.obj";
    registerCleanup(cPath);
    registerCleanup(outPath);

    {
        std::ofstream out(cPath);
        out << R"c(
            #include <stdio.h>
            #include <stdlib.h>
            #include <string.h>

            int run_coff_demo(const char *msg) {
                if (msg == NULL)
                    return -1;
                size_t len = strlen(msg);
                char *buf = (char *)malloc(len + 1);
                if (buf == NULL)
                    return -2;
                memcpy(buf, msg, len);
                buf[len] = '\0';
                int res = puts(buf);
                free(buf);
                return res;
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.outputFilePath = outPath;
    options.target = EzCore::TargetTriple::parse("x86_64-pc-windows-coff");
    options.optLevel = OptimizationLevel::O1;
    options.emissionStage = EmissionStage::Object;
    options.freestanding = false;
    options.noStdLib = false;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    EmissionEngine emitter(ctx);
    EXPECT_TRUE(emitter.emitModule(*ctx.getBuilderContext(), outPath));

    ASSERT_TRUE(std::filesystem::exists(outPath));
    uintmax_t fileSize = std::filesystem::file_size(outPath);
    ASSERT_GE(fileSize, 20u);

    std::ifstream inFile(outPath, std::ios::binary);
    ASSERT_TRUE(inFile.is_open());

    uint16_t machine = 0;
    inFile.read(reinterpret_cast<char *>(&machine), sizeof(machine));
    inFile.close();

    // Verify AMD64 COFF machine type (0x8664)
    EXPECT_EQ(machine, 0x8664);
}


// Tests full end-to-end compilation of hosted C11 + musl features (snprintf, strtol, errno, ctype, argc/argv) to ELF64.
TEST_F(CFrontendEndToEndTest, TestFullCompilationHostedMuslFeaturesToElf64)
{
    const std::string cPath = "test_hosted_musl_elf.c";
    const std::string outPath = "test_hosted_musl_elf.o";
    registerCleanup(cPath);
    registerCleanup(outPath);

    {
        std::ofstream out(cPath);
        out << R"c(
            #include <ctype.h>
            #include <errno.h>
            #include <inttypes.h>
            #include <stdio.h>
            #include <stdlib.h>
            #include <string.h>

            int main(int argc, char **argv) {
                errno = 0;
                char *endp = NULL;
                long val = strtol("1234", &endp, 10);
                char buf[64];
                snprintf(buf, sizeof(buf), "argc=%d val=%ld ch=%c", argc, val, toupper('z'));
                if (argv && argv[0]) {
                    puts(buf);
                }
                return errno != 0;
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.outputFilePath = outPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O1;
    options.emissionStage = EmissionStage::Object;
    options.freestanding = false;
    options.noStdLib = false;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    CompilationPipeline pipeline(ctx);
    EXPECT_TRUE(pipeline.runPipeline());

    EmissionEngine emitter(ctx);
    EXPECT_TRUE(emitter.emitModule(*ctx.getBuilderContext(), outPath));

    ASSERT_TRUE(std::filesystem::exists(outPath));
    ASSERT_GE(std::filesystem::file_size(outPath), 64u);

    std::ifstream inFile(outPath, std::ios::binary);
    ASSERT_TRUE(inFile.is_open());
    std::vector<uint8_t> header(64);
    inFile.read(reinterpret_cast<char *>(header.data()), 64);
    inFile.close();

    EXPECT_EQ(header[0], 0x7F);
    EXPECT_EQ(header[1], 'E');
    EXPECT_EQ(header[2], 'L');
    EXPECT_EQ(header[3], 'F');
    EXPECT_EQ(header[4], 2);
    EXPECT_EQ(header[5], 1);
}

TEST_F(CFrontendEndToEndTest, CFrontendNativeStructAndDynamicAllocsMir)
{
    const std::string cPath = "test_struct_vla_mir.c";
    registerCleanup(cPath);

    {
        std::ofstream out(cPath);
        out << R"c(
            struct Node {
                struct Node *next;
                int val;
            };

            int sum_nodes(struct Node *head, int n) {
                struct Node local = { head, n };
                char vla[n];
                vla[0] = (char)local.val;
                return local.val + vla[0];
            }
        )c";
    }

    CommandLineOptions options;
    options.inputFilePath = cPath;
    options.target = EzCore::TargetTriple::parse("x86_64-unknown-linux-gnu");
    options.optLevel = OptimizationLevel::O0;
    options.freestanding = true;
    options.noStdLib = true;

    DriverContext ctx(options);
    ASSERT_TRUE(ctx.initialize());

    MirModuleLoader loader;
    ASSERT_TRUE(loader.compileSourceToMir(ctx, cPath, *ctx.getBuilderContext()));

    auto *mirCtx = ctx.getBuilderContext();
    MirFunction *fn = nullptr;
    for (MirFunction *f : mirCtx->getFunctions())
    {
        if (f && f->getName() == "sum_nodes")
        {
            fn = f;
            break;
        }
    }
    ASSERT_NE(fn, nullptr);
    ASSERT_NE(fn->getAnalysisData(), nullptr);
    EXPECT_TRUE(fn->getAnalysisData()->m_hasDynamicAllocs);

    bool sawStructStackObj = false;
    if (fn->getStackFrame())
    {
        for (const auto *obj : fn->getStackFrame()->getObjects())
        {
            if (obj && obj->m_type && obj->m_type->isStruct())
            {
                sawStructStackObj = true;
                EXPECT_EQ(obj->m_type->getMemberCount(), 2u);
                EXPECT_EQ(obj->m_type->getMemberOffset(0), 0u);
                EXPECT_EQ(obj->m_type->getMemberOffset(1), 8u);
                EXPECT_EQ(obj->m_type->getTotalSizeInBits(), 16u * 8u);
            }
        }
    }
    EXPECT_TRUE(sawStructStackObj);

    bool sawDAlloc = false;
    for (MirBlock *b : fn->getBlocks())
    {
        for (MirInstruction *inst : b->getInstructions())
        {
            if (inst && std::string_view(inst->getOpCodeName()) == "DALLOC")
            {
                sawDAlloc = true;
            }
        }
    }
    EXPECT_TRUE(sawDAlloc);
}
