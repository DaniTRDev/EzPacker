#ifndef EZCOMPILER_CFRONTEND_CFRONTENDADAPTER_H
#define EZCOMPILER_CFRONTEND_CFRONTENDADAPTER_H

#include "CFrontend/EdgFrontendAdapter.h"
#include <string>
#include <string_view>

class MirBuilderContext;

namespace EzCompiler
{

class DriverContext;

/**
 * Frontend adapter for C and C++ translation units, backed by EDG (`EdgFrontendAdapter`).
 */
class CFrontendAdapter
{
  public:
    CFrontendAdapter();

    static std::string getBundledFreestandingIncludeDir();
    static std::string getBundledHostedIncludeDir();
    static std::string getBundledHostedCompatIncludeDir();

    void setHostedMode(bool hosted);
    void addIncludePath(std::string_view path);
    void defineMacro(std::string_view name, std::string_view value = "1");

    bool compileSourceToMir(DriverContext &ctx,
                            std::string_view sourcePath,
                            MirBuilderContext &outMirCtx);

    bool compileStringToMir(DriverContext &ctx,
                            std::string_view sourceCode,
                            MirBuilderContext &outMirCtx,
                            std::string_view virtualFileName = "input.c");

  private:
    EdgFrontendAdapter m_edgAdapter;
};

} // namespace EzCompiler

#endif // EZCOMPILER_CFRONTEND_CFRONTENDADAPTER_H
