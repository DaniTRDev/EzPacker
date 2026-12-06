#ifndef EZPACKER_COMMAND_LINE_OPTIONS_H
#define EZPACKER_COMMAND_LINE_OPTIONS_H

#include "EzCompilerCommon.h"
#include "TargetTriple.h"
#include "Debug/DebugInfo.h"
#include "Diagnostics/DiagnosticMessage.h"
#include <argparse/argparse.hpp>

namespace EzCompiler
{

/**
 * Compilation pipeline stopping gate determining what stage of output is emitted.
 */
enum class EmissionStage
{
    Object,       ///< Emits native binary object file (.o / .obj) [default].
    Assembly,     ///< Emits human-readable assembly text (.s).
    GenericMir,   ///< Dumps generic SSA MIR post-frontend lowering.
    LegalizedMir, ///< Dumps MIR post-type/opcode legalization.
    LoweredMir    ///< Dumps target-lowered MIR post register allocation and frame lowering.
};

/**
 * Optimization level determining pass pipeline configuration.
 */
enum class OptimizationLevel
{
    O0, ///< No optimization.
    O1, ///< Basic optimizations.
    O2, ///< Full optimization pipeline.
    Os  ///< Optimize primarily for code size.
};

/**
 * Parsed configuration options governing the compilation run.
 */
struct CommandLineOptions
{
    std::string inputFilePath;                            ///< Source/IR file to compile.
    std::string outputFilePath;                           ///< Destination file path.
    std::string diagOutFilePath;                          ///< Destination of the diagnostic log file.
    EzCore::TargetTriple target{ EzCore::TargetTriple::getHostTriple() }; ///< Requested target triple.
    EmissionStage emissionStage{ EmissionStage::Object }; ///< Stage at which compilation stops.
    OptimizationLevel optLevel{ OptimizationLevel::O0 };  ///< Requested optimization level.

    bool verbose{ false };               ///< Enables verbose diagnostic logging.
    bool printPasses{ false };           ///< Prints pass names as they run.
    bool timePasses{ false };            ///< Reports per-pass execution times.
    bool instStats{ false };             ///< Prints produced instruction kind counts.
    bool isPositionIndependent{ false }; ///< Generates position-independent code.
    bool enableRtti{ true };             ///< Generates runtime type information (RTTI) and source references.
    EzCore::Debug::DebugLevel debugLevel{ EzCore::Debug::DebugLevel::None };   ///< Debug information granularity.
    EzCore::Debug::DebugFormat debugFormat{ EzCore::Debug::DebugFormat::Auto }; ///< Target debug container format.
    [[nodiscard]] bool emitDebugInfo() const noexcept { return debugLevel != EzCore::Debug::DebugLevel::None; }
    DiagnosticMessageType diagThreshold{ DiagnosticMessageType::Diag_Warning }; ///< Minimum reported severity.
    std::vector<std::string> targetFeatures; ///< Target feature modifiers (e.g. "+avx", "-sse").
    std::vector<std::string> includePaths;   ///< Include directories (-I) for C preprocessor lookup.
    std::vector<std::string> macroDefines;   ///< Preprocessor macro definitions (-D).
    bool freestanding{ true };               ///< Compiles in a standalone/freestanding environment without standard library.
    bool noStdLib{ true };                   ///< Standalone compilation without standard library dependencies.
    std::string pipelineDumpJsonPath;        ///< Destination path for complete compiler pipeline telemetry in JSON format.
    bool ezprotDebug{ false };               ///< Enables EzProtector debug info generation (--ezprot_debug).
    std::string ezprotProfile;               ///< Optional EzProtector preset ("light", "balanced", "maximum").
    size_t jobs{ 1 };                        ///< Number of parallel worker threads (0 = auto-detect, 1 = serial).
    [[nodiscard]] bool isHosted() const noexcept { return !freestanding; }
};

/**
 * Command-line argument parser utilizing argparse.
 */
class CommandLineParser
{
  public:
    /**
     * Constructs a parser whose argument program is built lazily by parse(). A default-constructed
     * instance holds no argument definitions until parse() is invoked.
     */
    CommandLineParser() = default;

    /**
     * Parses argv and populates outOptions. On failure, outError receives the reason.
     * Returns false when parsing fails or when a version/help request short-circuits.
     */
    bool parse(int argc, const char *const *argv, CommandLineOptions &outOptions, std::string &outError);

    /**
     * Parses a pre-tokenized argument list and populates outOptions (see the argv overload).
     */
    bool parse(const std::vector<std::string> &args, CommandLineOptions &outOptions, std::string &outError);

    /**
     * Prints the compiler version banner.
     */
    void printVersion() const;

  private:
    /**
     * Builds the argparse program definition, declaring every accepted flag.
     */
    void setupArguments();

  private:
    std::unique_ptr<argparse::ArgumentParser> m_program; ///< Owned argparse parser instance.
};

} // namespace EzCompiler

#endif // EZPACKER_COMMAND_LINE_OPTIONS_H
