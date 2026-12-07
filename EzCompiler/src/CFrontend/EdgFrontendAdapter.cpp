#include "CFrontend/EdgFrontendAdapter.h"
#include "CFrontend/EdgFunctionLowerer.h"
#include "CFrontend/EdgTypeMapper.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "DriverContext.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "GlobalVar/MirGlobalVar.h"
#include "GlobalVar/MirGlobalVarBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

// EDG headers (isolated to this .cpp)
#include "fe_common.h"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace edg;

namespace EzCompiler
{

using namespace CFrontend;

EdgFrontendAdapter::EdgFrontendAdapter() = default;

std::string EdgFrontendAdapter::getBundledFreestandingIncludeDir()
{
#ifdef EZPACKER_FREESTANDING_INCLUDE_DIR
    return EZPACKER_FREESTANDING_INCLUDE_DIR;
#else
    return {};
#endif
}

std::string EdgFrontendAdapter::getBundledHostedIncludeDir()
{
#ifdef EZPACKER_MUSL_INCLUDE_DIR
    return EZPACKER_MUSL_INCLUDE_DIR;
#else
    return {};
#endif
}

std::string EdgFrontendAdapter::getBundledHostedCompatIncludeDir()
{
#ifdef EZPACKER_MUSL_COMPAT_INCLUDE_DIR
    return EZPACKER_MUSL_COMPAT_INCLUDE_DIR;
#else
    return {};
#endif
}

void EdgFrontendAdapter::setHostedMode(bool hosted)
{
    m_wrapper.setHostedMode(hosted);
}

void EdgFrontendAdapter::addIncludePath(std::string_view path)
{
    m_wrapper.addIncludePath(path);
}

void EdgFrontendAdapter::defineMacro(std::string_view name, std::string_view value)
{
    m_wrapper.defineMacro(name, value);
}

bool EdgFrontendAdapter::compileSourceToMir(DriverContext &ctx,
                                            std::string_view sourcePath,
                                            MirBuilderContext &outMirCtx)
{
    m_wrapper.setTargetTriple(ctx.getOptions().target);
    m_wrapper.setHostedMode(!ctx.getOptions().freestanding);
    auto res = m_wrapper.parseFile(sourcePath, [&]() { return lowerIlToMir(ctx, outMirCtx); });
    if (!res.success)
    {
        ctx.getDiagCollector()->error("EdgFrontend", "{}", res.errorMessage);
        return false;
    }
    return true;
}

bool EdgFrontendAdapter::compileStringToMir(DriverContext &ctx,
                                            std::string_view sourceCode,
                                            MirBuilderContext &outMirCtx,
                                            std::string_view virtualFileName)
{
    m_wrapper.setTargetTriple(ctx.getOptions().target);
    m_wrapper.setHostedMode(!ctx.getOptions().freestanding);
    auto res = m_wrapper.parseString(sourceCode, virtualFileName, [&]() { return lowerIlToMir(ctx, outMirCtx); });
    if (!res.success)
    {
        ctx.getDiagCollector()->error("EdgFrontend", "{}", res.errorMessage);
        return false;
    }
    return true;
}

bool EdgFrontendAdapter::lowerIlToMir(DriverContext &ctx, MirBuilderContext &outMirCtx)
{
    a_scope_ptr primaryScope = il_header.primary_scope;
    if (!primaryScope)
    {
        return false;
    }

    EdgTypeMapper typeMapper(outMirCtx.getTypeTable());
    std::unordered_map<const a_variable *, MirGlobalVar *> globalVars;
    std::unordered_map<const a_routine *, MirFunction *> functions;

    // 1. Lower global variables.
    for (a_variable_ptr v = primaryScope->variables; v != nullptr; v = v->next)
    {
        if (v->storage_class == sc_typedef)
        {
            continue;
        }
        std::string name = v->source_corresp.name ? std::string(v->source_corresp.name) : "";
        if (name.empty())
        {
            continue;
        }
        MirType *mirTy = typeMapper.mapType(v->type);
        if (!mirTy || mirTy == outMirCtx.getTypeTable()->_void())
        {
            mirTy = outMirCtx.getTypeTable()->i8();
        }
        MirLinkage linkage = (v->storage_class == sc_static) ? MirLinkage::Internal : MirLinkage::External;
        MirGlobalVarBuilder gb(&outMirCtx);
        gb.setIsDeclaration(v->storage_class == sc_extern);
        gb.setConstant(false);
        if (v->init_kind == initk_static && v->initializer.constant != nullptr)
        {
            a_constant_ptr c = v->initializer.constant;
            MirOperandBuilder ob(&outMirCtx);
            if (c->kind == ck_integer)
            {
                a_boolean ovf = FALSE;
                a_host_large_integer val = value_of_integer_constant(c, &ovf);
                gb.setInitializer(ob.buildInt(mirTy, FlexInt(static_cast<int64_t>(val), mirTy->getTotalSizeInBits())));
            }
            else if (c->kind == ck_float)
            {
                gb.setInitializer(ob.buildFloat(mirTy, FlexFloat(0.0)));
            }
        }
        MirGlobalVar *gv = gb.build(linkage, mirTy, std::pmr::string(name, outMirCtx.getGlobalAllocator()), nullptr);
        if (gv)
        {
            outMirCtx.appendGlobalVar(gv);
        }
        globalVars[v] = gv;
    }

    // 2. Declare all routines (use declare() for bodyless declarations, build() for definitions).
    for (a_routine_ptr r = primaryScope->routines; r != nullptr; r = r->next)
    {
        std::string name = r->source_corresp.name ? std::string(r->source_corresp.name) : "";
        if (name.empty() || name == "__builtin_compare_and_swap" ||
            name == "__builtin_atomic_exchange" || name == "__builtin_alloca")
        {
            continue;
        }
        a_type_ptr rTy = skip_typerefs(r->type);
        MirType *retTy = (rTy && rTy->kind == tk_routine)
                                 ? typeMapper.mapType(rTy->variant.routine.return_type)
                                 : outMirCtx.getTypeTable()->_void();
        if (!retTy)
        {
            retTy = outMirCtx.getTypeTable()->_void();
        }

        std::pmr::vector<MirRegister *> paramRegs(outMirCtx.getGlobalAllocator());
        MirOperandBuilder ob(&outMirCtx);
        if (rTy && rTy->kind == tk_routine && rTy->variant.routine.extra_info)
        {
            for (a_param_type_ptr p = rTy->variant.routine.extra_info->param_type_list; p != nullptr; p = p->next)
            {
                MirType *pTy = typeMapper.mapType(p->type);
                if (pTy && pTy != outMirCtx.getTypeTable()->_void())
                {
                    paramRegs.push_back(ob.buildVReg(pTy, "arg"));
                }
            }
        }

        MirLinkage linkage = (r->storage_class == sc_static || r->is_inline) ? MirLinkage::Internal : MirLinkage::External;
        bool hasBody = (r->defined && r->memory_region != NULL_region_number &&
                        il_header.region_scope_entry != nullptr &&
                        il_header.region_scope_entry[r->memory_region] != nullptr);
        MirFunctionBuilder fb(&outMirCtx);
        MirFunction *mf = hasBody
                                  ? fb.build(retTy, {}, name, linkage)
                                  : fb.declare(retTy, std::initializer_list<MirRegister *>{}, name, linkage);
        auto &paramsMut = const_cast<std::pmr::list<MirRegister *> &>(mf->getParameters());
        for (MirRegister *pReg : paramRegs)
        {
            paramsMut.push_back(pReg);
        }
        functions[r] = mf;
    }

    // 3. Lower routine bodies.
    for (a_routine_ptr r = primaryScope->routines; r != nullptr; r = r->next)
    {
        if (!r->defined || r->memory_region == NULL_region_number ||
            il_header.region_scope_entry == nullptr)
        {
            continue;
        }
        a_scope_ptr fnScope = il_header.region_scope_entry[r->memory_region];
        if (!fnScope)
        {
            continue;
        }
        auto it = functions.find(r);
        if (it == functions.end())
        {
            continue;
        }
        EdgFunctionLowerer lowerer(ctx, outMirCtx, it->second, r, fnScope,
                                   typeMapper, globalVars, functions);
        if (!lowerer.lower())
        {
            return false;
        }
    }

    return true;
}

} // namespace EzCompiler
