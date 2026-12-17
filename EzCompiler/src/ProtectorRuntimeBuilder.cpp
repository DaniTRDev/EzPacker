#include "ProtectorRuntimeBuilder.h"

#include "CompilationPipeline.h"
#include "DriverContext.h"
#include "EmissionEngine.h"
#include "FrontendAdapter.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;

namespace EzCompiler
{

namespace
{

constexpr std::array<const char *, 5> kCoreRuntimeSources = {
    "EzProtectorRuntime.c",
    "EzProtEnvAttest.c",
    "EzProtGuardNetwork.c",
    "EzProtTamperResponse.c",
    "EzProtTelemetry.c",
};

std::string resolveRuntimeDir(const fs::path &exeDir)
{
    std::error_code ec;
    const fs::path staged = exeDir / "runtime" / "ezprotector";
    if (fs::exists(staged / "EzProtectorRuntime.c", ec))
    {
        return staged.string();
    }
#ifdef EZPROTECTOR_RUNTIME_SOURCE_DIR
    const fs::path srcDir(EZPROTECTOR_RUNTIME_SOURCE_DIR);
    if (fs::exists(srcDir / "EzProtectorRuntime.c", ec))
    {
        return srcDir.string();
    }
#endif
    return {};
}

std::string resolvePlatformSupportLib(const fs::path &exeDir)
{
    std::error_code ec;
    const fs::path stagedDir = exeDir / "runtime" / "ezprotector";
    for (const char *name : { "libEzProtectorPlatformSupport.a", "EzProtectorPlatformSupport.lib" })
    {
        const fs::path p = stagedDir / name;
        if (fs::exists(p, ec))
        {
            return p.string();
        }
    }
    return {};
}

std::string resolveEzLdPath(const fs::path &exeDir)
{
    std::error_code ec;
#ifdef _WIN32
    const fs::path candidate = exeDir / "ez-ld.exe";
#else
    const fs::path candidate = exeDir / "ez-ld";
#endif
    if (fs::exists(candidate, ec))
    {
        return candidate.string();
    }
    return {};
}

std::string quoteArg(const std::string &arg)
{
    std::string out = "\"";
    for (char c : arg)
    {
        if (c == '"')
        {
            out += "\\\"";
        }
        else
        {
            out += c;
        }
    }
    out += '"';
    return out;
}

bool compileProtectedRuntimeUnit(const CommandLineOptions &baseOpts,
                                 const std::string &runtimeDir,
                                 const std::string &sourceName,
                                 const std::string &outObjPath)
{
    CommandLineOptions rtOpts;
    rtOpts.inputFilePath = (fs::path(runtimeDir) / sourceName).string();
    rtOpts.outputFilePath = outObjPath;
    rtOpts.target = baseOpts.target;
    rtOpts.emissionStage = EmissionStage::Object;
    rtOpts.optLevel = baseOpts.optLevel;
    rtOpts.verbose = baseOpts.verbose;
    rtOpts.isPositionIndependent = baseOpts.isPositionIndependent;
    rtOpts.diagThreshold = baseOpts.diagThreshold;
    rtOpts.targetFeatures = baseOpts.targetFeatures;
    rtOpts.includePaths = { runtimeDir };
    rtOpts.freestanding = baseOpts.freestanding;
    rtOpts.noStdLib = baseOpts.noStdLib;
    rtOpts.ezprotDebug = baseOpts.ezprotDebug;
    rtOpts.ezprotProfile = baseOpts.ezprotProfile;
    rtOpts.jobs = 1;

    DriverContext rtCtx(rtOpts);
    if (!rtCtx.initialize())
    {
        std::cerr << "error: failed to initialize DriverContext for " << sourceName << "\n";
        return false;
    }

    CompilationPipeline rtPipeline(rtCtx);
    MirModuleLoader rtLoader;
    if (!rtLoader.compileSourceToMir(rtCtx, rtOpts.inputFilePath, *rtCtx.getBuilderContext()))
    {
        std::cerr << "error: failed to compile EzProtectorRuntime source: " << sourceName << "\n";
        return false;
    }

    if (!rtPipeline.runPipeline())
    {
        std::cerr << "error: failed to protect/lower EzProtectorRuntime source: " << sourceName << "\n";
        return false;
    }

    EmissionEngine rtEmitter(rtCtx);
    if (!rtEmitter.emitModule(*rtCtx.getBuilderContext(), outObjPath))
    {
        std::cerr << "error: failed to emit object for EzProtectorRuntime source: " << sourceName << "\n";
        return false;
    }

    return true;
}

} // namespace

bool ProtectorRuntimeBuilder::compileProtectAndLink(const CommandLineOptions &options,
                                                    const std::string &exePath,
                                                    const std::string &userObjectPath,
                                                    const std::string &tempDir)
{
    const fs::path exeDir = fs::path(exePath).parent_path();
    const std::string runtimeDir = resolveRuntimeDir(exeDir);
    if (runtimeDir.empty())
    {
        std::cerr << "error: unable to locate EzProtectorRuntime C sources\n";
        return false;
    }

    const std::string ezLdPath = resolveEzLdPath(exeDir);
    if (ezLdPath.empty())
    {
        std::cerr << "error: unable to locate ez-ld next to ezc\n";
        return false;
    }

    std::vector<std::string> objectFiles;
    objectFiles.push_back(userObjectPath);

    for (const char *srcName : kCoreRuntimeSources)
    {
        const std::string objName = std::string(srcName) + ".o";
        const std::string outObjPath = (fs::path(tempDir) / objName).string();
        if (!compileProtectedRuntimeUnit(options, runtimeDir, srcName, outObjPath))
        {
            return false;
        }
        objectFiles.push_back(outObjPath);
    }

    const std::string platformSupportLib = resolvePlatformSupportLib(exeDir);
    if (!platformSupportLib.empty())
    {
        objectFiles.push_back(platformSupportLib);
    }

    std::ostringstream cmd;
    cmd << quoteArg(ezLdPath);
    cmd << " -o " << quoteArg(options.outputFilePath);
    cmd << " --target " << quoteArg(options.target.toString());
    if (options.isHosted())
    {
        cmd << " --hosted";
    }
    else
    {
        cmd << " --freestanding";
    }
#ifdef _WIN32
    cmd << " --linker gcc";
    if (options.isHosted())
    {
        cmd << " -l psapi";
    }
#endif
    for (const std::string &obj : objectFiles)
    {
        cmd << " " << quoteArg(obj);
    }

#ifdef _WIN32
    const std::string finalCmd = "\"" + cmd.str() + "\"";
    const int rc = std::system(finalCmd.c_str());
#else
    const int rc = std::system(cmd.str().c_str());
#endif
    if (rc != 0)
    {
        std::cerr << "error: ez-ld failed with exit code " << rc << "\n  cmd: " << cmd.str() << "\n";
        return false;
    }

    return true;
}

} // namespace EzCompiler
