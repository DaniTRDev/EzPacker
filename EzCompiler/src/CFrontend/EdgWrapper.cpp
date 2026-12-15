#include "CFrontend/EdgWrapper.h"

// EDG headers (isolated to this .cpp)
#include "fe_common.h"
#include "cmd_line.h"
#include "fe_init.h"
#include "fe_wrapup.h"
#include "host_envir.h"
#include "trans_unit.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>

using namespace edg;

namespace EzCompiler::CFrontend
{

namespace
{

std::mutex &getEdgMutex()
{
    static std::mutex mtx;
    return mtx;
}

bool isCppExtension(std::string_view path)
{
    auto dot = path.rfind('.');
    if (dot == std::string_view::npos)
    {
        return false;
    }
    std::string_view ext = path.substr(dot);
    return ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".C" ||
           ext == ".hpp" || ext == ".hh" || ext == ".hxx";
}

} // namespace

EdgWrapper::EdgWrapper() = default;
EdgWrapper::~EdgWrapper() = default;

void EdgWrapper::setTargetTriple(const EzCore::TargetTriple &triple)
{
    m_target = triple;
}

void EdgWrapper::setHostedMode(bool hosted)
{
    m_hosted = hosted;
}

void EdgWrapper::addIncludePath(std::string_view path)
{
    if (!path.empty())
    {
        m_includePaths.emplace_back(path);
    }
}

void EdgWrapper::defineMacro(std::string_view name, std::string_view value)
{
    if (!name.empty())
    {
        m_macros.emplace_back(std::string(name), std::string(value));
    }
}

EdgParseResult EdgWrapper::parseFile(std::string_view sourcePath,
                                     const std::function<bool()> &onIlReady)
{
    EdgParseResult res;
    res.virtualFileName = std::string(sourcePath);

    std::lock_guard<std::mutex> lock(getEdgMutex());

    std::vector<std::string> args;
    args.emplace_back("ezc-edg");

    if (isCppExtension(sourcePath))
    {
        args.emplace_back("--c++20");
        args.emplace_back("--g++");
    }
    else
    {
        args.emplace_back("--c11");
        args.emplace_back("--gcc");
    }

    for (const auto &inc : m_includePaths)
    {
        args.emplace_back("-I");
        args.emplace_back(inc);
    }
    if (m_hosted)
    {
#ifdef EZPACKER_MUSL_COMPAT_INCLUDE_DIR
        args.emplace_back("-I");
        args.emplace_back(EZPACKER_MUSL_COMPAT_INCLUDE_DIR);
#endif
#ifdef EZPACKER_MUSL_INCLUDE_DIR
        args.emplace_back("-I");
        args.emplace_back(EZPACKER_MUSL_INCLUDE_DIR);
#endif
    }
    else
    {
#ifdef EZPACKER_FREESTANDING_INCLUDE_DIR
        args.emplace_back("-I");
        args.emplace_back(EZPACKER_FREESTANDING_INCLUDE_DIR);
#endif
    }

    for (const auto &[name, val] : m_macros)
    {
        if (val.empty())
        {
            args.emplace_back("-D" + name);
        }
        else
        {
            args.emplace_back("-D" + name + "=" + val);
        }
    }
    args.emplace_back("-D__ATOMIC_RELAXED=0");
    args.emplace_back("-D__ATOMIC_CONSUME=1");
    args.emplace_back("-D__ATOMIC_ACQUIRE=2");
    args.emplace_back("-D__ATOMIC_RELEASE=3");
    args.emplace_back("-D__ATOMIC_ACQ_REL=4");
    args.emplace_back("-D__ATOMIC_SEQ_CST=5");

    args.emplace_back(std::string(sourcePath));

    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (auto &a : args)
    {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);

    f_error = default_error_output_file();
#if DEBUG
    f_debug = f_error;
#endif

    fe_early_init();
    proc_command_line(static_cast<int>(args.size()), argv.data());
    use_predefined_macro_file = FALSE;
    targ_sizeof_long = 8;
    targ_sizeof_long_double = 16;
    targ_size_t_int_kind = (an_integer_kind)ik_unsigned_long;
    targ_ptrdiff_t_int_kind = (an_integer_kind)ik_long;
    fe_one_time_init();

    trans_unit_init();
    process_translation_unit(primary_source_file_name, /*is_primary=*/TRUE,
                             (an_exported_template_file_ptr)NULL);
    fe_wrapup();

    if (is_at_least_one_error())
    {
        fe_wrapup_part_2();
        res.success = false;
        res.errorMessage = "EDG front-end reported compilation errors";
        return res;
    }

    const bool walkOk = onIlReady ? onIlReady() : true;
    fe_wrapup_part_2();
    fe_cleanup();

    res.success = walkOk;
    if (!walkOk && res.errorMessage.empty())
    {
        res.errorMessage = "Failed to lower EDG IL to EzMir";
    }
    return res;
}

EdgParseResult EdgWrapper::parseString(std::string_view sourceCode,
                                       std::string_view virtualFileName,
                                       const std::function<bool()> &onIlReady)
{
    namespace fs = std::filesystem;
    static std::atomic<uint64_t> counter{0};
    std::error_code ec;
    const fs::path tempDir = fs::temp_directory_path(ec) / "ezc_edg_tmp";
    fs::create_directories(tempDir, ec);

    const std::string baseName = fs::path(virtualFileName).filename().string();
    const fs::path tempFile = tempDir / (std::to_string(counter.fetch_add(1)) + "_" +
                                         (baseName.empty() ? "input.c" : baseName));

    {
        std::ofstream ofs(tempFile, std::ios::binary);
        if (!ofs)
        {
            EdgParseResult err;
            err.virtualFileName = std::string(virtualFileName);
            err.errorMessage = "Failed to create temporary source file for EDG";
            return err;
        }
        ofs.write(sourceCode.data(), static_cast<std::streamsize>(sourceCode.size()));
    }

    EdgParseResult res = parseFile(tempFile.string(), onIlReady);
    res.virtualFileName = std::string(virtualFileName);
    fs::remove(tempFile, ec);
    return res;
}

} // namespace EzCompiler::CFrontend
