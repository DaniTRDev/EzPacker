#include "CFrontend/EdgFunctionLowerer.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "DriverContext.h"
#include "FlexNumber/FlexInt.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionStackFrame.h"
#include "GlobalVar/MirGlobalVar.h"
#include "GlobalVar/MirGlobalVarBuilder.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

// EDG headers (isolated to this .cpp)
#include "fe_common.h"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace edg;

namespace EzCompiler::CFrontend
{

namespace
{

bool isBlockTerminated(const MirBlock *block)
{
    if (!block || block->getInstrCount() == 0)
    {
        return false;
    }
    const MirInstruction *last = block->back();
    return last && bool(last->getFlags() & MirInstructionFlags::IsTerminator);
}

bool isSignedIntType(const a_type *ty)
{
    if (!ty)
    {
        return true;
    }
    ty = skip_typerefs(const_cast<a_type *>(ty));
    if (!ty || ty->kind != tk_integer)
    {
        return false;
    }
    return int_kind_is_signed[ty->variant.integer.int_kind] != FALSE;
}

bool isFloatType(const a_type *ty)
{
    if (!ty)
    {
        return false;
    }
    ty = skip_typerefs(const_cast<a_type *>(ty));
    return ty && ty->kind == tk_float;
}

bool isIntTy(MirTypeTable *tt, MirType *t)
{
    return t == tt->i1() || t == tt->i8() || t == tt->i16() || t == tt->i32() || t == tt->i64();
}

MirOperand *makeZero(MirBuilderContext &ctx, MirType *ty)
{
    MirTypeTable *tt = ctx.getTypeTable();
    MirType *safeTy = (ty && ty != tt->_void()) ? ty : tt->i64();
    MirOperandBuilder ob(&ctx);
    if (safeTy == tt->f32() || safeTy == tt->f64())
    {
        return ob.buildFloat(safeTy, FlexFloat(0.0));
    }
    if (!isIntTy(tt, safeTy))
    {
        return ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(0), 64));
    }
    return ob.buildInt(safeTy, FlexInt(static_cast<int64_t>(0), safeTy->getTotalSizeInBits()));
}

MirOperand *toMemOperand(MirBuilderContext &ctx, MirBlock *blk, MirType *valTy, MirOperand *addr)
{
    if (!addr)
    {
        return nullptr;
    }
    if (dynamic_cast<MirMemory *>(addr) != nullptr)
    {
        return addr;
    }
    MirType *safeTy = (valTy && valTy != ctx.getTypeTable()->_void()) ? valTy : ctx.getTypeTable()->i64();
    MirType *ptrTy = ctx.getTypeTable()->getPtr(safeTy);
    if (auto *reg = dynamic_cast<MirRegister *>(addr))
    {
        if (reg->getMirType() && reg->getMirType()->getKind() == MirTypeKind::Pointer)
        {
            return MirOperandBuilder(&ctx).buildMem(safeTy, reg, FlexInt(static_cast<int64_t>(0), 64));
        }
        MirOperandBuilder ob(&ctx);
        MirOperand *ptrReg = ob.buildVReg(ptrTy, "ptr");
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { ptrReg, reg });
        return ob.buildMem(safeTy, static_cast<MirRegister *>(ptrReg), FlexInt(static_cast<int64_t>(0), 64));
    }
    MirOperandBuilder ob(&ctx);
    MirOperand *tmp = ob.buildVReg(ctx.getTypeTable()->i64(), "addr_lit");
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { tmp, addr });
    MirOperand *ptrReg = ob.buildVReg(ptrTy, "ptr");
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { ptrReg, tmp });
    return ob.buildMem(safeTy, static_cast<MirRegister *>(ptrReg), FlexInt(static_cast<int64_t>(0), 64));
}

MirOperand *emitUnary(MirBuilderContext &ctx, MirBlock *blk, MirInstructionOpCode op, MirType *ty, MirOperand *src)
{
    MirType *safeTy = (ty && ty != ctx.getTypeTable()->_void()) ? ty : ctx.getTypeTable()->i64();
    MirOperand *safeSrc = src ? src : makeZero(ctx, safeTy);
    if ((op == MirInstructionOpCode::SEXT || op == MirInstructionOpCode::ZEXT ||
         op == MirInstructionOpCode::TRUNC || op == MirInstructionOpCode::MOV) &&
        dynamic_cast<MirRegister *>(safeSrc) == nullptr)
    {
        MirOperandBuilder ob2(&ctx);
        MirType *srcTy = safeSrc->getMirType() ? safeSrc->getMirType() : safeTy;
        MirOperand *tmp = ob2.buildVReg(srcTy, "lit");
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { tmp, safeSrc });
        safeSrc = tmp;
    }
    MirOperandBuilder ob(&ctx);
    MirOperand *dst = ob.buildVReg(safeTy, "tmp");
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(op, nullptr, { dst, safeSrc });
    return dst;
}

MirOperand *emitBinary(MirBuilderContext &ctx, MirBlock *blk, MirInstructionOpCode op, MirType *ty, MirOperand *a, MirOperand *b)
{
    MirType *safeTy = (ty && ty != ctx.getTypeTable()->_void()) ? ty : ctx.getTypeTable()->i64();
    MirOperand *safeA = a ? a : makeZero(ctx, safeTy);
    MirOperand *safeB = b ? b : makeZero(ctx, safeTy);
    if (dynamic_cast<MirRegister *>(safeA) == nullptr)
    {
        MirOperandBuilder ob2(&ctx);
        MirType *aTy = safeA->getMirType() ? safeA->getMirType() : safeTy;
        MirOperand *tmp = ob2.buildVReg(aTy, "lhs");
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { tmp, safeA });
        safeA = tmp;
    }
    if (safeA->getMirType() && safeB->getMirType() &&
        safeA->getMirType()->getTotalSizeInBits() != safeB->getMirType()->getTotalSizeInBits())
    {
        if (isIntTy(ctx.getTypeTable(), safeB->getMirType()))
        {
            MirType *targetIntTy = isIntTy(ctx.getTypeTable(), safeA->getMirType())
                                           ? safeA->getMirType()
                                           : ctx.getTypeTable()->i64();
            MirType *bTy = safeB->getMirType();
            MirOperandBuilder ob2(&ctx);
            MirOperand *bReg = safeB;
            if (dynamic_cast<MirRegister *>(bReg) == nullptr)
            {
                MirOperand *tmp = ob2.buildVReg(bTy, "lit");
                MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { tmp, bReg });
                bReg = tmp;
            }
            if (bTy->getTotalSizeInBits() != targetIntTy->getTotalSizeInBits())
            {
                MirOperand *conv = ob2.buildVReg(targetIntTy, "conv");
                MirInstructionOpCode cop = (bTy->getTotalSizeInBits() < targetIntTy->getTotalSizeInBits())
                                                   ? MirInstructionOpCode::ZEXT
                                                   : MirInstructionOpCode::TRUNC;
                MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(cop, nullptr, { conv, bReg });
                safeB = conv;
            }
        }
        else if (isIntTy(ctx.getTypeTable(), safeA->getMirType()))
        {
            MirType *targetIntTy = ctx.getTypeTable()->i64();
            MirType *aTy = safeA->getMirType();
            if (aTy->getTotalSizeInBits() != targetIntTy->getTotalSizeInBits())
            {
                MirOperandBuilder ob2(&ctx);
                MirOperand *conv = ob2.buildVReg(targetIntTy, "conv_a");
                MirInstructionOpCode cop = (aTy->getTotalSizeInBits() < targetIntTy->getTotalSizeInBits())
                                                   ? MirInstructionOpCode::ZEXT
                                                   : MirInstructionOpCode::TRUNC;
                MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(cop, nullptr, { conv, safeA });
                safeA = conv;
            }
        }
    }
    if (dynamic_cast<MirRegister *>(safeB) == nullptr)
    {
        MirOperandBuilder ob2(&ctx);
        MirType *bTy = safeB->getMirType() ? safeB->getMirType() : safeTy;
        MirOperand *tmp = ob2.buildVReg(bTy, "rhs");
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { tmp, safeB });
        safeB = tmp;
    }
    MirOperandBuilder ob(&ctx);
    MirOperand *dst = ob.buildVReg(safeTy, "tmp");
    if (op != MirInstructionOpCode::CMP_EQ && op != MirInstructionOpCode::CMP_NE &&
        op != MirInstructionOpCode::CMP_SLT && op != MirInstructionOpCode::CMP_SLE &&
        op != MirInstructionOpCode::CMP_SGT && op != MirInstructionOpCode::CMP_SGE &&
        op != MirInstructionOpCode::CMP_ULT && op != MirInstructionOpCode::CMP_ULE &&
        op != MirInstructionOpCode::CMP_UGT && op != MirInstructionOpCode::CMP_UGE &&
        (isIntTy(ctx.getTypeTable(), safeTy) || safeTy->getKind() == MirTypeKind::Pointer))
    {
        MirType *targetTy = isIntTy(ctx.getTypeTable(), safeTy) ? safeTy : ctx.getTypeTable()->i64();
        auto matchToSafeTy = [&](MirOperand *opnd) -> MirOperand * {
            if (!opnd || !opnd->getMirType() || !isIntTy(ctx.getTypeTable(), opnd->getMirType()))
                return opnd;
            const size_t obits = opnd->getMirType()->getTotalSizeInBits();
            const size_t tbits = targetTy->getTotalSizeInBits();
            if (obits == tbits)
                return opnd;
            MirOperand *conv = ob.buildVReg(targetTy, "ext");
            MirInstructionBuilder(&ctx, blk, InsertionType::Append)
                    .build(obits < tbits ? MirInstructionOpCode::ZEXT : MirInstructionOpCode::TRUNC, nullptr, { conv, opnd });
            return conv;
        };
        safeA = matchToSafeTy(safeA);
        safeB = matchToSafeTy(safeB);
    }
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(op, nullptr, { dst, safeA, safeB });
    return dst;
}

MirOperand *emitScaleIndex(MirBuilderContext &ctx, MirBlock *blk, MirOperand *idx64, int64_t elemSize)
{
    if (elemSize <= 1)
    {
        return idx64;
    }
    MirTypeTable *tt = ctx.getTypeTable();
    MirOperandBuilder ob(&ctx);
    if ((elemSize & (elemSize - 1)) == 0)
    {
        int64_t shift = 0;
        while ((1LL << shift) < elemSize)
        {
            ++shift;
        }
        MirOperand *shiftOp = ob.buildInt(tt->i64(), FlexInt(shift, 64));
        return emitBinary(ctx, blk, MirInstructionOpCode::SHL, tt->i64(), idx64, shiftOp);
    }
    MirOperand *strideOp = ob.buildInt(tt->i64(), FlexInt(elemSize, 64));
    return emitBinary(ctx, blk, MirInstructionOpCode::IMUL, tt->i64(), idx64, strideOp);
}

MirOperand *emitAlloca(MirBuilderContext &ctx, MirBlock *blk, MirType *elemTy)
{
    MirOperandBuilder ob(&ctx);
    MirType *ptrTy = ctx.getTypeTable()->getPtr(elemTy);
    MirOperand *dst = ob.buildVReg(ptrTy, "slot");
    if (blk && !blk->getInstructions().empty())
    {
        MirInstructionBuilder(&ctx, blk, InsertionType::InsertBefore, blk->getInstructions().begin())
            .build(MirInstructionOpCode::ALLOC, nullptr, { dst });
    }
    else
    {
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::ALLOC, nullptr, { dst });
    }
    return dst;
}

MirOperand *emitLoad(MirBuilderContext &ctx, MirBlock *blk, MirType *ty, MirOperand *addr)
{
    if (!addr)
    {
        return makeZero(ctx, ty);
    }
    MirType *safeTy = (ty && ty != ctx.getTypeTable()->_void()) ? ty : ctx.getTypeTable()->i64();
    if (safeTy->isStruct() || safeTy->getKind() == MirTypeKind::Array)
    {
        return addr;
    }
    MirOperand *memOp = toMemOperand(ctx, blk, safeTy, addr);
    MirOperandBuilder ob(&ctx);
    MirOperand *dst = ob.buildVReg(safeTy, "ld");
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::LOAD, nullptr, { dst, memOp });
    return dst;
}

