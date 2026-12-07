#ifndef EZCOMPILER_CFRONTEND_EDGFRONTENDADAPTER_H
#define EZCOMPILER_CFRONTEND_EDGFRONTENDADAPTER_H

#include "CFrontend/EdgWrapper.h"
#include <string>
#include <string_view>

class MirBuilderContext;

namespace EzCompiler
{

class DriverContext;

/**
 * Adapter that compiles C and C++ translation units via EDG (`EdgWrapper`)
 * and lowers the resulting IL into an EzMir `MirBuilderContext`.
 */
class EdgFrontendAdapter
{
  public:
    EdgFrontendAdapter();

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
    bool lowerIlToMir(DriverContext &ctx, MirBuilderContext &outMirCtx);

    CFrontend::EdgWrapper m_wrapper;
};

} // namespace EzCompiler

#endif // EZCOMPILER_CFRONTEND_EDGFRONTENDADAPTER_H
