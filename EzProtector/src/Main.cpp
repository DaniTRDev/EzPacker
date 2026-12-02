#include "Core/ProtectionContext.h"
#include "Core/ProtectionPolicy.h"
#include "Core/Version.h"
#include "Pipeline/ProtectionPassRegistry.h"
#include "Pipeline/ProtectionPipeline.h"
#include "Target/TargetPlatformSpec.h"
#include <argparse/argparse.hpp>
#include <iostream>

int main(int argc, char **argv)
{
    argparse::ArgumentParser program("ez-protect", std::string(EzProtector::getVersionString()));
    program.add_description("EzProtector target-agnostic security, obfuscation, virtualization, and integrity driver");

    program.add_argument("--target")
            .help("Target triple (e.g. x86_64-pc-windows-msvc, x86_64-unknown-linux-gnu)")
            .default_value(std::string(""));

    program.add_argument("--profile")
            .help("Protection preset: none, light, balanced, maximum")
            .default_value(std::string("balanced"));

    program.add_argument("--seed")
            .help("64-bit deterministic RNG seed")
            .scan<'u', uint64_t>()
            .default_value(uint64_t{ 0xE2707EC7ULL });

    program.add_argument("--list-passes")
            .help("List all registered protection passes and exit")
            .default_value(false)
            .implicit_value(true);

    program.add_argument("--describe-platform")
            .help("Describe target platform capabilities and available anti-debug checks")
            .default_value(false)
            .implicit_value(true);

    program.add_argument("--plan")
            .help("Validate policy, build topological protection schedule, and print plan")
            .default_value(false)
            .implicit_value(true);

    program.add_argument("--ezprot_debug")
            .help("Enable EzProtector debug info generation")
            .default_value(false)
            .implicit_value(true);

    try
    {
        program.parse_args(argc, argv);
    }
    catch (const std::exception &err)
    {
        std::cerr << err.what() << "\n" << program;
        return 1;
    }

    const auto targetStr = program.get<std::string>("--target");
    const auto profileStr = program.get<std::string>("--profile");
    const auto seed = program.get<uint64_t>("--seed");

    const auto levelOpt = EzProtector::ProtectionPolicy::parseLevel(profileStr);
    if (!levelOpt)
    {
        std::cerr << "Invalid --profile value: " << profileStr << "\n";
        return 1;
    }

    const auto targetSpec = EzProtector::TargetPlatformSpec::fromTriple(targetStr);
    if (!targetSpec.isSupported())
    {
        std::cerr << "Unsupported target triple: " << targetSpec.toTripleString() << "\n";
        return 1;
    }

    auto policy = EzProtector::ProtectionPolicy::fromPreset(*levelOpt, seed);
    policy.enableDebugInfo = program.get<bool>("--ezprot_debug");
    std::vector<std::string> errors;
    if (!policy.validate(errors))
    {
        for (const auto &e : errors)
        {
            std::cerr << "Policy error: " << e << "\n";
        }
        return 1;
    }

    EzProtector::ProtectionPassRegistry registry;
    registry.registerBuiltinPasses();

    if (program.get<bool>("--list-passes"))
    {
        std::cout << "Registered EzProtector passes:\n";
        for (const auto &pass : registry.createAllPasses())
        {
            std::cout << "  - " << pass->getId() << " [" << EzProtector::toString(pass->getPhase())
                      << "] : " << pass->getName() << "\n";
        }
        return 0;
    }

    EzProtector::ProtectionContext ctx(targetSpec, policy);

    if (program.get<bool>("--describe-platform"))
    {
        std::cout << "Target: " << targetSpec.toTripleString() << "\n";
        if (auto *backend = ctx.getPlatformBackend())
        {
            std::cout << backend->describeStrategy() << "\n";
            std::cout << "Available Anti-Debug Probes:\n";
            for (const auto &probe : backend->getAvailableAntiDebugChecks())
            {
                std::cout << "  - " << probe.id << " (stealth=" << static_cast<int>(probe.stealthScore)
                          << "/10, kernel=" << (probe.requiresKernelCall ? "yes" : "no")
                          << "): " << probe.name << "\n";
            }
        }
        return 0;
    }

    if (program.get<bool>("--plan"))
    {
        EzProtector::ProtectionPipeline pipeline;
        for (auto &pass : registry.createAllPasses())
        {
            pipeline.addPass(std::move(pass));
        }

        std::string scheduleErr;
        if (!pipeline.buildSchedule(scheduleErr))
        {
            std::cerr << "Schedule error: " << scheduleErr << "\n";
            return 1;
        }

        std::cout << "Protection Plan for " << targetSpec.toTripleString() << " (profile=" << profileStr
                  << ", seed=" << seed << "):\n";
        for (const auto *pass : pipeline.getScheduledPasses())
        {
            const bool enabled = pass->isEnabled(ctx.getPolicy());
            std::cout << "  [" << EzProtector::toString(pass->getPhase()) << "] " << pass->getId()
                      << (enabled ? " (ENABLED)" : " (DISABLED)") << "\n";
        }
        return 0;
    }

    std::cout << "ez-protect v" << EzProtector::getVersionString() << " ready for " << targetSpec.toTripleString()
              << "\n";
    return 0;
}