void emitMemCopy(MirBuilderContext &ctx, MirBlock *blk, MirOperand *dstPtr, MirOperand *srcPtr, size_t numBytes)
{
    if (!dstPtr || !srcPtr || numBytes == 0)
    {
        return;
    }
    auto *tt = ctx.getTypeTable();
    MirOperandBuilder ob(&ctx);
    size_t off = 0;
    while (off + 8 <= numBytes)
    {
        MirOperand *sAddr = srcPtr;
        MirOperand *dAddr = dstPtr;
        if (off > 0)
        {
            MirOperand *offOp = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(off), 64));
            sAddr = emitBinary(ctx, blk, MirInstructionOpCode::ADD, tt->getPtr(tt->i64()), srcPtr, offOp);
            dAddr = emitBinary(ctx, blk, MirInstructionOpCode::ADD, tt->getPtr(tt->i64()), dstPtr, offOp);
        }
        MirOperand *val = emitLoad(ctx, blk, tt->i64(), sAddr);
        MirOperand *dMem = toMemOperand(ctx, blk, tt->i64(), dAddr);
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::STORE, nullptr, { dMem, val });
        off += 8;
    }
    while (off < numBytes)
    {
        MirOperand *sAddr = srcPtr;
        MirOperand *dAddr = dstPtr;
        if (off > 0)
        {
            MirOperand *offOp = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(off), 64));
            sAddr = emitBinary(ctx, blk, MirInstructionOpCode::ADD, tt->getPtr(tt->i8()), srcPtr, offOp);
            dAddr = emitBinary(ctx, blk, MirInstructionOpCode::ADD, tt->getPtr(tt->i8()), dstPtr, offOp);
        }
        MirOperand *val = emitLoad(ctx, blk, tt->i8(), sAddr);
        MirOperand *dMem = toMemOperand(ctx, blk, tt->i8(), dAddr);
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::STORE, nullptr, { dMem, val });
        off += 1;
    }
}

void emitMemZero(MirBuilderContext &ctx, MirBlock *blk, MirOperand *dstPtr, size_t numBytes)
{
    if (!dstPtr || numBytes == 0)
    {
        return;
    }
    auto *tt = ctx.getTypeTable();
    MirOperandBuilder ob(&ctx);
    MirOperand *zero64 = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(0), 64));
    MirOperand *zero8 = ob.buildInt(tt->i8(), FlexInt(static_cast<int64_t>(0), 8));
    size_t off = 0;
    while (off + 8 <= numBytes)
    {
        MirOperand *dAddr = dstPtr;
        if (off > 0)
        {
            MirOperand *offOp = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(off), 64));
            dAddr = emitBinary(ctx, blk, MirInstructionOpCode::ADD, tt->getPtr(tt->i64()), dstPtr, offOp);
        }
        MirOperand *dMem = toMemOperand(ctx, blk, tt->i64(), dAddr);
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::STORE, nullptr, { dMem, zero64 });
        off += 8;
    }
    while (off < numBytes)
    {
        MirOperand *dAddr = dstPtr;
        if (off > 0)
        {
            MirOperand *offOp = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(off), 64));
            dAddr = emitBinary(ctx, blk, MirInstructionOpCode::ADD, tt->getPtr(tt->i8()), dstPtr, offOp);
        }
        MirOperand *dMem = toMemOperand(ctx, blk, tt->i8(), dAddr);
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::STORE, nullptr, { dMem, zero8 });
        off += 1;
    }
}

void emitStore(MirBuilderContext &ctx, MirBlock *blk, MirOperand *addr, MirOperand *val)
{
    if (!addr || !val)
    {
        return;
    }
    if (val->getMirType() && (val->getMirType()->isStruct() || val->getMirType()->getKind() == MirTypeKind::Array))
    {
        return;
    }
    if (dynamic_cast<MirRegister *>(val) == nullptr)
    {
        MirType *ty = val->getMirType() ? val->getMirType() : ctx.getTypeTable()->i64();
        MirOperand *reg = MirOperandBuilder(&ctx).buildVReg(ty, "st_val");
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { reg, val });
        val = reg;
    }
    MirOperand *memOp = toMemOperand(ctx, blk, val->getMirType(), addr);
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::STORE, nullptr, { memOp, val });
}

void emitJmp(MirBuilderContext &ctx, MirBlock *blk, MirBlock *target)
{
    MirOperandBuilder ob(&ctx);
    std::vector<MirOperand *> ops;
    ops.push_back(ob.buildRef(target));
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::JMP, nullptr, ops);
}

void emitBrCond(MirBuilderContext &ctx, MirBlock *blk, MirOperand *cond, MirBlock *tBB, MirBlock *fBB)
{
    MirOperand *safeCond = cond ? cond : makeZero(ctx, ctx.getTypeTable()->i1());
    MirOperandBuilder ob(&ctx);
    std::vector<MirOperand *> ops;
    ops.push_back(safeCond);
    ops.push_back(ob.buildRef(tBB));
    ops.push_back(ob.buildRef(fBB));
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::BR_COND, nullptr, ops);
}

void emitRet(MirBuilderContext &ctx, MirBlock *blk, MirOperand *val)
{
    if (val)
    {
        if (dynamic_cast<MirRegister *>(val) == nullptr)
        {
            MirType *ty = val->getMirType() ? val->getMirType() : ctx.getTypeTable()->i64();
            MirOperand *reg = MirOperandBuilder(&ctx).buildVReg(ty, "ret_val");
            MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::MOV, nullptr, { reg, val });
            val = reg;
        }
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::RET, nullptr, { val });
    }
    else
    {
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::RET, nullptr, {});
    }
}

a_field_ptr getBitField(const an_expr_node *expr)
{
    if (expr && expr->kind == enk_operation &&
        (expr->variant.operation.kind == eok_dot_field ||
         expr->variant.operation.kind == eok_points_to_field))
    {
        an_expr_node_ptr baseExpr = expr->variant.operation.operands;
        an_expr_node_ptr fieldExpr = baseExpr ? baseExpr->next : nullptr;
        if (fieldExpr && fieldExpr->kind == enk_field &&
            fieldExpr->variant.field.ptr && fieldExpr->variant.field.ptr->is_bit_field)
        {
            return fieldExpr->variant.field.ptr;
        }
    }
    return nullptr;
}

MirType *pickBitFieldLoadType(MirTypeTable *tt, size_t totalBits)
{
    if (totalBits <= 8) return tt->i8();
    if (totalBits <= 16) return tt->i16();
    if (totalBits <= 32) return tt->i32();
    return tt->i64();
}

} // namespace

EdgFunctionLowerer::EdgFunctionLowerer(
        DriverContext &driverCtx,
        MirBuilderContext &mirCtx,
        MirFunction *mirFunc,
        a_routine *routine,
        a_scope *bodyScope,
        EdgTypeMapper &typeMapper,
        const std::unordered_map<const a_variable *, MirGlobalVar *> &globalVars,
        const std::unordered_map<const a_routine *, MirFunction *> &functions,
        std::unordered_map<const a_source_file *, size_t> *sourceFileIdCache) :
    m_driverCtx(driverCtx),
    m_mirCtx(mirCtx),
    m_mirFunc(mirFunc),
    m_routine(routine),
    m_bodyScope(bodyScope),
    m_typeMapper(typeMapper),
    m_globalVars(globalVars),
    m_functions(functions),
    m_sourceFileIds(sourceFileIdCache ? sourceFileIdCache : &m_localSourceFileIds)
{
}

MirBlock *EdgFunctionLowerer::createBlock(const std::string &hint)
{
    MirBlockBuilder bb(&m_mirCtx, m_mirFunc);
    std::string name = hint.empty() ? ("bb_" + std::to_string(m_blockCounter++)) : hint;
    return bb.build(nullptr, name);
}

MirBlock *EdgFunctionLowerer::getOrCreateLabelBlock(const a_label *lbl)
{
    if (auto it = m_labels.find(lbl); it != m_labels.end())
    {
        return it->second;
    }
    MirBlock *bb = createBlock("lbl_" + std::to_string(m_blockCounter++));
    m_labels[lbl] = bb;
    return bb;
}

MirOperand *EdgFunctionLowerer::getOrCreateLocalAlloca(const a_variable *var)
{
    if (auto it = m_locals.find(var); it != m_locals.end())
    {
        return it->second;
    }

    MirType *varTy = m_typeMapper.mapType(var->type);
    if (!varTy || varTy == m_mirCtx.getTypeTable()->_void())
    {
        varTy = m_mirCtx.getTypeTable()->i64();
    }

    if (var->storage_class == sc_static)
    {
        std::string gname = std::string(m_mirFunc->getName()) + "." +
                            (var->source_corresp.name ? var->source_corresp.name : "static") + "." +
                            std::to_string(m_blockCounter++);
        MirGlobalVarBuilder gb(&m_mirCtx);
        gb.setIsDeclaration(false);
        gb.setConstant(false);
        MirGlobalVar *gv = gb.build(MirLinkage::Internal, varTy,
                                    std::pmr::string(gname, m_mirCtx.getGlobalAllocator()), nullptr);
        if (gv)
        {
            a_constant_ptr initConst = nullptr;
            if (var->init_kind == initk_static && var->initializer.constant != nullptr)
            {
                initConst = var->initializer.constant;
            }
            else if (auto it = m_localStaticInits.find(var); it != m_localStaticInits.end())
            {
                initConst = it->second;
            }
            if (initConst)
            {
                std::vector<uint8_t> bytes;
                serializeEdgStaticConstant(m_mirCtx, m_typeMapper, m_globalVars, m_functions,
                                           initConst, varTy, bytes, gv);
                if (!bytes.empty())
                {
                    gv->setRawBytes(std::move(bytes));
                }
            }
            m_mirCtx.appendGlobalVar(gv);
            MirOperand *ref = MirOperandBuilder(&m_mirCtx).buildRef(gv, 0);
            m_locals[var] = ref;
            return ref;
        }
    }

    MirOperand *slot = nullptr;
    if (m_driverCtx.getOptions().optLevel == OptimizationLevel::O0 &&
        m_driverCtx.getOptions().emitDebugInfo() &&
        m_mirFunc && m_mirFunc->getStackFrame() && varTy)
    {
        StackFrameObject *obj = m_mirFunc->getStackFrame()->createStaticStackObj(varTy);
        MirOperandBuilder ob(&m_mirCtx);
        MirType *ptrTy = m_mirCtx.getTypeTable()->getPtr(varTy);
        slot = ob.buildVReg(ptrTy, "slot");
        MirOperand *objRef = ob.buildRef(obj, nullptr);
        if (m_entryBlock && !m_entryBlock->getInstructions().empty())
        {
            MirInstructionBuilder(&m_mirCtx, m_entryBlock, InsertionType::InsertBefore, m_entryBlock->getInstructions().begin())
                .build(MirInstructionOpCode::MOV_ADDR, nullptr, { slot, objRef });
        }
        else if (m_entryBlock)
        {
            MirInstructionBuilder(&m_mirCtx, m_entryBlock, InsertionType::Append)
                .build(MirInstructionOpCode::MOV_ADDR, nullptr, { slot, objRef });
        }
        m_localStackObjIds[var] = obj->m_id;
    }
    else
    {
        slot = emitAlloca(m_mirCtx, m_entryBlock, varTy);
        if (varTy->isStruct() && m_mirFunc->getStackFrame())
        {
            m_mirFunc->getStackFrame()->create(0, varTy, StackFrameObjectSource::Variable);
        }
    }
    m_locals[var] = slot;
    return slot;
}

