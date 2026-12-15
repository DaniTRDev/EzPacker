#include "CommandLineOptions.h"
#include <format>
#include <iostream>
#include <sstream>

namespace EzCompiler
{

void CommandLineParser::setupArguments()
{
#ifndef EZPACKER_VERSION_STRING
#define EZPACKER_VERSION_STRING "1.0.0-rc.1"
#endif
    m_program = std::make_unique<argparse::ArgumentParser>("ezc", EZPACKER_VERSION_STRING, argparse::default_arguments::help);
    m_program->add_description("EzPacker Ahead-Of-Time Compiler Driver");

    m_program->add_argument("input")
            .help("Input source file (.c, .i, .ez) or intermediate representation (.mir)")
            .default_value(std::string(""))
            .nargs(argparse::nargs_pattern::optional);

    m_program->add_argument("-o", "--output")
            .help("Output file path (default: a.out or a.obj depending on target)")
            .metavar("<path>")
            .default_value(std::string(""));

    m_program->add_argument("-S")
            .help("Stop after compilation; emit assembly text")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--target")
            .help("Target architecture and OS triple (e.g. x86_64-linux-gnu, x86_64-windows-msvc)")
            .metavar("<triple>")
            .default_value(std::string(""));

    m_program->add_argument("--emit-mir")
            .help("Dump generic SSA MIR after frontend lowering")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--emit-legalized-mir")
            .help("Dump MIR after type and opcode legalization")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--emit-lowered-mir")
            .help("Dump target-lowered MIR post register allocation and frame lowering")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-O0").help("Disable optimizations").default_value(false).implicit_value(true);

    m_program->add_argument("-O1").help("Basic optimizations").default_value(false).implicit_value(true);

    m_program->add_argument("-O2")
            .help("Full optimizations (SSA, SIB folding, coloring)")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-Os").help("Optimize for code size").default_value(false).implicit_value(true);

    m_program->add_argument("-v", "--verbose")
            .help("Enable verbose compiler diagnostic logging")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--print-passes")
            .help("Print compiler pass names in execution order")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--time-passes")
            .help("Report execution time per compiler pass")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--inst-stats")
            .help("Report produced instruction counts grouped by kind")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-fPIC")
            .help("Generate position-independent code")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--rtti")
            .help("Enable generation of runtime type information (RTTI) and source references (default: enabled)")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--no-rtti")
            .help("Disable generation of runtime type information (RTTI) and source references")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-fno-rtti")
            .help("Alias for --no-rtti")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-g", "--debug-info")
            .help("Generate full debug information (alias for -g2)")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-g0")
            .help("Disable debug information generation (default)")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-g1")
            .help("Generate line-table-only debug information")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-g2")
            .help("Generate full debug information")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--debug-format")
            .help("Debug information container format (auto, dwarf, codeview)")
            .metavar("<format>")
            .default_value(std::string("auto"));

    m_program->add_argument("--diag-level")
            .help("Minimum diagnostic severity threshold (error, warning, trace, debug)")
            .metavar("<level>")
            .default_value(std::string("warning"));

    m_program->add_argument("--dump-pipeline-json")
            .help("Emit structured compilation pass telemetry and snapshots as JSON to the specified path")
            .metavar("<path>")
            .default_value(std::string(""));

    m_program->add_argument("--diag-out")
            .help("Sets the output file for diagnostics")
            .metavar("<path>")
            .default_value(std::string(""));

    m_program->add_argument("--target-feature")
            .help("Enable or disable target features (e.g. +avx2, -sse)")
            .append()
            .default_value(std::vector<std::string>{});

    m_program->add_argument("-mattr")
            .help("Target-specific attributes/extensions string (e.g. +avx2,-sse)")
            .metavar("<features>")
            .default_value(std::string(""));

    m_program->add_argument("-I", "--include-directory")
            .help("Add directory to C header search path")
            .append()
            .default_value(std::vector<std::string>{});

    m_program->add_argument("-D", "--define-macro")
            .help("Predefine macro name [=value]")
            .append()
            .default_value(std::vector<std::string>{});

    m_program->add_argument("-fhosted", "--hosted")
            .help("Compile in a hosted environment with C standard library support")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-ffreestanding", "--freestanding")
            .help("Compile in a standalone/freestanding environment without standard library (default)")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("-nostdlib", "--nostdlib")
            .help("Do not use or link against standard libraries")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--ezprot_debug")
            .help("Enable EzProtector debug info generation to catch protection-generated code bugs")
            .default_value(false)
            .implicit_value(true);

    m_program->add_argument("--ezprot-profile")
            .help("Enable EzProtector protection pipeline with preset (light|balanced|maximum)")
            .default_value(std::string(""));

    m_program->add_argument("-j", "--jobs")
            .help("Number of parallel worker threads (0 = auto-detect hardware concurrency, 1 = serial [default])")
            .metavar("<N>")
            .scan<'u', size_t>()
            .default_value(size_t{ 1 });

    m_program->add_argument("-V", "--version")
            .help("Print version information")
            .default_value(false)
            .implicit_value(true);
}

bool CommandLineParser::parse(int argc, const char *const *argv, CommandLineOptions &outOptions, std::string &outError)
{
    std::vector<std::string> args;
    args.reserve(argc);
    for (int i = 0; i < argc; ++i)
    {
        args.emplace_back(argv[i]);
    }
    return parse(args, outOptions, outError);
}

bool CommandLineParser::parse(const std::vector<std::string> &args,
                              CommandLineOptions &outOptions,
                              std::string &outError)
{
    setupArguments();
    outOptions = CommandLineOptions();

    std::vector<std::string> filteredArgs;
    filteredArgs.reserve(args.size());
    std::vector<std::string> extractedFeatures;

    for (size_t i = 0; i < args.size(); ++i)
    {
        const auto &arg = args[i];

        if (arg == "--target-feature")
        {
            if (i + 1 < args.size())
            {
                extractedFeatures.push_back(args[++i]);
            }
            continue;
        }
        if (arg.rfind("--target-feature=", 0) == 0)
        {
            extractedFeatures.push_back(arg.substr(17));
            continue;
        }
        if (arg == "-mattr")
        {
            if (i + 1 < args.size())
            {
                std::stringstream ss(args[++i]);
                std::string item;
                while (std::getline(ss, item, ','))
                {
                    if (!item.empty())
                    {
                        extractedFeatures.push_back(std::move(item));
                    }
                }
            }
            continue;
        }
        if (arg.rfind("-mattr=", 0) == 0)
        {
            std::stringstream ss(arg.substr(7));
            std::string item;
            while (std::getline(ss, item, ','))
            {
                if (!item.empty())
                {
                    extractedFeatures.push_back(std::move(item));
                }
            }
            continue;
        }

        // Extract dynamic -m machine feature flags (e.g. -mavx, -mno-avx, -msse2)
        if (arg.rfind("-m", 0) == 0 && arg != "-m")
        {
            std::string_view featureName = std::string_view(arg).substr(2); // strip "-m"
            if (featureName.rfind("no-", 0) == 0)
            {
                extractedFeatures.push_back(std::format("-{}", featureName.substr(3)));
            }
            else
            {
                extractedFeatures.push_back(std::format("+{}", featureName));
            }
            continue;
        }
        filteredArgs.push_back(arg);
    }

    try
    {
        m_program->parse_args(filteredArgs);
    }
    catch (const std::exception &err)
    {
        outError = err.what();
        return false;
    }

    // A version request short-circuits compilation after printing the banner.
    if (m_program->get<bool>("-V"))
    {
        printVersion();
        return false;
    }

    // Input file
    outOptions.inputFilePath = m_program->get<std::string>("input");

    // Target triple
    std::string targetStr = m_program->get<std::string>("--target");
    if (!targetStr.empty())
    {
        outOptions.target = EzCore::TargetTriple::parse(targetStr);
    }
    else
    {
        outOptions.target = EzCore::TargetTriple::getHostTriple();
    }

    // Output path
    outOptions.outputFilePath = m_program->get<std::string>("-o");
    if (outOptions.outputFilePath.empty())
    {
        if (outOptions.target.isWindows())
        {
            outOptions.outputFilePath = "a.obj";
        }
        else
        {
            outOptions.outputFilePath = "a.o";
        }
    }

    // Emission stage. Multiple stage flags are ambiguous, so reject them rather than silently
    // letting one win; the default remains object emission.
    const bool emitMir = m_program->get<bool>("--emit-mir");
    const bool emitLegalized = m_program->get<bool>("--emit-legalized-mir");
    const bool emitLowered = m_program->get<bool>("--emit-lowered-mir");
    const bool emitAsm = m_program->get<bool>("-S");
    const int stageFlagCount = static_cast<int>(emitMir) + static_cast<int>(emitLegalized) +
            static_cast<int>(emitLowered) + static_cast<int>(emitAsm);
    if (stageFlagCount > 1)
    {
        outError = "conflicting emission stage flags: choose at most one of --emit-mir, "
                   "--emit-legalized-mir, --emit-lowered-mir, -S";
        return false;
    }

    if (emitMir)
    {
        outOptions.emissionStage = EmissionStage::GenericMir;
    }
    else if (emitLegalized)
    {
        outOptions.emissionStage = EmissionStage::LegalizedMir;
    }
    else if (emitLowered)
    {
        outOptions.emissionStage = EmissionStage::LoweredMir;
    }
    else if (emitAsm)
    {
        outOptions.emissionStage = EmissionStage::Assembly;
    }
    else
    {
        outOptions.emissionStage = EmissionStage::Object;
    }

    // Optimizations. Reject contradictory level flags instead of silently picking one.
    const bool opt0 = m_program->get<bool>("-O0");
    const bool opt1 = m_program->get<bool>("-O1");
    const bool opt2 = m_program->get<bool>("-O2");
    const bool optS = m_program->get<bool>("-Os");
    const int optFlagCount =
            static_cast<int>(opt0) + static_cast<int>(opt1) + static_cast<int>(opt2) + static_cast<int>(optS);
    if (optFlagCount > 1)
    {
        outError = "conflicting optimization flags: choose at most one of -O0, -O1, -O2, -Os";
        return false;
    }

    if (opt2)
    {
        outOptions.optLevel = OptimizationLevel::O2;
    }
    else if (opt1)
    {
        outOptions.optLevel = OptimizationLevel::O1;
    }
    else if (optS)
    {
        outOptions.optLevel = OptimizationLevel::Os;
    }
    else
    {
        // Covers both an explicit -O0 and the absence of any optimization flag.
        outOptions.optLevel = OptimizationLevel::O0;
    }

    outOptions.verbose = m_program->get<bool>("-v");
    outOptions.printPasses = m_program->get<bool>("--print-passes");
    outOptions.timePasses = m_program->get<bool>("--time-passes");
    outOptions.instStats = m_program->get<bool>("--inst-stats");
    outOptions.isPositionIndependent = m_program->get<bool>("-fPIC");

    // RTTI settings: default is enabled unless --no-rtti or -fno-rtti is explicitly passed
    const bool rttiOn = m_program->get<bool>("--rtti");
    const bool rttiOff = m_program->get<bool>("--no-rtti") || m_program->get<bool>("-fno-rtti");
    if (rttiOn && rttiOff)
    {
        outError = "conflicting RTTI flags: choose at most one of --rtti or --no-rtti";
        return false;
    }
    outOptions.enableRtti = !rttiOff;

    // Debug level: reject contradictory flags rather than silently letting one win.
    const bool dbgG = m_program->get<bool>("-g");
    const bool dbgG0 = m_program->get<bool>("-g0");
    const bool dbgG1 = m_program->get<bool>("-g1");
    const bool dbgG2 = m_program->get<bool>("-g2");
    const int dbgFlagCount =
            static_cast<int>(dbgG) + static_cast<int>(dbgG0) + static_cast<int>(dbgG1) + static_cast<int>(dbgG2);
    if (dbgFlagCount > 1)
    {
        outError = "conflicting debug info flags: choose at most one of -g/--debug-info, -g0, -g1, -g2";
        return false;
    }

    if (dbgG || dbgG2)
    {
        outOptions.debugLevel = EzCore::Debug::DebugLevel::Full;
    }
    else if (dbgG1)
    {
        outOptions.debugLevel = EzCore::Debug::DebugLevel::LineTablesOnly;
    }
    else
    {
        outOptions.debugLevel = EzCore::Debug::DebugLevel::None;
    }

    std::string dbgFmt = m_program->get<std::string>("--debug-format");
    if (dbgFmt == "auto")
    {
        outOptions.debugFormat = EzCore::Debug::DebugFormat::Auto;
    }
    else if (dbgFmt == "dwarf" || dbgFmt == "dwarf5")
    {
        outOptions.debugFormat = EzCore::Debug::DebugFormat::Dwarf5;
    }
    else if (dbgFmt == "codeview")
    {
        outOptions.debugFormat = EzCore::Debug::DebugFormat::CodeView;
    }
    else
    {
        outError = "unknown debug format '" + dbgFmt + "': expected auto, dwarf or codeview";
        return false;
    }

    // Diag level: every documented value is accepted, anything else is a hard error so a typo
    // cannot silently leave the default threshold in place.
    std::string diagLvl = m_program->get<std::string>("--diag-level");
    if (diagLvl == "error")
    {
        outOptions.diagThreshold = DiagnosticMessageType::Diag_Error;
    }
    else if (diagLvl == "warning")
    {
        outOptions.diagThreshold = DiagnosticMessageType::Diag_Warning;
    }
    else if (diagLvl == "trace")
    {
        outOptions.diagThreshold = DiagnosticMessageType::Diag_Trace;
    }
    else if (diagLvl == "debug")
    {
        outOptions.diagThreshold = DiagnosticMessageType::Diag_Debug;
    }
    else
    {
        outError = "unknown diagnostic level '" + diagLvl + "': expected error, warning, trace or debug";
        return false;
    }

    std::string outDiagPath = m_program->get<std::string>("--diag-out");
    outOptions.diagOutFilePath = outDiagPath;
    if (m_program->is_used("--dump-pipeline-json"))
    {
        std::string p = m_program->get<std::string>("--dump-pipeline-json");
        if (p.empty())
        {
            outError = "Missing path for --dump-pipeline-json";
            return false;
        }
        outOptions.pipelineDumpJsonPath = std::move(p);
    }

    // Target features collected from --target-feature, -mattr, and dynamic -m flags
    outOptions.targetFeatures = std::move(extractedFeatures);

    outOptions.includePaths = m_program->get<std::vector<std::string>>("-I");
    outOptions.macroDefines = m_program->get<std::vector<std::string>>("-D");

    const bool flagHosted = m_program->get<bool>("-fhosted");
    const bool flagFreestanding = m_program->get<bool>("-ffreestanding");
    if (flagHosted && flagFreestanding)
    {
        outError = "conflicting environment flags: choose at most one of -fhosted or -ffreestanding";
        return false;
    }

    if (flagHosted)
    {
        outOptions.freestanding = false;
        outOptions.noStdLib = false;
    }
    else if (m_program->is_used("-ffreestanding"))
    {
        outOptions.freestanding = m_program->get<bool>("-ffreestanding");
    }
    if (m_program->is_used("-nostdlib"))
    {
        outOptions.noStdLib = m_program->get<bool>("-nostdlib");
    }

    outOptions.ezprotDebug = m_program->get<bool>("--ezprot_debug");
    outOptions.ezprotProfile = m_program->get<std::string>("--ezprot-profile");
    outOptions.jobs = m_program->get<size_t>("-j");

    return true;
}

void CommandLineParser::printVersion() const
{
    std::cout << "ezc (EzPacker Compiler Suite) " << EZPACKER_VERSION_STRING << "\n";
    std::cout << "Copyright (C) 2026 DaniTRDev / EzPacker Project\n";
}

} // namespace EzCompiler
