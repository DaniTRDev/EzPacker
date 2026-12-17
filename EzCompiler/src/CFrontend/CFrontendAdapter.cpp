#include "CFrontend/CFrontendAdapter.h"
#include "Builder/MirBuilderContext.h"
#include "DriverContext.h"

namespace EzCompiler
{

CFrontendAdapter::CFrontendAdapter() = default;

std::string CFrontendAdapter::getBundledFreestandingIncludeDir()
{
    return EdgFrontendAdapter::getBundledFreestandingIncludeDir();
}

std::string CFrontendAdapter::getBundledHostedIncludeDir()
{
    return EdgFrontendAdapter::getBundledHostedIncludeDir();
}

std::string CFrontendAdapter::getBundledHostedCompatIncludeDir()
{
    return EdgFrontendAdapter::getBundledHostedCompatIncludeDir();
}

void CFrontendAdapter::setHostedMode(bool hosted)
{
    m_edgAdapter.setHostedMode(hosted);
}

void CFrontendAdapter::addIncludePath(std::string_view path)
{
    m_edgAdapter.addIncludePath(path);
}

void CFrontendAdapter::defineMacro(std::string_view name, std::string_view value)
{
    m_edgAdapter.defineMacro(name, value);
}

bool CFrontendAdapter::compileSourceToMir(DriverContext &ctx,
                                          std::string_view sourcePath,
                                          MirBuilderContext &outMirCtx)
{
    return m_edgAdapter.compileSourceToMir(ctx, sourcePath, outMirCtx);
}

bool CFrontendAdapter::compileStringToMir(DriverContext &ctx,
                                          std::string_view sourceCode,
                                          MirBuilderContext &outMirCtx,
                                          std::string_view virtualFileName)
{
    return m_edgAdapter.compileStringToMir(ctx, sourceCode, outMirCtx, virtualFileName);
}

} // namespace EzCompiler