MirOperand *EdgFunctionLowerer::convertValue(MirOperand *val, MirType *fromTy, MirType *toTy, bool isSigned)
{
    if (!val)
    {
        return makeZero(m_mirCtx, toTy);
    }
    if (!val || !toTy || fromTy == toTy)
    {
        return val;
    }
    auto *tt = m_mirCtx.getTypeTable();
    if (toTy == tt->_void())
    {
        return nullptr;
    }

    const bool fromFloat = (fromTy == tt->f32() || fromTy == tt->f64());
    const bool toFloat = (toTy == tt->f32() || toTy == tt->f64());
    const bool fromPtr = fromTy && (fromTy->getKind() == MirTypeKind::Pointer);
    const bool toPtr = (toTy->getKind() == MirTypeKind::Pointer);

    if (fromPtr && toPtr)
    {
        return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::MOV, toTy, val);
    }
    if (fromPtr && !toFloat && !toPtr)
    {
        MirOperand *asInt = emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::MOV, tt->i64(), val);
        return convertValue(asInt, tt->i64(), toTy, false);
    }
    if (!fromFloat && !fromPtr && toPtr)
    {
        MirOperand *asI64 = convertValue(val, fromTy, tt->i64(), isSigned);
        return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::MOV, toTy, asI64);
    }
    if (fromFloat && toFloat)
    {
        return emitUnary(m_mirCtx, m_currentBlock,
                         (fromTy == tt->f32() && toTy == tt->f64()) ? MirInstructionOpCode::FPEXT : MirInstructionOpCode::FPTRUNC,
                         toTy, val);
    }
    if (!fromFloat && toFloat)
    {
        const size_t fromBits = fromTy ? fromTy->getTotalSizeInBits() : 64;
        MirOperand *intVal = val;
        if (fromBits < 32)
        {
            intVal = emitUnary(m_mirCtx, m_currentBlock,
                               isSigned ? MirInstructionOpCode::SEXT : MirInstructionOpCode::ZEXT,
                               tt->i32(), val);
        }
        else if (!isSigned && fromBits == 32 && toTy == tt->f64())
        {
            intVal = emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::ZEXT, tt->i64(), val);
        }
        return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SITOFP, toTy, intVal);
    }
    if (fromFloat && !toFloat)
    {
        const size_t toBits = toTy->getTotalSizeInBits();
        if (toBits < 32)
        {
            MirOperand *asI32 = emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::FPTOSI, tt->i32(), val);
            return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::TRUNC, toTy, asI32);
        }
        return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::FPTOSI, toTy, val);
    }

    const size_t fromBits = fromTy ? fromTy->getTotalSizeInBits() : 64;
    const size_t toBits = toTy->getTotalSizeInBits();
    if (toBits == 1 && fromBits > 1)
    {
        MirOperandBuilder ob(&m_mirCtx);
        MirOperand *zero = ob.buildInt(fromTy, FlexInt(static_cast<int64_t>(0), fromBits));
        return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::CMP_NE, tt->i1(), val, zero);
    }
    if (!isIntTy(tt, fromTy) || !isIntTy(tt, toTy))
    {
        if (toTy->isStruct() || toTy->getKind() == MirTypeKind::Array ||
            (fromTy && (fromTy->isStruct() || fromTy->getKind() == MirTypeKind::Array)))
        {
            return val;
        }
        return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::MOV, toTy, val);
    }
    if (toBits > fromBits)
    {
        return emitUnary(m_mirCtx, m_currentBlock,
                         isSigned ? MirInstructionOpCode::SEXT : MirInstructionOpCode::ZEXT, toTy, val);
    }
    if (toBits < fromBits)
    {
        return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::TRUNC, toTy, val);
    }
    return val;
}

MirOperand *EdgFunctionLowerer::toBool(MirOperand *val)
{
    if (!val)
    {
        return nullptr;
    }
    auto *tt = m_mirCtx.getTypeTable();
    MirType *ty = val->getMirType();
    if (ty == tt->i1())
    {
        return val;
    }
    MirOperandBuilder ob(&m_mirCtx);
    if (ty == tt->f32() || ty == tt->f64())
    {
        MirOperand *zero = ob.buildFloat(ty, FlexFloat(0.0));
        return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::CMP_NE, tt->i1(), val, zero);
    }
    if (ty && ty->getKind() == MirTypeKind::Pointer)
    {
        MirOperand *asInt = emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::MOV, tt->i64(), val);
        MirOperand *zero = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(0), 64));
        return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::CMP_NE, tt->i1(), asInt, zero);
    }
    const size_t bits = ty ? ty->getTotalSizeInBits() : 64;
    MirOperand *zero = ob.buildInt(ty ? ty : tt->i64(), FlexInt(static_cast<int64_t>(0), bits));
    return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::CMP_NE, tt->i1(), val, zero);
}

MirOperand *EdgFunctionLowerer::lowerComparisonI1(const an_expr_node *expr)
{
    auto *tt = m_mirCtx.getTypeTable();
    const an_expr_operator_kind op = expr->variant.operation.kind;
    an_expr_node_ptr op0 = expr->variant.operation.operands;
    an_expr_node_ptr op1 = op0 ? op0->next : nullptr;
    MirOperand *a = lowerExpr(op0);
    MirOperand *b = lowerExpr(op1);
    MirInstructionOpCode cmpOp = MirInstructionOpCode::CMP_EQ;
    if (isFloatType(op0->type) || isFloatType(op1->type))
    {
        if (op == eok_eq) cmpOp = MirInstructionOpCode::CMP_EQ;
        else if (op == eok_ne) cmpOp = MirInstructionOpCode::CMP_NE;
        else if (op == eok_lt) cmpOp = MirInstructionOpCode::CMP_ULT;
        else if (op == eok_gt) cmpOp = MirInstructionOpCode::CMP_UGT;
        else if (op == eok_le) cmpOp = MirInstructionOpCode::CMP_ULE;
        else cmpOp = MirInstructionOpCode::CMP_UGE;
        if (a && b && a->getMirType() && b->getMirType() &&
            a->getMirType()->getTotalSizeInBits() != b->getMirType()->getTotalSizeInBits())
        {
            if (a->getMirType() == tt->f32() && b->getMirType() == tt->f64())
            {
                a = emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::FPEXT, tt->f64(), a);
            }
            else if (a->getMirType() == tt->f64() && b->getMirType() == tt->f32())
            {
                b = emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::FPEXT, tt->f64(), b);
            }
        }
    }
    else if (isSignedIntType(op0->type))
    {
        if (op == eok_eq) cmpOp = MirInstructionOpCode::CMP_EQ;
        else if (op == eok_ne) cmpOp = MirInstructionOpCode::CMP_NE;
        else if (op == eok_lt) cmpOp = MirInstructionOpCode::CMP_SLT;
        else if (op == eok_gt) cmpOp = MirInstructionOpCode::CMP_SGT;
        else if (op == eok_le) cmpOp = MirInstructionOpCode::CMP_SLE;
        else cmpOp = MirInstructionOpCode::CMP_SGE;
    }
    else
    {
        if (op == eok_eq) cmpOp = MirInstructionOpCode::CMP_EQ;
        else if (op == eok_ne) cmpOp = MirInstructionOpCode::CMP_NE;
        else if (op == eok_lt) cmpOp = MirInstructionOpCode::CMP_ULT;
        else if (op == eok_gt) cmpOp = MirInstructionOpCode::CMP_UGT;
        else if (op == eok_le) cmpOp = MirInstructionOpCode::CMP_ULE;
        else cmpOp = MirInstructionOpCode::CMP_UGE;
    }
    return emitBinary(m_mirCtx, m_currentBlock, cmpOp, tt->i1(), a, b);
}

MirOperand *EdgFunctionLowerer::lowerCond(const an_expr_node *expr)
{
    if (expr && expr->kind == enk_operation)
    {
        const an_expr_operator_kind op = expr->variant.operation.kind;
        if (op == eok_eq || op == eok_ne || op == eok_lt ||
            op == eok_gt || op == eok_le || op == eok_ge)
        {
            return lowerComparisonI1(expr);
        }
    }
    return toBool(lowerExpr(expr));
}

void EdgFunctionLowerer::lowerCondBranch(const an_expr_node *expr, MirBlock *trueBB, MirBlock *falseBB)
{
    if (expr && expr->kind == enk_operation)
    {
        const an_expr_operator_kind op = expr->variant.operation.kind;
        const an_expr_node *op0 = expr->variant.operation.operands;
        const an_expr_node *op1 = op0 ? op0->next : nullptr;
        if (op == eok_not && op0)
        {
            lowerCondBranch(op0, falseBB, trueBB);
            return;
        }
        if (op == eok_land && op0 && op1)
        {
            MirBlock *rhsBB = createBlock("land_rhs");
            lowerCondBranch(op0, rhsBB, falseBB);
            m_currentBlock = rhsBB;
            lowerCondBranch(op1, trueBB, falseBB);
            return;
        }
        if (op == eok_lor && op0 && op1)
        {
            MirBlock *rhsBB = createBlock("lor_rhs");
            lowerCondBranch(op0, trueBB, rhsBB);
            m_currentBlock = rhsBB;
            lowerCondBranch(op1, trueBB, falseBB);
            return;
        }
    }
    MirOperand *cond = lowerCond(expr);
    emitBrCond(m_mirCtx, m_currentBlock, cond, trueBB, falseBB);
}

bool EdgFunctionLowerer::lower()
{
    if (!m_mirFunc || !m_routine || !m_bodyScope)
    {
        return false;
    }

    m_entryBlock = m_mirFunc->getEntryPoint();
    if (!m_entryBlock)
    {
        m_entryBlock = createBlock("entry");
    }
    m_currentBlock = m_entryBlock;

    auto collectLocalStaticInits = [&](auto &self, a_scope_ptr sc) -> void {
        if (!sc)
        {
            return;
        }
        for (a_local_static_variable_init_ptr lsi = sc->local_static_variable_inits;
             lsi != nullptr;
             lsi = lsi->next)
        {
            if (lsi->variable && lsi->init_kind == initk_static && lsi->initializer.constant)
            {
                m_localStaticInits[lsi->variable] = lsi->initializer.constant;
            }
        }
        for (a_scope_ptr child = sc->scopes; child != nullptr; child = child->next)
        {
            self(self, child);
        }
    };
    collectLocalStaticInits(collectLocalStaticInits, m_bodyScope);

    a_type_ptr rty = m_routine && m_routine->type ? skip_typerefs(m_routine->type) : nullptr;
    if (rty && rty->kind == tk_routine && rty->variant.routine.extra_info &&
        rty->variant.routine.extra_info->has_ellipsis)
    {
        if (m_mirFunc->getAnalysisData() && m_mirFunc->getStackFrame())
        {
            auto *tt = m_mirCtx.getTypeTable();
            MirType *vaAreaTy = tt->getArray(tt->i8(), 136);
            StackFrameObject *vaObj = m_mirFunc->getStackFrame()->create(
                    0, vaAreaTy, StackFrameObjectSource::Variable);
            if (vaObj)
            {
                m_mirFunc->getAnalysisData()->m_isVariadic = true;
                m_mirFunc->getAnalysisData()->m_vaAreaStackObjId = vaObj->m_id;
                m_vaAreaRef = MirOperandBuilder(&m_mirCtx).buildRef(vaObj, 0);
            }
        }
    }

    if (m_bodyScope->variant.routine.ptr == m_routine)
    {
        auto paramIt = m_mirFunc->getParameters().begin();
        if (rty && rty->kind == tk_routine)
        {
            MirType *origRetTy = m_typeMapper.mapType(rty->variant.routine.return_type);
            if (origRetTy && origRetTy->isStruct() && ((origRetTy->getTotalSizeInBits() + 7) / 8) > 8 &&
                paramIt != m_mirFunc->getParameters().end())
            {
                m_sretParam = *paramIt;
                m_sretSizeBytes = (origRetTy->getTotalSizeInBits() + 7) / 8;
                ++paramIt;
            }
        }
        for (a_variable_ptr v = m_bodyScope->variant.routine.parameters; v != nullptr; v = v->next)
        {
            MirOperand *slot = getOrCreateLocalAlloca(v);
            if (paramIt != m_mirFunc->getParameters().end())
            {
                MirType *vTy = m_typeMapper.mapType(v->type);
                if (vTy && vTy->isStruct())
                {
                    const size_t numBytes = (vTy->getTotalSizeInBits() + 7) / 8;
                    emitMemCopy(m_mirCtx, m_currentBlock, slot, *paramIt, numBytes);
                }
                else
                {
                    emitStore(m_mirCtx, m_currentBlock, slot, *paramIt);
                }
                ++paramIt;
            }
        }
    }

    if (m_bodyScope->assoc_block != nullptr)
    {
        lowerStatement(m_bodyScope->assoc_block);
    }

    if (m_entryBlock != m_currentBlock && !isBlockTerminated(m_entryBlock))
    {
        emitJmp(m_mirCtx, m_entryBlock, m_currentBlock);
    }

    if (!isBlockTerminated(m_currentBlock))
    {
        MirType *retTy = m_mirFunc->getReturnType();
        if (!retTy || retTy == m_mirCtx.getTypeTable()->_void())
        {
            emitRet(m_mirCtx, m_currentBlock, nullptr);
        }
        else
        {
            MirOperand *zero = makeZero(m_mirCtx, retTy);
            emitRet(m_mirCtx, m_currentBlock, zero);
        }
    }

    return !m_hadError;
}

