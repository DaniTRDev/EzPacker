#ifndef EZPACKER_CHIBICC_WRAPPER_H
#define EZPACKER_CHIBICC_WRAPPER_H

#include "EzCompilerCommon.h"
#include "TargetTriple.h"
#include <string_view>
#include <string>
#include <vector>

// Forward declaration of C AST types to keep chibicc.h internal where possible
struct Obj;
struct Node;
struct Type;
struct Token;

namespace EzCompiler::CFrontend
{

/**
 * Result of invoking chibicc's preprocessor and parser on C source.
 */
struct ChibiccParseResult
{
    bool success{ false };
    std::string errorMessage;
    struct Obj *astRoot{ nullptr }; // Linked list of Obj (functions and globals)
    std::string virtualFileName;    // Optional virtual display name when parsed from memory
};

/**
 * Wrapper class managing the execution lifecycle, error trapping, and state
 * reset for the embedded chibicc compiler frontend.
 */
class ChibiccWrapper
{
  public:
    ChibiccWrapper();
    ~ChibiccWrapper();

    /**
     * Resolves the disk path to the bundled ISO C11 freestanding headers directory.
     * Returns empty string if not found on disk.
     */
    static std::string getBundledFreestandingIncludeDir();

    /**
     * Resolves the disk path to the bundled musl ISO C11 hosted headers directory (include/musl).
     * Returns empty string if not found on disk.
     */
    static std::string getBundledHostedIncludeDir();

    /**
     * Resolves the disk path to the bundled chibicc hosted compatibility overlay headers (include/musl-compat).
     * Returns empty string if not found on disk.
     */
    static std::string getBundledHostedCompatIncludeDir();

    /**
     * Sets the target triple used to configure preprocessor platform/architecture macros.
     */
    void setTargetTriple(const EzCore::TargetTriple &triple);

    /**
     * Supplies target-specific predefined C preprocessor macros (name, value).
     * An empty value undefines the macro.
     */
    void setTargetPredefinedMacros(std::vector<std::pair<std::string, std::string>> macros);

    /**
     * Sets whether the compiler environment is hosted (true) or freestanding (false).
     * Updates default macros like __STDC_HOSTED__ and include paths accordingly.
     */
    void setHostedMode(bool hosted);

    /**
     * Returns true if the wrapper is currently configured for a hosted compilation environment.
     */
    [[nodiscard]] bool isHostedMode() const noexcept { return m_hosted; }

    /**
     * Adds an include directory for header resolution (<...> and "...").
     */
    void addIncludePath(std::string_view path);

    /**
     * Defines a preprocessor macro (e.g. "-DDEBUG" or "-DMAX=100").
     */
    void defineMacro(std::string_view name, std::string_view value = "1");

    /**
     * Parses a C source file at the specified file path into a chibicc AST.
     * Uses error interception (setjmp/longjmp) to guarantee no process termination.
     */
    ChibiccParseResult parseFile(std::string_view filePath);

    /**
     * Parses C source code from an in-memory string buffer.
     * Creates a temporary source file and returns the parsed AST.
     */
    ChibiccParseResult parseString(std::string_view sourceCode, std::string_view virtualFileName = "input.c");

  private:
    void setupDefaultMacros();

  private:
    std::vector<std::string> m_includePaths;
    std::vector<std::pair<std::string, std::string>> m_macros;
    std::vector<std::pair<std::string, std::string>> m_userMacros;
    EzCore::TargetTriple m_target{ EzCore::TargetTriple::getHostTriple() };
    std::vector<std::pair<std::string, std::string>> m_targetMacros;
    bool m_hosted{ false };
};

} // namespace EzCompiler::CFrontend

#endif // EZPACKER_CHIBICC_WRAPPER_H
