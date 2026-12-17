#include "EzCompilerCommon.h"
#include "CommandLineOptions.h"
#include "DriverContext.h"
#include "FrontendAdapter.h"
#include "CompilationPipeline.h"
#include "EmissionEngine.h"
#include "ProtectorRuntimeBuilder.h"
#include "CliExitCode.h"
#include "EzTargetsX86_64Registration.h"
#include "EzTargetsRiscV64Registration.h"

#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>

namespace
{

/**
 * Runs the compiler driver. Returns 0 on success, 1 for user/compilation errors and 2 for an
 * unexpected fatal exception (aligned with the EzDSL CLI entry point).
 */
int runCompiler(int argc, char **argv)
{
    // Register the target factories available to this executable before resolving a triple.
    EzTargets::X86_64::registerTarget();
    EzTargets::RiscV64::registerTarget();

    EzCompiler::CommandLineParser parser;
    EzCompiler::CommandLineOptions options;
    std::string err;

    // An empty error on parse failure means help/version was handled successfully.
    if (!parser.parse(argc, argv, options, err))
    {
        if (!err.empty())
        {
            std::cerr << "error: " << err << "\n";
            return EzCli::kError;
        }
        return EzCli::kSuccess;
    }

    // Set up allocators, diagnostics and target descriptors for the chosen triple.
    EzCompiler::DriverContext ctx(options);
    if (!ctx.initialize())
    {
        std::cerr << "error: failed to initialize compiler target for " << options.target.toString() << "\n";
        return EzCli::kError;
    }

    // Initialize compilation pipeline early so telemetry records frontend diagnostics as well.
    EzCompiler::CompilationPipeline pipeline(ctx);

    // Translate the input into generic MIR.
    EzCompiler::MirModuleLoader loader;
    if (!loader.compileSourceToMir(ctx, options.inputFilePath, *ctx.getBuilderContext()))
    {
        pipeline.writeTelemetryIfRequested();
        return EzCli::kError;
    }

    // Run the middle-end and backend pass pipeline.
    const auto pipeStart = std::chrono::steady_clock::now();
    if (!pipeline.runPipeline())
    {
        return EzCli::kError;
    }
    const auto pipeEnd = std::chrono::steady_clock::now();
    if (options.timePasses)
    {
        const double ms = std::chrono::duration<double, std::milli>(pipeEnd - pipeStart).count();
        std::cerr << "Phase: CompilationPipeline::runPipeline : " << ms << " ms\n";
    }

    // Inspection gates
    if (options.emissionStage == EzCompiler::EmissionStage::GenericMir ||
        options.emissionStage == EzCompiler::EmissionStage::LegalizedMir ||
        options.emissionStage == EzCompiler::EmissionStage::LoweredMir)
    {
        std::cout << pipeline.dumpCurrentMir();
        return EzCli::kSuccess;
    }

    if (options.emissionStage == EzCompiler::EmissionStage::Assembly)
    {
        std::cout << pipeline.dumpAssembly();
        return EzCli::kSuccess;
    }

    const bool ezprotActive = options.ezprotDebug || !options.ezprotProfile.empty();
    if (ezprotActive)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path tempDir = fs::temp_directory_path(ec) / ("ezc_prot_" + std::to_string(std::hash<std::string>{}(options.outputFilePath)));
        fs::create_directories(tempDir, ec);
        const std::string userObjPath = (tempDir / "user_unit.o").string();

        EzCompiler::EmissionEngine emitter(ctx);
        if (!emitter.emitModule(*ctx.getBuilderContext(), userObjPath))
        {
            fs::remove_all(tempDir, ec);
            return EzCli::kError;
        }

        const bool linked = EzCompiler::ProtectorRuntimeBuilder::compileProtectAndLink(
                options, argc > 0 && argv[0] ? argv[0] : "", userObjPath, tempDir.string());
        fs::remove_all(tempDir, ec);
        if (!linked)
        {
            return EzCli::kError;
        }
    }
    else
    {
        // Default: emit object file
        const auto emitStart = std::chrono::steady_clock::now();
        EzCompiler::EmissionEngine emitter(ctx);
        if (!emitter.emitModule(*ctx.getBuilderContext(), options.outputFilePath))
        {
            return EzCli::kError;
        }
        const auto emitEnd = std::chrono::steady_clock::now();
        if (options.timePasses)
        {
            const double ms = std::chrono::duration<double, std::milli>(emitEnd - emitStart).count();
            std::cerr << "Phase: EmissionEngine::emitModule : " << ms << " ms\n";
        }
    }

    pipeline.writeTelemetryIfRequested();

    return EzCli::kSuccess;
}

} // namespace

int main(int argc, char **argv)
{
    try
    {
        return runCompiler(argc, argv);
    }
    catch (const std::exception &ex)
    {
        // Contract-violating paths (e.g. an instruction the emitter cannot encode) surface here.
        std::cerr << "Fatal Exception: " << ex.what() << "\n";
        return EzCli::kFatalException;
    }
}