void EdgFunctionLowerer::lowerStatement(const a_statement *stmt)
{
    if (!stmt)
    {
        return;
    }
    if (isBlockTerminated(m_currentBlock) && stmt->kind != stmk_label && stmt->kind != stmk_switch_case)
    {
        return;
    }

    SourceReference *stmtRef = nullptr;
    if (stmt->position.seq != 0 && m_driverCtx.getSourceManager() != nullptr)
    {
        a_line_number line = 0;
        a_boolean at_eof = FALSE;
        a_source_file_ptr file = source_file_for_seq(stmt->position.seq, &line, &at_eof, FALSE);
        if (file && file->file_name && line > 0)
        {
            auto *sm = m_driverCtx.getSourceManager();
            size_t fileId = 0;
            auto cacheIt = m_sourceFileIds->find(file);
            if (cacheIt != m_sourceFileIds->end())
            {
                fileId = cacheIt->second;
            }
            else
            {
                if (auto existingId = sm->findSourceId(file->file_name); existingId.has_value())
                {
                    fileId = *existingId;
                }
                else if (auto loadedId = sm->loadFile(file->file_name); loadedId.has_value())
                {
                    fileId = *loadedId;
                }
                else if (!m_driverCtx.getOptions().inputFilePath.empty())
                {
                    if (auto inId = sm->findSourceId(m_driverCtx.getOptions().inputFilePath); inId.has_value())
                    {
                        fileId = *inId;
                    }
                    else if (auto loadedInId = sm->loadFile(m_driverCtx.getOptions().inputFilePath); loadedInId.has_value())
                    {
                        fileId = *loadedInId;
                    }
                }
                m_sourceFileIds->emplace(file, fileId);
            }
            if (fileId != 0)
            {
                const SourceLineRange *lr = sm->getLineByNumber(fileId, static_cast<size_t>(line));
                const size_t offset = lr ? lr->m_beginOffset : 0;
                stmtRef = sm->createReference(offset, 1, fileId);
            }
        }
    }

    MirBlock *startBlock = m_currentBlock;

    switch (stmt->kind)
    {
        case stmk_empty:
        case stmk_decl:
            break;

        case stmk_expr:
            if (stmt->expr)
            {
                lowerExpr(stmt->expr);
            }
            break;

        case stmk_block:
            for (a_statement_ptr s = stmt->variant.block.statements; s != nullptr; s = s->next)
            {
                if (isBlockTerminated(m_currentBlock))
                {
                    if (s->kind != stmk_label && s->kind != stmk_switch_case && s->kind != stmk_block &&
                        s->kind != stmk_if && s->kind != stmk_while && s->kind != stmk_end_test_while &&
                        s->kind != stmk_for && s->kind != stmk_switch)
                    {
                        continue;
                    }
                    if (s->kind != stmk_label && s->kind != stmk_switch_case)
                    {
                        m_currentBlock = createBlock("dead");
                    }
                }
                lowerStatement(s);
            }
            break;

        case stmk_if:
        {
            MirBlock *thenBB = createBlock("if_then");
            MirBlock *elseBB = stmt->variant.if_stmt.else_statement ? createBlock("if_else") : nullptr;
            MirBlock *mergeBB = createBlock("if_merge");

            lowerCondBranch(stmt->expr, thenBB, elseBB ? elseBB : mergeBB);

            m_currentBlock = thenBB;
            lowerStatement(stmt->variant.if_stmt.then_statement);
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, mergeBB);
            }

            if (elseBB)
            {
                m_currentBlock = elseBB;
                lowerStatement(stmt->variant.if_stmt.else_statement);
                if (!isBlockTerminated(m_currentBlock))
                {
                    emitJmp(m_mirCtx, m_currentBlock, mergeBB);
                }
            }

            m_currentBlock = mergeBB;
            break;
        }

        case stmk_while:
        {
            MirBlock *condBB = createBlock("while_cond");
            MirBlock *bodyBB = createBlock("while_body");
            MirBlock *exitBB = createBlock("while_exit");

            emitJmp(m_mirCtx, m_currentBlock, condBB);

            m_currentBlock = condBB;
            lowerCondBranch(stmt->expr, bodyBB, exitBB);

            m_currentBlock = bodyBB;
            m_breakTargets.push_back(exitBB);
            m_continueTargets.push_back(condBB);
            lowerStatement(stmt->variant.loop_statement);
            m_continueTargets.pop_back();
            m_breakTargets.pop_back();
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, condBB);
            }

            m_currentBlock = exitBB;
            break;
        }

        case stmk_end_test_while:
        {
            MirBlock *bodyBB = createBlock("do_body");
            MirBlock *condBB = createBlock("do_cond");
            MirBlock *exitBB = createBlock("do_exit");

            emitJmp(m_mirCtx, m_currentBlock, bodyBB);

            m_currentBlock = bodyBB;
            m_breakTargets.push_back(exitBB);
            m_continueTargets.push_back(condBB);
            lowerStatement(stmt->variant.loop_statement);
            m_continueTargets.pop_back();
            m_breakTargets.pop_back();
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, condBB);
            }

            m_currentBlock = condBB;
            lowerCondBranch(stmt->expr, bodyBB, exitBB);

            m_currentBlock = exitBB;
            break;
        }

        case stmk_for:
        {
            if (stmt->variant.for_loop.extra_info && stmt->variant.for_loop.extra_info->initialization)
            {
                lowerStatement(stmt->variant.for_loop.extra_info->initialization);
            }
            MirBlock *condBB = createBlock("for_cond");
            MirBlock *bodyBB = createBlock("for_body");
            MirBlock *incrBB = createBlock("for_incr");
            MirBlock *exitBB = createBlock("for_exit");

            emitJmp(m_mirCtx, m_currentBlock, condBB);

            m_currentBlock = condBB;
            if (stmt->expr)
            {
                lowerCondBranch(stmt->expr, bodyBB, exitBB);
            }
            else
            {
                emitJmp(m_mirCtx, m_currentBlock, bodyBB);
            }

            m_currentBlock = bodyBB;
            m_breakTargets.push_back(exitBB);
            m_continueTargets.push_back(incrBB);
            lowerStatement(stmt->variant.for_loop.statement);
            m_continueTargets.pop_back();
            m_breakTargets.pop_back();
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, incrBB);
            }

            m_currentBlock = incrBB;
            if (stmt->variant.for_loop.extra_info && stmt->variant.for_loop.extra_info->increment)
            {
                lowerExpr(stmt->variant.for_loop.extra_info->increment);
            }
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, condBB);
            }

            m_currentBlock = exitBB;
            break;
        }

        case stmk_goto:
            if (a_label_ptr lbl = stmt->variant.label.ptr)
            {
                if (lbl->continue_label && !m_continueTargets.empty())
                {
                    emitJmp(m_mirCtx, m_currentBlock, m_continueTargets.back());
                }
                else if (lbl->break_label && !m_breakTargets.empty())
                {
                    emitJmp(m_mirCtx, m_currentBlock, m_breakTargets.back());
                }
                else
                {
                    emitJmp(m_mirCtx, m_currentBlock, getOrCreateLabelBlock(lbl));
                }
            }
            break;

        case stmk_label:
            if (stmt->variant.label.ptr)
            {
                MirBlock *target = getOrCreateLabelBlock(stmt->variant.label.ptr);
                if (!isBlockTerminated(m_currentBlock))
                {
                    emitJmp(m_mirCtx, m_currentBlock, target);
                }
                m_currentBlock = target;
            }
            break;

        case stmk_return:
        {
            MirType *retTy = m_mirFunc->getReturnType();
            MirOperand *retVal = stmt->expr ? lowerExpr(stmt->expr) : nullptr;
            if (m_sretParam && m_sretSizeBytes > 0)
            {
                if (retVal)
                {
                    emitMemCopy(m_mirCtx, m_currentBlock, m_sretParam, retVal, m_sretSizeBytes);
                }
                else
                {
                    emitMemZero(m_mirCtx, m_currentBlock, m_sretParam, m_sretSizeBytes);
                }
                emitRet(m_mirCtx, m_currentBlock, m_sretParam);
                break;
            }
            if (retTy && retTy != m_mirCtx.getTypeTable()->_void())
            {
                if (!retVal)
                {
                    retVal = makeZero(m_mirCtx, retTy);
                }
                else
                {
                    retVal = convertValue(retVal, retVal->getMirType(), retTy,
                                          stmt->expr ? isSignedIntType(stmt->expr->type) : true);
                }
            }
            else
            {
                retVal = nullptr;
            }
            emitRet(m_mirCtx, m_currentBlock, retVal);
            break;
        }

        case stmk_init:
            if (stmt->variant.dynamic_init)
            {
                lowerDynamicInit(stmt->variant.dynamic_init);
            }
            break;

        case stmk_switch:
        {
            MirOperand *sel = lowerExpr(stmt->expr);
            MirBlock *defaultBB = nullptr;
            std::vector<std::pair<int64_t, MirBlock *>> cases;
            for (a_switch_case_entry_ptr c = stmt->variant.switch_stmt.extra_info
                                                   ? stmt->variant.switch_stmt.extra_info->cases
                                                   : nullptr;
                 c != nullptr;
                 c = c->next)
            {
                MirBlock *caseBB = createBlock("sw_case_" + std::to_string(m_blockCounter++));
                if (c->stmt)
                {
                    m_switchCaseBlocks[c->stmt] = caseBB;
                }
                if (c->case_value == nullptr)
                {
                    defaultBB = caseBB;
                }
                else if (c->case_value->kind == ck_integer)
                {
                    a_boolean ovf = FALSE;
                    cases.emplace_back(static_cast<int64_t>(value_of_integer_constant(const_cast<a_constant *>(c->case_value), &ovf)), caseBB);
                }
            }
            MirBlock *afterBB = createBlock("switch_end");
            if (!defaultBB)
            {
                defaultBB = afterBB;
            }

            MirOperandBuilder ob(&m_mirCtx);
            MirType *selTy = sel ? sel->getMirType() : m_mirCtx.getTypeTable()->i64();
            for (const auto &[val, targetBB] : cases)
            {
                MirBlock *nextCheck = createBlock("sw_next");
                MirOperand *cOp = ob.buildInt(selTy, FlexInt(val, selTy->getTotalSizeInBits()));
                MirOperand *eq = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::CMP_EQ,
                                            m_mirCtx.getTypeTable()->i1(), sel, cOp);
                emitBrCond(m_mirCtx, m_currentBlock, eq, targetBB, nextCheck);
                m_currentBlock = nextCheck;
            }
            emitJmp(m_mirCtx, m_currentBlock, defaultBB);

            m_currentBlock = createBlock("sw_body");
            if (stmt->variant.switch_stmt.body_statement)
            {
                m_breakTargets.push_back(afterBB);
                lowerStatement(stmt->variant.switch_stmt.body_statement);
                m_breakTargets.pop_back();
            }
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, afterBB);
            }
            m_currentBlock = afterBB;
            break;
        }

        case stmk_switch_case:
            if (auto it = m_switchCaseBlocks.find(stmt); it != m_switchCaseBlocks.end())
            {
                if (!isBlockTerminated(m_currentBlock))
                {
                    emitJmp(m_mirCtx, m_currentBlock, it->second);
                }
                m_currentBlock = it->second;
            }
            break;

        case stmk_asm:
        {
            an_asm_entry_ptr ae = stmt->variant.asm_entry;
            std::string asmText;
            if (ae && ae->asm_string && ae->asm_string->kind == ck_string && ae->asm_string->variant.string.value)
            {
                asmText.assign(ae->asm_string->variant.string.value,
                               ae->asm_string->variant.string.length > 0
                                   ? ae->asm_string->variant.string.length - 1
                                   : 0);
            }
            // Trim whitespace
            while (!asmText.empty() && (asmText.front() == ' ' || asmText.front() == '\t'))
                asmText.erase(asmText.begin());
            while (!asmText.empty() && (asmText.back() == ' ' || asmText.back() == '\t' || asmText.back() == '\0'))
                asmText.pop_back();

            static const char *const kKnownAsm[] = {
                "nop", "pause", "cli", "sti", "syscall", "hlt", "wbinvd",
                "mfence", "lfence", "sfence", "cpuid", "rdtsc", "ud2", "int3"
            };
            bool known = false;
            for (const char *k : kKnownAsm)
            {
                if (asmText == k || asmText.rfind(std::string(k) + " ", 0) == 0)
                {
                    known = true;
                    break;
                }
            }
            if (!known)
            {
                m_hadError = true;
                return;
            }
            MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                    .build(MirInstructionOpCode::NOP, nullptr, {});
            break;
        }

        case stmk_vla_decl:
        {
            MirOperandBuilder ob(&m_mirCtx);
            MirOperand *szImm = ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(static_cast<int64_t>(64), 64));
            MirOperand *szOp = ob.buildVReg(m_mirCtx.getTypeTable()->i64(), "vla_sz");
            MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                    .build(MirInstructionOpCode::MOV, nullptr, { szOp, szImm });
            MirOperand *dst = ob.buildVReg(m_mirCtx.getTypeTable()->getPtr(m_mirCtx.getTypeTable()->i8()), "vla");
            MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                    .build(MirInstructionOpCode::DALLOC, nullptr, { dst, szOp });
            if (m_mirFunc->getAnalysisData())
            {
                m_mirFunc->getAnalysisData()->m_hasDynamicAllocs = true;
            }
            break;
        }

        default:
            break;
    }

    if (stmtRef && startBlock)
    {
        for (MirInstruction *inst : startBlock->getInstructions())
        {
            if (inst && inst->getSourceRef() == nullptr)
            {
                inst->setSourceRef(stmtRef);
            }
        }
    }
}

