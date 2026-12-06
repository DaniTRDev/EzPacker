#ifndef EZCOMPILER_CFRONTEND_EDGWRAPPER_H
#define EZCOMPILER_CFRONTEND_EDGWRAPPER_H

#include "TargetTriple.h"
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace EzCompiler::CFrontend
{

struct EdgParseResult
{
    bool success = false;
    std::string errorMessage;
    std::string virtualFileName;
};

/**
 * In-process wrapper around the EDG C/C++ front end (`edg_frontend`).
 *
 * Keeps all EDG headers isolated to EdgWrapper.cpp so EDG's C-style macros
 * never leak into EzCompiler's public headers.
 */
class EdgWrapper
{
  public:
    EdgWrapper();
    ~EdgWrapper();

    void setTargetTriple(const EzCore::TargetTriple &triple);
    void setHostedMode(bool hosted);
    void addIncludePath(std::string_view path);
    void defineMacro(std::string_view name, std::string_view value = "1");

    /**
     * Parses and lowers `sourcePath` in-process, invoking `onIlReady` while
     * EDG's lowered `il_header` is live in memory, then cleans up.
     */
    EdgParseResult parseFile(std::string_view sourcePath,
                             const std::function<bool()> &onIlReady);

    /**
     * Writes `sourceCode` to a temporary file named after `virtualFileName`,
     * runs `parseFile`, and removes the temporary file.
     */
    EdgParseResult parseString(std::string_view sourceCode,
                               std::string_view virtualFileName,
                               const std::function<bool()> &onIlReady);

  private:
    EzCore::TargetTriple m_target{ EzCore::TargetTriple::getHostTriple() };
    bool m_hosted = false;
    std::vector<std::string> m_includePaths;
    std::vector<std::pair<std::string, std::string>> m_macros;
};

} // namespace EzCompiler::CFrontend

#endif // EZCOMPILER_CFRONTEND_EDGWRAPPER_H
