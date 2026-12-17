#ifndef EZPACKER_PROTECTOR_RUNTIME_BUILDER_H
#define EZPACKER_PROTECTOR_RUNTIME_BUILDER_H

#include "CommandLineOptions.h"

#include <string>
#include <vector>

namespace EzCompiler
{

/**
 * Compiles EzProtectorRuntime C sources from scratch with the active EzProtector
 * protection profile, emits machine object files, and links them with the user's
 * object file via ez-ld.
 */
class ProtectorRuntimeBuilder
{
  public:
    /**
     * Compiles and protects all core EzProtectorRuntime C sources, then invokes ez-ld
     * to link userObjectPath, the freshly compiled runtime objects, and the platform
     * support library into options.outputFilePath.
     */
    static bool compileProtectAndLink(const CommandLineOptions &options,
                                      const std::string &exePath,
                                      const std::string &userObjectPath,
                                      const std::string &tempDir);
};

} // namespace EzCompiler

#endif // EZPACKER_PROTECTOR_RUNTIME_BUILDER_H