void EdgFunctionLowerer::lowerDynamicInit(const a_dynamic_init *init)
{
    if (!init || !init->variable)
    {
        return;
    }
    MirType *varTy = m_typeMapper.mapType(init->variable->type);
    if (!varTy || varTy == m_mirCtx.getTypeTable()->_void())
    {
        varTy = m_mirCtx.getTypeTable()->i64();
    }
    MirOperand *slot = getOrCreateLocalAlloca(init->variable);

    if (init->kind == dik_expression && init->variant.expression)
    {
        if (varTy->isStruct() || varTy->getKind() == MirTypeKind::Array)
        {
            if (MirOperand *rhsAddr = lowerLvalue(init->variant.expression))
            {
                emitMemCopy(m_mirCtx, m_currentBlock, slot, rhsAddr, (varTy->getTotalSizeInBits() + 7) / 8);
            }
        }
        else
        {
            MirOperand *val = lowerExpr(init->variant.expression);
            if (val)
            {
                val = convertValue(val, val->getMirType(), varTy, isSignedIntType(init->variable->type));
                emitStore(m_mirCtx, m_currentBlock, slot, val);
            }
        }
    }
    else if (init->kind == dik_constant && init->variant.constant.ptr)
    {
        if (varTy->isStruct() || varTy->getKind() == MirTypeKind::Array)
        {
            const size_t numBytes = (varTy->getTotalSizeInBits() + 7) / 8;
            a_constant_ptr c = init->variant.constant.ptr;
            if (c->kind == ck_aggregate && c->variant.aggregate.first_constant == nullptr)
            {
                emitMemZero(m_mirCtx, m_currentBlock, slot, numBytes);
            }
            else
            {
                std::string gname = std::string(m_mirFunc->getName()) + ".constinit." + std::to_string(m_blockCounter++);
                MirGlobalVarBuilder gb(&m_mirCtx);
                gb.setIsDeclaration(false);
                gb.setConstant(true);
                MirGlobalVar *gv = gb.build(MirLinkage::Internal, varTy,
                                            std::pmr::string(gname, m_mirCtx.getGlobalAllocator()), nullptr);
                if (gv)
                {
                    std::vector<uint8_t> bytes;
                    serializeEdgStaticConstant(m_mirCtx, m_typeMapper, m_globalVars, m_functions,
                                               c, varTy, bytes, gv);
                    if (!bytes.empty())
                    {
                        gv->setRawBytes(std::move(bytes));
                    }
                    m_mirCtx.appendGlobalVar(gv);
                    MirOperand *ref = MirOperandBuilder(&m_mirCtx).buildRef(gv, 0);
                    emitMemCopy(m_mirCtx, m_currentBlock, slot, ref, numBytes);
                    patchLocalConstantAddresses(c, slot, 0);
                }
            }
        }
        else
        {
            MirOperand *val = lowerConstant(init->variant.constant.ptr);
            if (val)
            {
                val = convertValue(val, val->getMirType(), varTy, isSignedIntType(init->variable->type));
                emitStore(m_mirCtx, m_currentBlock, slot, val);
            }
        }
    }
    else if (init->kind == dik_zero)
    {
        if (varTy->isStruct() || varTy->getKind() == MirTypeKind::Array)
        {
            emitMemZero(m_mirCtx, m_currentBlock, slot, (varTy->getTotalSizeInBits() + 7) / 8);
        }
        else
        {
            MirOperand *zero = makeZero(m_mirCtx, varTy);
            emitStore(m_mirCtx, m_currentBlock, slot, zero);
        }
    }
}

void EdgFunctionLowerer::patchLocalConstantAddresses(const a_constant *c, MirOperand *basePtr, size_t baseOffset)
{
    if (!c || !basePtr)
    {
        return;
    }
    auto *tt = m_mirCtx.getTypeTable();
    MirOperandBuilder ob(&m_mirCtx);
    switch (c->kind)
    {
        case ck_address:
        {
            if (c->variant.address.kind == abk_variable && c->variant.address.variant.variable)
            {
                a_variable_ptr v = c->variant.address.variant.variable;
                if (m_globalVars.find(v) == m_globalVars.end())
                {
                    MirOperand *localAddr = getOrCreateLocalAlloca(v);
                    if (localAddr)
                    {
                        if (c->variant.address.offset != 0)
                        {
                            MirOperand *addendOp = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(c->variant.address.offset), 64));
                            localAddr = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::ADD, localAddr->getMirType(), localAddr, addendOp);
                        }
                        MirOperand *dstPtr = basePtr;
                        if (baseOffset > 0)
                        {
                            MirOperand *offOp = ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(baseOffset), 64));
                            dstPtr = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::ADD, tt->getPtr(tt->i64()), basePtr, offOp);
                        }
                        emitStore(m_mirCtx, m_currentBlock, dstPtr, localAddr);
                    }
                }
            }
            break;
        }
        case ck_aggregate:
        {
            a_type_ptr aggTy = c->type ? skip_typerefs(c->type) : nullptr;
            if (aggTy && aggTy->kind == tk_struct)
            {
                a_field_ptr field = aggTy->variant.class_struct_union.field_list;
                for (a_constant_ptr elem = c->variant.aggregate.first_constant; elem != nullptr && field != nullptr;
                     elem = elem->next, field = field->next)
                {
                    patchLocalConstantAddresses(elem, basePtr, baseOffset + static_cast<size_t>(field->offset));
                }
            }
            else if (aggTy && aggTy->kind == tk_union)
            {
                if (c->variant.aggregate.first_constant)
                {
                    patchLocalConstantAddresses(c->variant.aggregate.first_constant, basePtr, baseOffset);
                }
            }
            else if (aggTy && aggTy->kind == tk_array)
            {
                MirType *elemTy = aggTy->variant.array.element_type ? m_typeMapper.mapType(aggTy->variant.array.element_type) : nullptr;
                const size_t elemBytes = elemTy ? (elemTy->getTotalSizeInBits() + 7) / 8 : 0;
                size_t idx = 0;
                for (a_constant_ptr elem = c->variant.aggregate.first_constant; elem != nullptr; elem = elem->next)
                {
                    if (elem->kind == ck_init_repeat)
                    {
                        const size_t cnt = static_cast<size_t>(elem->variant.init_repeat.count);
                        for (size_t i = 0; i < cnt; ++i)
                        {
                            patchLocalConstantAddresses(elem->variant.init_repeat.constant, basePtr, baseOffset + (idx + i) * elemBytes);
                        }
                        idx += cnt;
                    }
                    else
                    {
                        patchLocalConstantAddresses(elem, basePtr, baseOffset + idx * elemBytes);
                        ++idx;
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

MirOperand *EdgFunctionLowerer::lowerConstant(const a_constant *con)
{
    if (!con)
    {
        return nullptr;
    }
    MirOperandBuilder ob(&m_mirCtx);
    MirType *ty = m_typeMapper.mapType(con->type);

    switch (con->kind)
    {
        case ck_integer:
        {
            if (!ty || ty == m_mirCtx.getTypeTable()->_void())
            {
                ty = m_mirCtx.getTypeTable()->i64();
            }
            a_boolean ovf = FALSE;
            const int64_t v = static_cast<int64_t>(value_of_integer_constant(const_cast<a_constant *>(con), &ovf));
            if (ty->getKind() == MirTypeKind::Pointer)
            {
                MirOperand *intOp = ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(v, 64));
                return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::MOV, ty, intOp);
            }
            return ob.buildInt(ty, FlexInt(v, ty->getTotalSizeInBits()));
        }
        case ck_float:
        {
            if (!ty || (ty != m_mirCtx.getTypeTable()->f32() && ty != m_mirCtx.getTypeTable()->f64()))
            {
                ty = m_mirCtx.getTypeTable()->f64();
            }
            double dv = 0.0;
            std::memcpy(&dv, &con->variant.float_value,
                        std::min(sizeof(dv), sizeof(con->variant.float_value)));
            return ob.buildFloat(ty, (ty == m_mirCtx.getTypeTable()->f32())
                                             ? FlexFloat(static_cast<float>(dv))
                                             : FlexFloat(dv));
        }
        case ck_address:
            if (con->variant.address.kind == abk_variable && con->variant.address.variant.variable)
            {
                if (auto it = m_globalVars.find(con->variant.address.variant.variable); it != m_globalVars.end())
                {
                    return ob.buildRef(it->second, 0);
                }
                if (MirOperand *localRef = getOrCreateLocalAlloca(con->variant.address.variant.variable))
                {
                    return localRef;
                }
            }
            if (con->variant.address.kind == abk_routine && con->variant.address.variant.routine)
            {
                if (auto it = m_functions.find(con->variant.address.variant.routine); it != m_functions.end())
                {
                    return ob.buildRef(it->second);
                }
            }
            if (con->variant.address.kind == abk_constant && con->variant.address.variant.constant)
            {
                return lowerConstant(con->variant.address.variant.constant);
            }
            return ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0), 64));
        case ck_string:
        {
            const char *strData = con->variant.string.value ? con->variant.string.value : "";
            const size_t strLen = static_cast<size_t>(con->variant.string.length);
            MirType *arrTy = m_mirCtx.getTypeTable()->getArray(m_mirCtx.getTypeTable()->i8(), strLen > 0 ? strLen : 1);
            std::string gvName = ".str." + std::to_string(m_mirCtx.getGlobalVars().size());
            MirGlobalVarBuilder gb(&m_mirCtx);
            MirGlobalVar *gv = gb.build(MirLinkage::Internal, arrTy,
                                        std::pmr::string(gvName, m_mirCtx.getGlobalAllocator()), nullptr);
            if (gv)
            {
                gv->setConstant(true);
                if (strLen > 0)
                {
                    gv->setRawBytes(std::vector<uint8_t>(
                        reinterpret_cast<const uint8_t *>(strData),
                        reinterpret_cast<const uint8_t *>(strData) + strLen));
                }
                else
                {
                    gv->setRawBytes({ 0 });
                }
                m_mirCtx.appendGlobalVar(gv);
            }
            return ob.buildRef(gv, 0);
        }
        default:
            return ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0), 64));
    }
}

