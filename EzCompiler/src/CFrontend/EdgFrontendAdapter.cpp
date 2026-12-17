#include "CFrontend/EdgFrontendAdapter.h"
#include "CFrontend/EdgFunctionLowerer.h"
#include "CFrontend/EdgTypeMapper.h"
#include "Builder/MirBuilderContext.h"
#include "Debug/MirDebugMetadata.h"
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

#include <filesystem>
#include <functional>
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
        if (retTy && retTy->isStruct() && ((retTy->getTotalSizeInBits() + 7) / 8) > 8)
        {
            MirType *sretPtrTy = outMirCtx.getTypeTable()->getPtr(retTy);
            paramRegs.push_back(ob.buildVReg(sretPtrTy, "__sret"));
            retTy = sretPtrTy;
        }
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

    // 3. Lower routine bodies (and collect debug metadata when requested).
    const bool emitDebug = ctx.getOptions().emitDebugInfo();
    MirDebugMetadata *debugMeta = emitDebug ? outMirCtx.getOrCreateDebugMetadata() : nullptr;
    uint32_t defaultFileId = 0;
    std::unordered_map<const a_type *, uint64_t> debugTypeCache;
    uint64_t nextDebugTypeId = 1;

    if (debugMeta)
    {
        debugMeta->compileUnit.language = EzCore::Debug::DebugLanguage::C11;
        debugMeta->compileUnit.level = ctx.getOptions().debugLevel;
        std::error_code cwdEc;
        debugMeta->compileUnit.compDir = std::filesystem::current_path(cwdEc).string();
        debugMeta->compileUnit.mainFile = ctx.getOptions().inputFilePath;
        if (ctx.getOptions().target.isRiscV())
        {
            debugMeta->compileUnit.arch = EzCore::Debug::DebugCompileUnit::TargetArch::RiscV64;
        }
        else if (ctx.getOptions().target.isAArch64())
        {
            debugMeta->compileUnit.arch = EzCore::Debug::DebugCompileUnit::TargetArch::AArch64;
        }
        else
        {
            debugMeta->compileUnit.arch = EzCore::Debug::DebugCompileUnit::TargetArch::X86_64;
        }
        debugMeta->compileUnit.pointerSize = 8;
        debugMeta->compileUnit.isLittleEndian = true;
        if (!debugMeta->compileUnit.mainFile.empty())
        {
            defaultFileId = debugMeta->compileUnit.addOrGetFile(debugMeta->compileUnit.mainFile);
        }
    }

    auto debugLocFromEdgPos = [&](const a_source_position &pos) -> EzCore::Debug::DebugSourceLoc {
        EzCore::Debug::DebugSourceLoc loc;
        loc.fileId = defaultFileId;
        loc.line = 1;
        loc.column = pos.column > 0 ? static_cast<uint32_t>(pos.column) : 1;
        if (debugMeta && pos.seq != 0)
        {
            a_line_number lineNum = 0;
            a_boolean atEof = FALSE;
            if (a_source_file_ptr sf = source_file_for_seq(pos.seq, &lineNum, &atEof, FALSE))
            {
                const char *fname = sf->full_name;
                if (fname && fname[0] != '\0')
                {
                    loc.fileId = debugMeta->compileUnit.addOrGetFile(fname);
                }
                if (lineNum > 0)
                {
                    loc.line = static_cast<uint32_t>(lineNum);
                }
            }
        }
        return loc;
    };

    std::function<uint64_t(const a_type *)> registerEdgType = [&](const a_type *rawTy) -> uint64_t {
        if (!debugMeta || !rawTy)
        {
            return 0;
        }
        const a_type *ty = skip_typerefs(const_cast<a_type *>(rawTy));
        if (!ty || ty->kind == tk_void)
        {
            return 0;
        }
        if (auto it = debugTypeCache.find(ty); it != debugTypeCache.end())
        {
            return it->second;
        }
        const uint64_t typeId = nextDebugTypeId++;
        debugTypeCache[ty] = typeId;

        EzCore::Debug::DebugType dt;
        dt.typeId = typeId;
        dt.sizeInBytes = static_cast<uint64_t>(ty->size);
        dt.alignment = ty->alignment > 0 ? static_cast<uint32_t>(ty->alignment) : 1;
        dt.declLoc = debugLocFromEdgPos(ty->source_corresp.decl_position);
        if (ty->source_corresp.name && ty->source_corresp.name[0] != '\0')
        {
            dt.name = ty->source_corresp.name;
        }

        switch (ty->kind)
        {
            case tk_integer:
            {
                const bool isBool = (ty->variant.integer.bool_type != FALSE);
                const bool isSigned = (int_kind_is_signed[ty->variant.integer.int_kind] != FALSE);
                if (isBool)
                {
                    dt.kind = EzCore::RttiTypeKind::Boolean;
                    dt.encoding = EzCore::Debug::DebugBaseEncoding::Boolean;
                    if (dt.name.empty()) dt.name = "_Bool";
                }
                else if (isSigned)
                {
                    dt.kind = EzCore::RttiTypeKind::SignedInt;
                    dt.encoding = (dt.sizeInBytes == 1) ? EzCore::Debug::DebugBaseEncoding::SignedChar
                                                        : EzCore::Debug::DebugBaseEncoding::Signed;
                    if (dt.name.empty())
                    {
                        dt.name = (dt.sizeInBytes == 1) ? "char"
                                  : (dt.sizeInBytes == 2) ? "short"
                                  : (dt.sizeInBytes == 4) ? "int"
                                                          : "long";
                    }
                }
                else
                {
                    dt.kind = EzCore::RttiTypeKind::UnsignedInt;
                    dt.encoding = (dt.sizeInBytes == 1) ? EzCore::Debug::DebugBaseEncoding::UnsignedChar
                                                        : EzCore::Debug::DebugBaseEncoding::Unsigned;
                    if (dt.name.empty())
                    {
                        dt.name = (dt.sizeInBytes == 1) ? "unsigned char"
                                  : (dt.sizeInBytes == 2) ? "unsigned short"
                                  : (dt.sizeInBytes == 4) ? "unsigned int"
                                                          : "unsigned long";
                    }
                }
                break;
            }
            case tk_float:
                dt.kind = EzCore::RttiTypeKind::Float;
                dt.encoding = EzCore::Debug::DebugBaseEncoding::Float;
                if (dt.name.empty())
                {
                    dt.name = (dt.sizeInBytes == 4) ? "float" : "double";
                }
                break;
            case tk_pointer:
                dt.kind = EzCore::RttiTypeKind::Pointer;
                if (dt.sizeInBytes == 0) dt.sizeInBytes = 8;
                dt.referencedTypeId = registerEdgType(ty->variant.pointer.type);
                break;
            case tk_array:
                dt.kind = EzCore::RttiTypeKind::Array;
                dt.referencedTypeId = registerEdgType(ty->variant.array.element_type);
                if (!ty->variant.array.is_vla)
                {
                    dt.arrayLength = static_cast<uint64_t>(ty->variant.array.variant.number_of_elements);
                }
                break;
            case tk_struct:
            case tk_union:
                dt.kind = (ty->kind == tk_union) ? EzCore::RttiTypeKind::Union : EzCore::RttiTypeKind::Struct;
                for (a_field_ptr f = ty->variant.class_struct_union.field_list; f != nullptr; f = f->next)
                {
                    EzCore::Debug::DebugMember m;
                    m.name = (f->source_corresp.name && f->source_corresp.name[0] != '\0')
                                     ? std::string(f->source_corresp.name)
                                     : std::string("field");
                    m.typeId = registerEdgType(f->type);
                    m.byteOffset = static_cast<uint32_t>(f->offset);
                    if (f->is_bit_field)
                    {
                        m.isBitfield = true;
                        m.bitWidth = static_cast<uint16_t>(f->bit_size);
                        m.bitOffset = static_cast<uint16_t>(f->offset_bit_remainder);
                    }
                    dt.members.push_back(std::move(m));
                }
                break;
            case tk_routine:
                dt.kind = EzCore::RttiTypeKind::Function;
                dt.returnTypeId = registerEdgType(ty->variant.routine.return_type);
                if (ty->variant.routine.extra_info)
                {
                    for (a_param_type_ptr p = ty->variant.routine.extra_info->param_type_list; p != nullptr; p = p->next)
                    {
                        dt.paramTypeIds.push_back(registerEdgType(p->type));
                    }
                }
                break;
            default:
                dt.kind = EzCore::RttiTypeKind::Unknown;
                break;
        }
        debugMeta->compileUnit.addType(std::move(dt));
        return typeId;
    };

    if (debugMeta)
    {
        // Register primary-scope named types and global variables.
        for (a_type_ptr t = primaryScope->types; t != nullptr; t = t->next)
        {
            if (t->kind == tk_struct || t->kind == tk_union)
            {
                registerEdgType(t);
            }
        }
        for (a_variable_ptr v = primaryScope->variables; v != nullptr; v = v->next)
        {
            if (v->storage_class == sc_typedef || v->storage_class == sc_extern)
            {
                continue;
            }
            auto git = globalVars.find(v);
            if (git == globalVars.end() || !git->second)
            {
                continue;
            }
            MirDebugGlobalBinding gb;
            gb.gvarId = git->second->getId();
            gb.name = std::string(git->second->getName());
            gb.typeId = registerEdgType(v->type);
            gb.declLoc = debugLocFromEdgPos(v->source_corresp.decl_position);
            gb.isExternal = (v->storage_class != sc_static);
            gb.isConstant = git->second->isConstant();
            debugMeta->globalBindings.push_back(std::move(gb));
        }
    }

    std::unordered_map<const a_source_file *, size_t> sourceFileIdCache;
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
                                   typeMapper, globalVars, functions, &sourceFileIdCache);
        if (!lowerer.lower())
        {
            return false;
        }

        if (debugMeta)
        {
            MirFunction *mf = it->second;
            MirDebugFuncBinding fb;
            fb.funcId = mf->getId();
            fb.name = std::string(mf->getName());
            a_type_ptr rTy = skip_typerefs(r->type);
            fb.returnTypeId = (rTy && rTy->kind == tk_routine)
                                      ? registerEdgType(rTy->variant.routine.return_type)
                                      : 0;
            fb.declLoc = debugLocFromEdgPos(r->source_corresp.decl_position);
            fb.isExternal = (mf->getLinkage() != MirLinkage::Internal);
            debugMeta->funcBindings.push_back(fb);

            // Bind formal parameters.
            uint32_t paramIdx = 0;
            auto paramRegIt = mf->getParameters().begin();
            if (rTy && rTy->kind == tk_routine)
            {
                MirType *origRetTy = typeMapper.mapType(rTy->variant.routine.return_type);
                if (origRetTy && origRetTy->isStruct() && ((origRetTy->getTotalSizeInBits() + 7) / 8) > 8 &&
                    paramRegIt != mf->getParameters().end())
                {
                    ++paramRegIt;
                }
            }
            for (a_variable_ptr p = fnScope->variant.routine.parameters; p != nullptr; p = p->next)
            {
                MirDebugVarBinding vb;
                vb.funcName = fb.name;
                vb.varName = (p->source_corresp.name && p->source_corresp.name[0] != '\0')
                                     ? std::string(p->source_corresp.name)
                                     : ("arg" + std::to_string(paramIdx));
                vb.typeId = registerEdgType(p->type);
                vb.isParameter = true;
                vb.paramIndex = paramIdx;
                vb.declLoc = debugLocFromEdgPos(p->source_corresp.decl_position);
                if (paramRegIt != mf->getParameters().end() && *paramRegIt)
                {
                    vb.vregId = (*paramRegIt)->getRef().getId();
                    ++paramRegIt;
                }
                else if (auto *reg = dynamic_cast<MirRegister *>(lowerer.getLocalOperand(p)))
                {
                    vb.vregId = reg->getRef().getId();
                }
                debugMeta->varBindings.push_back(std::move(vb));
                ++paramIdx;
            }

            // Bind all lowered local variables (covers nested block scopes and -O0 stack slots).
            std::unordered_set<const a_variable *> paramSet;
            for (a_variable_ptr p = fnScope->variant.routine.parameters; p != nullptr; p = p->next)
            {
                paramSet.insert(p);
            }
            for (const auto &[v, localOp] : lowerer.getLocals())
            {
                if (!v || paramSet.contains(v))
                {
                    continue;
                }
                if (v->storage_class == sc_typedef || v->storage_class == sc_extern || v->storage_class == sc_static)
                {
                    continue;
                }
                if (!v->source_corresp.name || v->source_corresp.name[0] == '\0')
                {
                    continue;
                }
                MirDebugVarBinding vb;
                vb.funcName = fb.name;
                vb.varName = v->source_corresp.name;
                vb.typeId = registerEdgType(v->type);
                vb.isParameter = false;
                vb.declLoc = debugLocFromEdgPos(v->source_corresp.decl_position);
                if (auto stackId = lowerer.getLocalStackObjId(v); stackId.has_value())
                {
                    vb.stackObjId = *stackId;
                }
                else if (auto *ref = dynamic_cast<MirReference *>(localOp); ref && ref->isStackFrameObject())
                {
                    vb.stackObjId = ref->getRefId();
                }
                else if (auto *reg = dynamic_cast<MirRegister *>(localOp))
                {
                    vb.vregId = reg->getRef().getId();
                }
                debugMeta->varBindings.push_back(std::move(vb));
            }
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
                std::string sName = ".str.init." + std::to_string(outMirCtx.getGlobalVars().size());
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
                    std::string sName = ".str.init." + std::to_string(outMirCtx.getGlobalVars().size());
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
        case ck_init_repeat:
        {
            a_constant_ptr rep = c->variant.init_repeat.constant;
            const size_t count = static_cast<size_t>(c->variant.init_repeat.count);
            MirType *repTy = (rep && rep->type) ? typeMapper.mapType(rep->type) : expectedTy;
            for (size_t i = 0; i < count; ++i)
            {
                serializeEdgStaticConstant(outMirCtx, typeMapper, globalVars, functions, rep, repTy, buf, targetGv);
            }
            break;
        }
        default:
            break;
    }
}
} // namespace CFrontend

} // namespace EzCompiler
