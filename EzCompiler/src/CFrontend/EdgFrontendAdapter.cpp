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
                    if (pTy->isStruct() || pTy->getKind() == MirTypeKind::Array)
                    {
                        pTy = outMirCtx.getTypeTable()->getPtr(pTy);
                    }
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

    // 2.5. Populate global variable initializers (after both globalVars and functions are registered).
    for (a_variable_ptr v = primaryScope->variables; v != nullptr; v = v->next)
    {
        if (v->storage_class == sc_typedef || v->init_kind != initk_static || v->initializer.constant == nullptr)
        {
            continue;
        }
        auto git = globalVars.find(v);
        if (git == globalVars.end() || !git->second)
        {
            continue;
        }
        MirGlobalVar *gv = git->second;
        MirType *mirTy = typeMapper.mapType(v->type);
        if (!mirTy || mirTy == outMirCtx.getTypeTable()->_void())
        {
            mirTy = outMirCtx.getTypeTable()->i8();
        }
        a_constant_ptr c = v->initializer.constant;
        MirOperandBuilder ob(&outMirCtx);
        if (c->kind == ck_integer)
        {
            a_boolean ovf = FALSE;
            a_host_large_integer val = value_of_integer_constant(c, &ovf);
            MirType *intTy = (mirTy->getKind() == MirTypeKind::Pointer)
                                     ? outMirCtx.getTypeTable()->i64()
                                     : mirTy;
            if (MirOperand *initOp = ob.buildInt(intTy, FlexInt(static_cast<int64_t>(val), intTy->getTotalSizeInBits())))
            {
                gv->setInitializer(initOp);
            }
        }
        else if (c->kind == ck_float)
        {
            double dv = 0.0;
            std::memcpy(&dv, &c->variant.float_value,
                        std::min(sizeof(dv), sizeof(c->variant.float_value)));
            gv->setInitializer(ob.buildFloat(mirTy, FlexFloat(dv)));
        }
        else
        {
            std::vector<uint8_t> rawBuf;
            serializeEdgStaticConstant(outMirCtx, typeMapper, globalVars, functions, c, mirTy, rawBuf, gv);
            if (!rawBuf.empty())
            {
                gv->setRawBytes(std::move(rawBuf));
            }
        }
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

namespace CFrontend
{
void serializeEdgStaticConstant(
        MirBuilderContext &outMirCtx,
        EdgTypeMapper &typeMapper,
        const std::unordered_map<const edg::a_variable *, MirGlobalVar *> &globalVars,
        const std::unordered_map<const edg::a_routine *, MirFunction *> &functions,
        edg::a_constant *c,
        MirType *expectedTy,
        std::vector<uint8_t> &buf,
        MirGlobalVar *targetGv)
{
    if (!c)
    {
        return;
    }
    switch (c->kind)
    {
        case ck_integer:
        {
            a_boolean ovf = FALSE;
            const uint64_t val = static_cast<uint64_t>(value_of_integer_constant(c, &ovf));
            size_t bytes = expectedTy ? (expectedTy->getTotalSizeInBits() + 7) / 8 : 8;
            if (bytes == 0) bytes = 1;
            if (bytes > 8) bytes = 8;
            for (size_t b = 0; b < bytes; ++b)
            {
                buf.push_back(static_cast<uint8_t>((val >> (b * 8)) & 0xFF));
            }
            break;
        }
        case ck_float:
        {
            double dv = 0.0;
            std::memcpy(&dv, &c->variant.float_value,
                        std::min(sizeof(dv), sizeof(c->variant.float_value)));
            const size_t bytes = expectedTy ? (expectedTy->getTotalSizeInBits() + 7) / 8 : 8;
            if (bytes == 4)
            {
                float fv = static_cast<float>(dv);
                const auto *p = reinterpret_cast<const uint8_t *>(&fv);
                buf.insert(buf.end(), p, p + 4);
            }
            else
            {
                const auto *p = reinterpret_cast<const uint8_t *>(&dv);
                buf.insert(buf.end(), p, p + 8);
            }
            break;
        }
        case ck_string:
        {
            const char *strData = c->variant.string.value ? c->variant.string.value : "";
            const size_t strLen = static_cast<size_t>(c->variant.string.length);
            const size_t targetBytes = expectedTy ? (expectedTy->getTotalSizeInBits() + 7) / 8 : strLen;
            if (expectedTy && expectedTy->getKind() == MirTypeKind::Pointer)
            {
                MirType *arrTy = outMirCtx.getTypeTable()->getArray(
                        outMirCtx.getTypeTable()->i8(), strLen > 0 ? strLen : 1);
                std::string sName = ".str.init." + std::to_string(reinterpret_cast<uintptr_t>(c));
                MirGlobalVarBuilder sgb(&outMirCtx);
                MirGlobalVar *sgv = sgb.build(MirLinkage::Internal, arrTy,
                                              std::pmr::string(sName, outMirCtx.getGlobalAllocator()), nullptr);
                if (sgv)
                {
                    sgv->setConstant(true);
                    if (strLen > 0)
                    {
                        sgv->setRawBytes(std::vector<uint8_t>(
                                reinterpret_cast<const uint8_t *>(strData),
                                reinterpret_cast<const uint8_t *>(strData) + strLen));
                    }
                    else
                    {
                        sgv->setRawBytes({ 0 });
                    }
                    outMirCtx.appendGlobalVar(sgv);
                    targetGv->addRelocation(buf.size(), std::string(sgv->getName()), 0);
                }
                buf.insert(buf.end(), 8, 0);
            }
            else
            {
                const size_t copyLen = std::min(strLen, targetBytes);
                buf.insert(buf.end(),
                           reinterpret_cast<const uint8_t *>(strData),
                           reinterpret_cast<const uint8_t *>(strData) + copyLen);
                if (targetBytes > copyLen)
                {
                    buf.insert(buf.end(), targetBytes - copyLen, 0);
                }
            }
            break;
        }
        case ck_address:
        {
            std::string symName;
            int64_t addend = static_cast<int64_t>(c->variant.address.offset);
            if (c->variant.address.kind == abk_variable && c->variant.address.variant.variable)
            {
                if (auto git = globalVars.find(c->variant.address.variant.variable);
                    git != globalVars.end() && git->second)
                {
                    symName = std::string(git->second->getName());
                }
            }
            else if (c->variant.address.kind == abk_routine && c->variant.address.variant.routine)
            {
                if (auto fit = functions.find(c->variant.address.variant.routine);
                    fit != functions.end() && fit->second)
                {
                    symName = std::string(fit->second->getName());
                }
            }
            else if (c->variant.address.kind == abk_constant && c->variant.address.variant.constant)
            {
                a_constant_ptr targetConst = c->variant.address.variant.constant;
                if (targetConst->kind == ck_string)
                {
                    const char *strData = targetConst->variant.string.value ? targetConst->variant.string.value : "";
                    const size_t strLen = static_cast<size_t>(targetConst->variant.string.length);
                    MirType *arrTy = outMirCtx.getTypeTable()->getArray(
                            outMirCtx.getTypeTable()->i8(), strLen > 0 ? strLen : 1);
                    std::string sName = ".str.init." + std::to_string(reinterpret_cast<uintptr_t>(targetConst));
                    MirGlobalVarBuilder sgb(&outMirCtx);
                    MirGlobalVar *sgv = sgb.build(MirLinkage::Internal, arrTy,
                                                  std::pmr::string(sName, outMirCtx.getGlobalAllocator()), nullptr);
                    if (sgv)
                    {
                        sgv->setConstant(true);
                        if (strLen > 0)
                        {
                            sgv->setRawBytes(std::vector<uint8_t>(
                                    reinterpret_cast<const uint8_t *>(strData),
                                    reinterpret_cast<const uint8_t *>(strData) + strLen));
                        }
                        else
                        {
                            sgv->setRawBytes({ 0 });
                        }
                        outMirCtx.appendGlobalVar(sgv);
                        symName = std::string(sgv->getName());
                    }
                }
            }
            if (!symName.empty())
            {
                targetGv->addRelocation(buf.size(), std::move(symName), addend);
            }
            buf.insert(buf.end(), 8, 0);
            break;
        }
        case ck_aggregate:
        {
            const size_t startSize = buf.size();
            a_type_ptr aggTy = c->type ? skip_typerefs(c->type) : nullptr;
            a_field_ptr field = (aggTy && aggTy->kind == tk_struct)
                                        ? aggTy->variant.class_struct_union.field_list
                                        : nullptr;
            for (a_constant_ptr elem = c->variant.aggregate.first_constant; elem != nullptr; elem = elem->next)
            {
                if (field)
                {
                    const size_t curOff = buf.size() - startSize;
                    if (curOff < static_cast<size_t>(field->offset))
                    {
                        buf.insert(buf.end(), static_cast<size_t>(field->offset) - curOff, 0);
                    }
                    field = field->next;
                }
                MirType *elemTy = elem->type ? typeMapper.mapType(elem->type) : nullptr;
                serializeEdgStaticConstant(outMirCtx, typeMapper, globalVars, functions, elem, elemTy, buf, targetGv);
            }
            const size_t targetBytes = expectedTy ? (expectedTy->getTotalSizeInBits() + 7) / 8 : 0;
            if (targetBytes > (buf.size() - startSize))
            {
                buf.insert(buf.end(), targetBytes - (buf.size() - startSize), 0);
            }
            break;
        }
        default:
            break;
    }
}
} // namespace CFrontend

} // namespace EzCompiler