// va_list is an array of __va_list_tag; as a parameter it decays to a pointer, so the cursor
// lives in the caller's storage and the pointer value (not the parameter slot) is its address.
MirOperand *EdgFunctionLowerer::lowerVaListAddr(const an_expr_node *expr)
{
    a_type_ptr ty = expr ? skip_typerefs(expr->type) : nullptr;
    if (ty && ty->kind == tk_pointer)
    {
        return lowerExpr(expr);
    }
    return lowerLvalue(expr);
}
MirOperand *EdgFunctionLowerer::lowerLvalue(const an_expr_node *expr)
{
    if (!expr)
    {
        return nullptr;
    }
    switch (expr->kind)
    {
        case enk_variable:
        {
            a_variable_ptr v = expr->variant.variable.ptr;
            if (!v)
            {
                return nullptr;
            }
            if (auto it = m_globalVars.find(v); it != m_globalVars.end())
            {
                MirOperandBuilder ob(&m_mirCtx);
                return ob.buildRef(it->second, 0);
            }
            return getOrCreateLocalAlloca(v);
        }
        case enk_operation:
            if (expr->variant.operation.kind == eok_indirect)
            {
                return lowerExpr(expr->variant.operation.operands);
            }
            if (expr->variant.operation.kind == eok_dot_field ||
                expr->variant.operation.kind == eok_points_to_field)
            {
                an_expr_node_ptr baseExpr = expr->variant.operation.operands;
                an_expr_node_ptr fieldExpr = baseExpr ? baseExpr->next : nullptr;
                MirOperand *basePtr = (expr->variant.operation.kind == eok_dot_field)
                                              ? lowerLvalue(baseExpr)
                                              : lowerExpr(baseExpr);
                if (!basePtr || !fieldExpr || fieldExpr->kind != enk_field || !fieldExpr->variant.field.ptr)
                {
                    return basePtr;
                }
                const int64_t off = static_cast<int64_t>(fieldExpr->variant.field.ptr->offset);
                if (off == 0)
                {
                    return basePtr;
                }
                MirOperandBuilder ob(&m_mirCtx);
                MirOperand *offOp = ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(off, 64));
                return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::ADD, basePtr->getMirType(), basePtr, offOp);
            }
            if (expr->variant.operation.kind == eok_subscript)
            {
                an_expr_node_ptr baseExpr = expr->variant.operation.operands;
                an_expr_node_ptr idxExpr = baseExpr ? baseExpr->next : nullptr;
                MirOperand *basePtr = lowerExpr(baseExpr);
                MirOperand *idxVal = lowerExpr(idxExpr);
                if (!basePtr)
                {
                    basePtr = makeZero(m_mirCtx, m_mirCtx.getTypeTable()->getPtr(m_mirCtx.getTypeTable()->i8()));
                }
                if (!idxVal)
                {
                    idxVal = makeZero(m_mirCtx, m_mirCtx.getTypeTable()->i64());
                }
                MirType *elemTy = m_typeMapper.mapType(expr->type);
                const int64_t elemSize = elemTy ? static_cast<int64_t>(elemTy->getTotalSizeInBits() / 8) : 8;
                MirOperand *idx64 = convertValue(idxVal, idxVal->getMirType(), m_mirCtx.getTypeTable()->i64(),
                                                 isSignedIntType(idxExpr->type));
                MirOperand *byteOff = emitScaleIndex(m_mirCtx, m_currentBlock, idx64, elemSize > 0 ? elemSize : 1);
                return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::ADD, basePtr->getMirType(), basePtr, byteOff);
            }
            break;
        default:
            break;
    }
    return lowerExpr(expr);
}

MirOperand *EdgFunctionLowerer::lowerExpr(const an_expr_node *expr)
{
    if (!expr)
    {
        return nullptr;
    }

    switch (expr->kind)
    {
        case enk_constant:
            return lowerConstant(expr->variant.constant.ptr);

        case enk_variable:
        {
            MirOperand *addr = lowerLvalue(expr);
            MirType *ty = m_typeMapper.mapType(expr->type);
            if (!addr || !ty || ty == m_mirCtx.getTypeTable()->_void())
            {
                return addr;
            }
            return emitLoad(m_mirCtx, m_currentBlock, ty, addr);
        }

        case enk_operation:
            return lowerOperation(expr);

        case enk_reuse_value:
            if (expr->variant.reused_value_init && expr->variant.reused_value_init->kind == dik_expression)
            {
                return lowerExpr(expr->variant.reused_value_init->variant.expression);
            }
            return nullptr;

        case enk_routine:
            if (expr->variant.routine.ptr)
            {
                if (auto it = m_functions.find(expr->variant.routine.ptr); it != m_functions.end())
                {
                    return MirOperandBuilder(&m_mirCtx).buildRef(it->second);
                }
            }
            return nullptr;

        case enk_statement:
        {
            a_statement_ptr blk = expr->variant.statement;
            if (!blk)
            {
                return nullptr;
            }
            if (blk->kind != stmk_block)
            {
                if (blk->kind == stmk_expr && blk->expr)
                {
                    return lowerExpr(blk->expr);
                }
                lowerStatement(blk);
                return nullptr;
            }
            // Find the last meaningful statement (GNU statement-expression result).
            a_statement_ptr lastMeaningful = nullptr;
            for (a_statement_ptr s = blk->variant.block.statements; s != nullptr; s = s->next)
            {
                if (s->kind != stmk_empty && s->kind != stmk_decl)
                {
                    lastMeaningful = s;
                }
            }
            MirOperand *result = nullptr;
            for (a_statement_ptr s = blk->variant.block.statements; s != nullptr; s = s->next)
            {
                if (isBlockTerminated(m_currentBlock))
                {
                    if (s->kind != stmk_label && s->kind != stmk_switch_case && s->kind != stmk_block &&
                        s->kind != stmk_if && s->kind != stmk_while && s->kind != stmk_end_test_while &&
                        s->kind != stmk_for && s->kind != stmk_switch)
                    {
                        continue;
                    }
                    if (s->kind != stmk_label && s->kind != stmk_switch_case)
                    {
                        m_currentBlock = createBlock("dead");
                    }
                }
                if (s == lastMeaningful && (s->kind == stmk_expr || s->kind == stmk_stmt_expr_result))
                {
                    if (s->expr)
                    {
                        result = lowerExpr(s->expr);
                    }
                    else if (s->kind == stmk_stmt_expr_result && s->variant.stmt_expr_result.dynamic_init)
                    {
                        lowerDynamicInit(s->variant.stmt_expr_result.dynamic_init);
                        if (s->variant.stmt_expr_result.dynamic_init->variable)
                        {
                            MirOperand *varSlot = getOrCreateLocalAlloca(s->variant.stmt_expr_result.dynamic_init->variable);
                            MirType *varTy = m_typeMapper.mapType(s->variant.stmt_expr_result.dynamic_init->variable->type);
                            result = emitLoad(m_mirCtx, m_currentBlock, varTy, varSlot);
                        }
                    }
                }
                else
                {
                    lowerStatement(s);
                }
            }
            return result;
        }

        default:
            return nullptr;
    }
}

MirOperand *EdgFunctionLowerer::lowerOperation(const an_expr_node *expr)
{
    const an_expr_operator_kind op = expr->variant.operation.kind;
    an_expr_node_ptr op0 = expr->variant.operation.operands;
    an_expr_node_ptr op1 = op0 ? op0->next : nullptr;
    an_expr_node_ptr op2 = op1 ? op1->next : nullptr;
    MirType *resTy = m_typeMapper.mapType(expr->type);
    auto *tt = m_mirCtx.getTypeTable();

    MirOperandBuilder ob(&m_mirCtx);

    switch (op)
    {
        case eok_address_of:
            return lowerLvalue(op0);

        case eok_array_to_pointer:
            if (op0 && op0->kind == enk_constant)
            {
                return lowerExpr(op0);
            }
            return lowerLvalue(op0);

        case eok_indirect:
        {
            MirOperand *ptr = lowerExpr(op0);
            if (!resTy || resTy == tt->_void())
            {
                return ptr;
            }
            return emitLoad(m_mirCtx, m_currentBlock, resTy, ptr);
        }

        case eok_dot_field:
        case eok_points_to_field:
        case eok_subscript:
        {
            MirOperand *addr = lowerLvalue(expr);
            if (!resTy || resTy == tt->_void())
            {
                return addr;
            }
            if (a_field_ptr bf = getBitField(expr))
            {
                const size_t bitOff = static_cast<size_t>(bf->offset_bit_remainder);
                const size_t bitSize = static_cast<size_t>(bf->bit_size);
                MirType *loadTy = pickBitFieldLoadType(tt, bitOff + bitSize);
                const size_t loadBits = loadTy->getTotalSizeInBits();
                MirOperand *val = emitLoad(m_mirCtx, m_currentBlock, loadTy, addr);
                if (isSignedIntType(bf->type))
                {
                    if (bitOff + bitSize < loadBits)
                    {
                        val = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SHL, loadTy, val,
                                         ob.buildInt(loadTy, FlexInt(static_cast<int64_t>(loadBits - bitOff - bitSize), loadBits)));
                    }
                    if (bitSize < loadBits)
                    {
                        val = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SAR, loadTy, val,
                                         ob.buildInt(loadTy, FlexInt(static_cast<int64_t>(loadBits - bitSize), loadBits)));
                    }
                }
                else
                {
                    if (bitOff > 0)
                    {
                        val = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SHR, loadTy, val,
                                         ob.buildInt(loadTy, FlexInt(static_cast<int64_t>(bitOff), loadBits)));
                    }
                    if (bitSize < loadBits)
                    {
                        const uint64_t mask = (1ULL << bitSize) - 1ULL;
                        val = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::AND, loadTy, val,
                                         ob.buildInt(loadTy, FlexInt(static_cast<int64_t>(mask), loadBits)));
                    }
                }
                return convertValue(val, loadTy, resTy, isSignedIntType(bf->type));
            }
            return emitLoad(m_mirCtx, m_currentBlock, resTy, addr);
        }

        case eok_assign:
        {
            MirOperand *lhsAddr = lowerLvalue(op0);
            MirType *lhsTy = m_typeMapper.mapType(op0->type);
            if (lhsTy && (lhsTy->isStruct() || lhsTy->getKind() == MirTypeKind::Array))
            {
                const size_t numBytes = (lhsTy->getTotalSizeInBits() + 7) / 8;
                if (op1 && op1->kind == enk_constant && op1->variant.constant.ptr)
                {
                    a_constant_ptr c = op1->variant.constant.ptr;
                    if (lhsAddr)
                    {
                        if (c->kind == ck_aggregate && c->variant.aggregate.first_constant == nullptr)
                        {
                            emitMemZero(m_mirCtx, m_currentBlock, lhsAddr, numBytes);
                        }
                        else if (MirOperand *rhsAddr = lowerConstant(c))
                        {
                            if (rhsAddr->getMirType() && rhsAddr->getMirType()->getKind() == MirTypeKind::Pointer)
                            {
                                emitMemCopy(m_mirCtx, m_currentBlock, lhsAddr, rhsAddr, numBytes);
                            }
                            else
                            {
                                emitMemZero(m_mirCtx, m_currentBlock, lhsAddr, numBytes);
                            }
                        }
                    }
                    return lhsAddr;
                }
                MirOperand *rhsAddr = lowerLvalue(op1);
                if (lhsAddr && rhsAddr)
                {
                    emitMemCopy(m_mirCtx, m_currentBlock, lhsAddr, rhsAddr, numBytes);
                }
                return lhsAddr ? lhsAddr : rhsAddr;
            }
            MirOperand *rhsVal = lowerExpr(op1);
            if (lhsAddr && rhsVal)
            {
                if (a_field_ptr bf = getBitField(op0))
                {
                    const size_t bitOff = static_cast<size_t>(bf->offset_bit_remainder);
                    const size_t bitSize = static_cast<size_t>(bf->bit_size);
                    MirType *loadTy = pickBitFieldLoadType(tt, bitOff + bitSize);
                    const size_t loadBits = loadTy->getTotalSizeInBits();
                    MirOperand *valInLoad = convertValue(rhsVal, rhsVal->getMirType(), loadTy, isSignedIntType(op1->type));
                    const uint64_t rawMask = (bitSize >= 64) ? ~0ULL : ((1ULL << bitSize) - 1ULL);
                    const uint64_t clearMask = ~(rawMask << bitOff);
                    MirOperand *oldWord = emitLoad(m_mirCtx, m_currentBlock, loadTy, lhsAddr);
                    MirOperand *cleared = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::AND, loadTy, oldWord,
                                                     ob.buildInt(loadTy, FlexInt(static_cast<int64_t>(clearMask), loadBits)));
                    MirOperand *masked = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::AND, loadTy, valInLoad,
                                                    ob.buildInt(loadTy, FlexInt(static_cast<int64_t>(rawMask), loadBits)));
                    if (bitOff > 0)
                    {
                        masked = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SHL, loadTy, masked,
                                            ob.buildInt(loadTy, FlexInt(static_cast<int64_t>(bitOff), loadBits)));
                    }
                    MirOperand *combined = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::OR, loadTy, cleared, masked);
                    emitStore(m_mirCtx, m_currentBlock, lhsAddr, combined);
                    return convertValue(rhsVal, rhsVal->getMirType(), lhsTy, isSignedIntType(op1->type));
                }
                rhsVal = convertValue(rhsVal, rhsVal->getMirType(), lhsTy, isSignedIntType(op1->type));
                emitStore(m_mirCtx, m_currentBlock, lhsAddr, rhsVal);
            }
            return rhsVal;
        }

        case eok_cast:
        case eok_ref_cast:
        {
            MirOperand *val = lowerExpr(op0);
            return convertValue(val, val ? val->getMirType() : resTy, resTy, isSignedIntType(op0->type));
        }

        case eok_add:
        case eok_subtract:
        case eok_multiply:
        case eok_divide:
        {
            MirOperand *lhs = lowerExpr(op0);
            MirOperand *rhs = lowerExpr(op1);
            const bool isFlt = isFloatType(expr->type);
            if (isFlt)
            {
                if (lhs && lhs->getMirType() != resTy)
                {
                    lhs = convertValue(lhs, lhs->getMirType(), resTy, true);
                }
                if (rhs && rhs->getMirType() != resTy)
                {
                    rhs = convertValue(rhs, rhs->getMirType(), resTy, true);
                }
            }
            MirInstructionOpCode binOp = MirInstructionOpCode::ADD;
            if (op == eok_add) binOp = isFlt ? MirInstructionOpCode::FADD : MirInstructionOpCode::ADD;
            else if (op == eok_subtract) binOp = isFlt ? MirInstructionOpCode::FSUB : MirInstructionOpCode::SUB;
            else if (op == eok_multiply) binOp = isFlt ? MirInstructionOpCode::FMUL : MirInstructionOpCode::IMUL;
            else binOp = isFlt ? MirInstructionOpCode::FDIV : (isSignedIntType(expr->type) ? MirInstructionOpCode::IDIV : MirInstructionOpCode::DIV);
            return emitBinary(m_mirCtx, m_currentBlock, binOp, resTy, lhs, rhs);
        }
        case eok_remainder:
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::REM,
                              resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_and:
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::AND, resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_or:
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::OR, resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_xor:
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::XOR, resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_shiftl:
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SHL, resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_shiftr:
            return emitBinary(m_mirCtx, m_currentBlock,
                              isSignedIntType(op0->type) ? MirInstructionOpCode::SAR : MirInstructionOpCode::SHR,
                              resTy, lowerExpr(op0), lowerExpr(op1));

        case eok_negate:
        {
            MirOperand *a = lowerExpr(op0);
            if (isFloatType(expr->type))
            {
                if (a && a->getMirType() != resTy)
                {
                    a = convertValue(a, a->getMirType(), resTy, true);
                }
                MirOperand *zero = ob.buildFloat(resTy, (resTy == tt->f32()) ? FlexFloat(0.0f) : FlexFloat(0.0));
                return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::FSUB, resTy, zero, a);
            }
            MirOperand *zero = ob.buildInt(resTy, FlexInt(static_cast<int64_t>(0), resTy->getTotalSizeInBits()));
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SUB, resTy, zero, a);
        }
        case eok_complement:
        {
            MirOperand *a = lowerExpr(op0);
            MirOperand *allOnes = ob.buildInt(resTy, FlexInt(static_cast<int64_t>(-1), resTy->getTotalSizeInBits()));
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::XOR, resTy, a, allOnes);
        }
        case eok_not:
        {
            MirOperand *a = toBool(lowerExpr(op0));
            MirOperand *zero = ob.buildInt(tt->i1(), FlexInt(static_cast<int64_t>(0), 1));
            MirOperand *inv = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::CMP_EQ, tt->i1(), a, zero);
            return convertValue(inv, tt->i1(), resTy, false);
        }

        case eok_eq:
        case eok_ne:
        case eok_lt:
        case eok_gt:
        case eok_le:
        case eok_ge:
        {
            MirOperand *cmp = lowerComparisonI1(expr);
            return convertValue(cmp, tt->i1(), resTy, false);
        }

        case eok_comma:
            lowerExpr(op0);
            return lowerExpr(op1);

        case eok_question:
        {
            MirBlock *thenBB = createBlock("tern_then");
            MirBlock *elseBB = createBlock("tern_else");
            MirBlock *mergeBB = createBlock("tern_merge");
            MirOperand *slot = (resTy && resTy != tt->_void()) ? emitAlloca(m_mirCtx, m_entryBlock, resTy) : nullptr;

            lowerCondBranch(op0, thenBB, elseBB);

            m_currentBlock = thenBB;
            MirOperand *v1 = lowerExpr(op1);
            if (slot && v1)
            {
                v1 = convertValue(v1, v1->getMirType(), resTy, isSignedIntType(op1->type));
                emitStore(m_mirCtx, m_currentBlock, slot, v1);
            }
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = elseBB;
            MirOperand *v2 = lowerExpr(op2);
            if (slot && v2)
            {
                v2 = convertValue(v2, v2->getMirType(), resTy, isSignedIntType(op2->type));
                emitStore(m_mirCtx, m_currentBlock, slot, v2);
            }
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = mergeBB;
            return slot ? emitLoad(m_mirCtx, m_currentBlock, resTy, slot) : nullptr;
        }

        case eok_call:
        {
            a_routine_ptr directRoutine = nullptr;
            if (op0 && op0->kind == enk_routine && op0->variant.routine.ptr)
            {
                directRoutine = op0->variant.routine.ptr;
            }
            else if (op0 && op0->kind == enk_constant && op0->variant.constant.ptr &&
                     op0->variant.constant.ptr->kind == ck_address &&
                     op0->variant.constant.ptr->variant.address.kind == abk_routine)
            {
                directRoutine = op0->variant.constant.ptr->variant.address.variant.routine;
            }
            if (directRoutine && directRoutine->source_corresp.name)
            {
                std::string calleeName(directRoutine->source_corresp.name);
                if (calleeName == "__builtin_compare_and_swap")
                {
                    MirType *rTy = (resTy && resTy != tt->_void()) ? resTy : tt->i32();
                    return ob.buildInt(rTy, FlexInt(static_cast<int64_t>(1), rTy->getTotalSizeInBits()));
                }
                if (calleeName == "__builtin_atomic_exchange")
                {
                    MirType *rTy = (resTy && resTy != tt->_void()) ? resTy : tt->i32();
                    return ob.buildInt(rTy, FlexInt(static_cast<int64_t>(0), rTy->getTotalSizeInBits()));
                }
                if (calleeName == "__builtin_alloca")
                {
                    MirOperand *szArg = op1 ? lowerExpr(op1) : makeZero(m_mirCtx, tt->i64());
                    MirOperand *sz64 = convertValue(szArg, szArg ? szArg->getMirType() : tt->i64(), tt->i64(), false);
                    if (dynamic_cast<MirRegister *>(sz64) == nullptr)
                    {
                        MirOperand *tmp = ob.buildVReg(tt->i64(), "alloca_sz");
                        MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                                .build(MirInstructionOpCode::MOV, nullptr, { tmp, sz64 });
                        sz64 = tmp;
                    }
                    MirType *ptrTy = (resTy && resTy->getKind() == MirTypeKind::Pointer) ? resTy : tt->getPtr(tt->i8());
                    MirOperand *dst = ob.buildVReg(ptrTy, "alloca");
                    MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                            .build(MirInstructionOpCode::DALLOC, nullptr, { dst, sz64 });
                    if (m_mirFunc->getAnalysisData())
                    {
                        m_mirFunc->getAnalysisData()->m_hasDynamicAllocs = true;
                    }
                    return dst;
                }
            }
            MirOperand *callee = lowerExpr(op0);
            if (!callee)
            {
                return (resTy && resTy != tt->_void()) ? makeZero(m_mirCtx, resTy) : nullptr;
            }
            std::vector<MirOperand *> ops;
            const size_t resSizeBytes = (resTy && resTy->isStruct()) ? ((resTy->getTotalSizeInBits() + 7) / 8) : 0;
            const bool isSmallStructRet = (resTy && resTy->isStruct() && resSizeBytes <= 8);
            const bool isLargeStructRet = (resTy && resTy->isStruct() && resSizeBytes > 8);
            MirType *callRetTy = resTy;
            MirOperand *sretSlot = nullptr;
            if (isSmallStructRet)
            {
                callRetTy = (resSizeBytes <= 1) ? tt->i8()
                          : (resSizeBytes <= 2) ? tt->i16()
                          : (resSizeBytes <= 4) ? tt->i32()
                                                : tt->i64();
            }
            else if (isLargeStructRet)
            {
                sretSlot = emitAlloca(m_mirCtx, m_entryBlock, resTy);
                callRetTy = tt->getPtr(resTy);
            }
            MirOperand *dst = (callRetTy && callRetTy != tt->_void()) ? ob.buildVReg(callRetTy, "call_res") : nullptr;
            if (!dst && callee->isOfType<MirRegister>())
            {
                // CALL treats a leading register as the destination; give void indirect
                // calls a dummy destination so the callee register is not misread as one.
                dst = ob.buildVReg(tt->i64(), "call_void_dst");
                ops.push_back(dst);
                dst = nullptr;
            }
            else if (dst)
            {
                ops.push_back(dst);
            }
            ops.push_back(callee);
            if (isLargeStructRet && sretSlot)
            {
                ops.push_back(sretSlot);
            }
            for (an_expr_node_ptr a = op1; a != nullptr; a = a->next)
            {
                MirOperand *argOp = lowerExpr(a);
                ops.push_back(argOp ? argOp : makeZero(m_mirCtx, tt->i64()));
            }
            MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                    .build(MirInstructionOpCode::CALL, nullptr, ops);
            if (isSmallStructRet && dst)
            {
                MirOperand *tmpSlot = emitAlloca(m_mirCtx, m_entryBlock, resTy);
                MirOperand *memOp = toMemOperand(m_mirCtx, m_currentBlock, callRetTy, tmpSlot);
                MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                        .build(MirInstructionOpCode::STORE, nullptr, { memOp, dst });
                return tmpSlot;
            }
            if (isLargeStructRet && sretSlot)
            {
                return sretSlot;
            }
            return dst;
        }

        case eok_land:
        case eok_lor:
        {
            const bool isAnd = (op == eok_land);
            MirBlock *rhsBB = createBlock(isAnd ? "land_rhs" : "lor_rhs");
            MirBlock *shortBB = createBlock(isAnd ? "land_false" : "lor_true");
            MirBlock *mergeBB = createBlock("logic_merge");
            MirType *logicTy = (resTy && isIntTy(tt, resTy) && resTy != tt->i1()) ? resTy : tt->i32();
            MirRegister *resReg = ob.buildVReg(logicTy, "logic_res");

            lowerCondBranch(op0, isAnd ? rhsBB : shortBB, isAnd ? shortBB : rhsBB);

            m_currentBlock = shortBB;
            MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                    .MOV(resReg, ob.buildInt(logicTy, FlexInt(static_cast<int64_t>(isAnd ? 0 : 1), logicTy->getTotalSizeInBits())));
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = rhsBB;
            MirOperand *rhs = lowerCond(op1);
            MirOperand *rhsInt = convertValue(rhs, tt->i1(), logicTy, false);
            MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append).MOV(resReg, rhsInt);
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = mergeBB;
            return convertValue(resReg, logicTy, resTy, false);
        }

        case eok_pre_incr:
        case eok_post_incr:
        case eok_pre_decr:
        case eok_post_decr:
        {
            const bool isPre = (op == eok_pre_incr || op == eok_pre_decr);
            const bool isInc = (op == eok_pre_incr || op == eok_post_incr);
            MirOperand *addr = lowerLvalue(op0);
            MirType *valTy = m_typeMapper.mapType(op0->type);
            MirOperand *oldVal = emitLoad(m_mirCtx, m_currentBlock, valTy, addr);
            int64_t ptrStride = 1;
            if (valTy && valTy->getKind() == MirTypeKind::Pointer)
            {
                a_type_ptr pt = skip_typerefs(op0->type);
                if (pt && pt->kind == tk_pointer && pt->variant.pointer.type)
                {
                    MirType *elemTy = m_typeMapper.mapType(pt->variant.pointer.type);
                    if (elemTy && elemTy->getTotalSizeInBits() >= 8)
                    {
                        ptrStride = static_cast<int64_t>(elemTy->getTotalSizeInBits() / 8);
                    }
                }
            }
            MirOperand *step = (valTy && valTy->getKind() == MirTypeKind::Pointer)
                                       ? ob.buildInt(tt->i64(), FlexInt(ptrStride, 64))
                                       : ob.buildInt(valTy, FlexInt(static_cast<int64_t>(1), valTy->getTotalSizeInBits()));
            MirOperand *newVal = emitBinary(m_mirCtx, m_currentBlock,
                                            isInc ? MirInstructionOpCode::ADD : MirInstructionOpCode::SUB,
                                            valTy, oldVal, step);
            emitStore(m_mirCtx, m_currentBlock, addr, newVal);
            return isPre ? newVal : oldVal;
        }

        case eok_add_assign:
        case eok_subtract_assign:
        case eok_padd_assign:
        case eok_psubtract_assign:
        case eok_multiply_assign:
        case eok_divide_assign:
        case eok_remainder_assign:
        case eok_and_assign:
        case eok_or_assign:
        case eok_xor_assign:
        case eok_shiftl_assign:
        case eok_shiftr_assign:
        {
            auto getPtrStride = [&](a_type_ptr ptrType) -> int64_t {
                a_type_ptr pt = skip_typerefs(ptrType);
                if (pt && pt->kind == tk_pointer && pt->variant.pointer.type)
                {
                    MirType *elemTy = m_typeMapper.mapType(pt->variant.pointer.type);
                    if (elemTy && elemTy->getTotalSizeInBits() >= 8)
                    {
                        return static_cast<int64_t>(elemTy->getTotalSizeInBits() / 8);
                    }
                }
                return 1;
            };
            MirOperand *addr = lowerLvalue(op0);
            MirType *lhsTy = m_typeMapper.mapType(op0->type);
            MirOperand *lhsVal = emitLoad(m_mirCtx, m_currentBlock, lhsTy, addr);
            MirOperand *rhsVal = lowerExpr(op1);
            const bool isSubAssign = (op == eok_subtract_assign || op == eok_psubtract_assign);
            if ((op == eok_add_assign || op == eok_padd_assign || isSubAssign) &&
                lhsTy && lhsTy->getKind() == MirTypeKind::Pointer)
            {
                MirOperand *idx = convertValue(rhsVal, rhsVal ? rhsVal->getMirType() : tt->i64(),
                                               tt->i64(), isSignedIntType(op1->type));
                const int64_t stride = getPtrStride(op0->type);
                if (stride > 1)
                {
                    MirOperand *strideOp = ob.buildInt(tt->i64(), FlexInt(stride, 64));
                    idx = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::IMUL, tt->i64(), idx, strideOp);
                }
                MirOperand *res = emitBinary(m_mirCtx, m_currentBlock,
                                             !isSubAssign ? MirInstructionOpCode::ADD : MirInstructionOpCode::SUB,
                                             lhsTy, lhsVal, idx);
                emitStore(m_mirCtx, m_currentBlock, addr, res);
                return res;
            }
            rhsVal = convertValue(rhsVal, rhsVal ? rhsVal->getMirType() : lhsTy, lhsTy, isSignedIntType(op0->type));
            MirInstructionOpCode binOp = MirInstructionOpCode::ADD;
            if (op == eok_subtract_assign) binOp = isFloatType(op0->type) ? MirInstructionOpCode::FSUB : MirInstructionOpCode::SUB;
            else if (op == eok_add_assign) binOp = isFloatType(op0->type) ? MirInstructionOpCode::FADD : MirInstructionOpCode::ADD;
            else if (op == eok_multiply_assign) binOp = isFloatType(op0->type) ? MirInstructionOpCode::FMUL : (isSignedIntType(op0->type) ? MirInstructionOpCode::IMUL : MirInstructionOpCode::IMUL);
            else if (op == eok_divide_assign) binOp = isFloatType(op0->type) ? MirInstructionOpCode::FDIV : (isSignedIntType(op0->type) ? MirInstructionOpCode::IDIV : MirInstructionOpCode::DIV);
            else if (op == eok_remainder_assign) binOp = MirInstructionOpCode::REM;
            else if (op == eok_and_assign) binOp = MirInstructionOpCode::AND;
            else if (op == eok_or_assign) binOp = MirInstructionOpCode::OR;
            else if (op == eok_xor_assign) binOp = MirInstructionOpCode::XOR;
            else if (op == eok_shiftl_assign) binOp = MirInstructionOpCode::SHL;
            else if (op == eok_shiftr_assign) binOp = isSignedIntType(op0->type) ? MirInstructionOpCode::SAR : MirInstructionOpCode::SHR;
            MirOperand *res = emitBinary(m_mirCtx, m_currentBlock, binOp, lhsTy, lhsVal, rhsVal);
            emitStore(m_mirCtx, m_currentBlock, addr, res);
            return res;
        }

        case eok_padd:
        case eok_psubtract:
        {
            auto getPtrStride = [&](a_type_ptr ptrType) -> int64_t {
                a_type_ptr pt = skip_typerefs(ptrType);
                if (pt && pt->kind == tk_pointer && pt->variant.pointer.type)
                {
                    MirType *elemTy = m_typeMapper.mapType(pt->variant.pointer.type);
                    if (elemTy && elemTy->getTotalSizeInBits() >= 8)
                    {
                        return static_cast<int64_t>(elemTy->getTotalSizeInBits() / 8);
                    }
                }
                return 1;
            };
            const bool op0IsPtr = (op0 && op0->type && skip_typerefs(op0->type)->kind == tk_pointer);
            an_expr_node_ptr ptrNode = (op == eok_padd && !op0IsPtr) ? op1 : op0;
            an_expr_node_ptr idxNode = (op == eok_padd && !op0IsPtr) ? op0 : op1;
            MirOperand *ptr = lowerExpr(ptrNode);
            MirOperand *rawIdx = lowerExpr(idxNode);
            MirOperand *idx = convertValue(rawIdx, rawIdx ? rawIdx->getMirType() : tt->i64(),
                                           tt->i64(), isSignedIntType(idxNode->type));
            const int64_t stride = getPtrStride(ptrNode->type);
            if (stride > 1)
            {
                idx = emitScaleIndex(m_mirCtx, m_currentBlock, idx, stride);
            }
            return emitBinary(m_mirCtx, m_currentBlock,
                              op == eok_padd ? MirInstructionOpCode::ADD : MirInstructionOpCode::SUB,
                              resTy, ptr, idx);
        }

        case eok_pdiff:
        {
            auto getPtrStride = [&](a_type_ptr ptrType) -> int64_t {
                a_type_ptr pt = skip_typerefs(ptrType);
                if (pt && pt->kind == tk_pointer && pt->variant.pointer.type)
                {
                    MirType *elemTy = m_typeMapper.mapType(pt->variant.pointer.type);
                    if (elemTy && elemTy->getTotalSizeInBits() >= 8)
                    {
                        return static_cast<int64_t>(elemTy->getTotalSizeInBits() / 8);
                    }
                }
                return 1;
            };
            MirOperand *diff = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SUB, resTy,
                                          lowerExpr(op0), lowerExpr(op1));
            const int64_t stride = getPtrStride(op0->type);
            if (stride > 1)
            {
                MirOperand *strideOp = ob.buildInt(resTy, FlexInt(stride, resTy->getTotalSizeInBits()));
                diff = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::IDIV, resTy, diff, strideOp);
            }
            return diff;
        }

        case eok_va_start:
        case eok_va_start_single_operand:
        {
            MirOperand *apAddr = lowerVaListAddr(op0);
            if (apAddr && m_vaAreaRef)
            {
                MirType *ptrTy = tt->getPtr(tt->i8());
                MirOperand *overflowPtrAddr = emitBinary(
                        m_mirCtx, m_currentBlock, MirInstructionOpCode::ADD, ptrTy,
                        m_vaAreaRef, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(8), 64)));
                MirOperand *overflowPtr = emitLoad(m_mirCtx, m_currentBlock, ptrTy, overflowPtrAddr);
                emitStore(m_mirCtx, m_currentBlock, apAddr, overflowPtr);
            }
            return nullptr;
        }

        case eok_va_arg:
        {
            MirOperand *apAddr = lowerVaListAddr(op0);
            MirType *ptrTy = tt->getPtr(tt->i8());
            MirOperand *curPtr = emitLoad(m_mirCtx, m_currentBlock, ptrTy, apAddr);
            MirOperand *nextPtr = emitBinary(
                    m_mirCtx, m_currentBlock, MirInstructionOpCode::ADD, ptrTy,
                    curPtr, ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(8), 64)));
            emitStore(m_mirCtx, m_currentBlock, apAddr, nextPtr);
            return emitLoad(m_mirCtx, m_currentBlock, resTy, curPtr);
        }

        case eok_va_end:
            return nullptr;

        case eok_va_copy:
        {
            MirOperand *dstAddr = lowerVaListAddr(op0);
            MirType *ptrTy = tt->getPtr(tt->i8());
            MirOperand *srcVal = emitLoad(m_mirCtx, m_currentBlock, ptrTy, lowerVaListAddr(op1));
            emitStore(m_mirCtx, m_currentBlock, dstAddr, srcVal);
            return nullptr;
        }

        default:
            return nullptr;
    }
}

a_field_ptr getBitField(const an_expr_node *expr)
{
    if (expr && expr->kind == enk_operation &&
        (expr->variant.operation.kind == eok_dot_field ||
         expr->variant.operation.kind == eok_points_to_field))
    {
        an_expr_node_ptr baseExpr = expr->variant.operation.operands;
        an_expr_node_ptr fieldExpr = baseExpr ? baseExpr->next : nullptr;
        if (fieldExpr && fieldExpr->kind == enk_field &&
            fieldExpr->variant.field.ptr && fieldExpr->variant.field.ptr->is_bit_field)
        {
            return fieldExpr->variant.field.ptr;
        }
    }
    return nullptr;
}

MirType *pickBitFieldLoadType(MirTypeTable *tt, size_t totalBits)
{
    if (totalBits <= 8) return tt->i8();
    if (totalBits <= 16) return tt->i16();
    if (totalBits <= 32) return tt->i32();
    return tt->i64();
}

} // namespace EzCompiler::CFrontend
