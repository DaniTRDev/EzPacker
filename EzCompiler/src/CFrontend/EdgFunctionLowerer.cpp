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
        if (reg->getMirType() && !isIntTy(ctx.getTypeTable(), reg->getMirType()))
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
            MirOperand *conv = ob2.buildVReg(targetIntTy, "conv");
            MirInstructionOpCode cop = (bTy->getTotalSizeInBits() < targetIntTy->getTotalSizeInBits())
                                               ? MirInstructionOpCode::ZEXT
                                               : MirInstructionOpCode::TRUNC;
            MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(cop, nullptr, { conv, bReg });
            safeB = conv;
        }
        else if (isIntTy(ctx.getTypeTable(), safeA->getMirType()))
        {
            MirType *targetIntTy = ctx.getTypeTable()->i64();
            MirType *aTy = safeA->getMirType();
            MirOperandBuilder ob2(&ctx);
            MirOperand *conv = ob2.buildVReg(targetIntTy, "conv_a");
            MirInstructionOpCode cop = (aTy->getTotalSizeInBits() < targetIntTy->getTotalSizeInBits())
                                               ? MirInstructionOpCode::ZEXT
                                               : MirInstructionOpCode::TRUNC;
            MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(cop, nullptr, { conv, safeA });
            safeA = conv;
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
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(op, nullptr, { dst, safeA, safeB });
    return dst;
}

MirOperand *emitAlloca(MirBuilderContext &ctx, MirBlock *blk, MirType *elemTy)
{
    MirOperandBuilder ob(&ctx);
    MirType *ptrTy = ctx.getTypeTable()->getPtr(elemTy);
    MirOperand *dst = ob.buildVReg(ptrTy, "slot");
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::ALLOC, nullptr, { dst });
    return dst;
}

MirOperand *emitLoad(MirBuilderContext &ctx, MirBlock *blk, MirType *ty, MirOperand *addr)
{
    if (!addr)
    {
        return makeZero(ctx, ty);
    }
    MirType *safeTy = (ty && ty != ctx.getTypeTable()->_void()) ? ty : ctx.getTypeTable()->i64();
    MirOperand *memOp = toMemOperand(ctx, blk, safeTy, addr);
    MirOperandBuilder ob(&ctx);
    MirOperand *dst = ob.buildVReg(safeTy, "ld");
    MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::LOAD, nullptr, { dst, memOp });
    return dst;
}

void emitStore(MirBuilderContext &ctx, MirBlock *blk, MirOperand *addr, MirOperand *val)
{
    if (!addr || !val)
    {
        return;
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
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::RET, nullptr, { val });
    }
    else
    {
        MirInstructionBuilder(&ctx, blk, InsertionType::Append).build(MirInstructionOpCode::RET, nullptr, {});
    }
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
        const std::unordered_map<const a_routine *, MirFunction *> &functions) :
    m_driverCtx(driverCtx),
    m_mirCtx(mirCtx),
    m_mirFunc(mirFunc),
    m_routine(routine),
    m_bodyScope(bodyScope),
    m_typeMapper(typeMapper),
    m_globalVars(globalVars),
    m_functions(functions)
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

    MirOperand *slot = emitAlloca(m_mirCtx, m_entryBlock, varTy);
    if (varTy->isStruct() && m_mirFunc->getStackFrame())
    {
        m_mirFunc->getStackFrame()->create(0, varTy, StackFrameObjectSource::Variable);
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
        return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SITOFP, toTy, val);
    }
    if (fromFloat && !toFloat)
    {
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

    if (m_bodyScope->variant.routine.ptr == m_routine && m_bodyScope->variables != nullptr)
    {
        auto paramIt = m_mirFunc->getParameters().begin();
        for (a_variable_ptr v = m_bodyScope->variables; v != nullptr; v = v->next)
        {
            if (v->is_parameter)
            {
                MirOperand *slot = getOrCreateLocalAlloca(v);
                if (paramIt != m_mirFunc->getParameters().end())
                {
                    emitStore(m_mirCtx, m_currentBlock, slot, *paramIt);
                    ++paramIt;
                }
            }
        }
    }

    if (m_bodyScope->assoc_block != nullptr)
    {
        lowerStatement(m_bodyScope->assoc_block);
    }

    emitJmp(m_mirCtx, m_entryBlock, m_currentBlock);

    if (!isBlockTerminated(m_currentBlock))
    {
        MirType *retTy = m_mirFunc->getReturnType();
        if (!retTy || retTy == m_mirCtx.getTypeTable()->_void())
        {
            emitRet(m_mirCtx, m_currentBlock, nullptr);
        }
        else
        {
            MirOperandBuilder ob(&m_mirCtx);
            MirOperand *zero = (retTy == m_mirCtx.getTypeTable()->f32() || retTy == m_mirCtx.getTypeTable()->f64())
                                       ? static_cast<MirOperand *>(ob.buildFloat(retTy, FlexFloat(0.0)))
                                       : static_cast<MirOperand *>(ob.buildInt(retTy, FlexInt(static_cast<int64_t>(0), retTy->getTotalSizeInBits())));
            emitRet(m_mirCtx, m_currentBlock, zero);
        }
    }

    return !m_hadError;
}

void EdgFunctionLowerer::lowerStatement(const a_statement *stmt)
{
    if (!stmt || isBlockTerminated(m_currentBlock))
    {
        return;
    }

    SourceReference *stmtRef = nullptr;
    if (stmt->position.seq != 0 && m_driverCtx.getSourceManager() != nullptr)
    {
        a_line_number line = 0;
        a_boolean at_eof = FALSE;
        a_source_file_ptr file = source_file_for_seq(stmt->position.seq, &line, &at_eof, FALSE);
        if (file && file->file_name)
        {
            stmtRef = m_driverCtx.getSourceManager()->createReference(0, 1, file->file_name);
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
                    break;
                }
                lowerStatement(s);
            }
            break;

        case stmk_if:
        {
            MirOperand *cond = toBool(lowerExpr(stmt->expr));
            MirBlock *thenBB = createBlock("if_then");
            MirBlock *elseBB = stmt->variant.if_stmt.else_statement ? createBlock("if_else") : nullptr;
            MirBlock *mergeBB = createBlock("if_merge");

            emitBrCond(m_mirCtx, m_currentBlock, cond, thenBB, elseBB ? elseBB : mergeBB);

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
            MirOperand *cond = toBool(lowerExpr(stmt->expr));
            emitBrCond(m_mirCtx, m_currentBlock, cond, bodyBB, exitBB);

            m_currentBlock = bodyBB;
            lowerStatement(stmt->variant.loop_statement);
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
            lowerStatement(stmt->variant.loop_statement);
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, condBB);
            }

            m_currentBlock = condBB;
            MirOperand *cond = toBool(lowerExpr(stmt->expr));
            emitBrCond(m_mirCtx, m_currentBlock, cond, bodyBB, exitBB);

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
                MirOperand *cond = toBool(lowerExpr(stmt->expr));
                emitBrCond(m_mirCtx, m_currentBlock, cond, bodyBB, exitBB);
            }
            else
            {
                emitJmp(m_mirCtx, m_currentBlock, bodyBB);
            }

            m_currentBlock = bodyBB;
            lowerStatement(stmt->variant.for_loop.statement);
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
            if (stmt->variant.label.ptr)
            {
                emitJmp(m_mirCtx, m_currentBlock, getOrCreateLabelBlock(stmt->variant.label.ptr));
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
            MirOperand *retVal = stmt->expr ? lowerExpr(stmt->expr) : nullptr;
            if (retVal && m_mirFunc->getReturnType())
            {
                retVal = convertValue(retVal, retVal->getMirType(), m_mirFunc->getReturnType(),
                                      stmt->expr ? isSignedIntType(stmt->expr->type) : true);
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
                MirBlock *caseBB = getOrCreateLabelBlock(c->stmt ? c->stmt->variant.label.ptr : nullptr);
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
                lowerStatement(stmt->variant.switch_stmt.body_statement);
            }
            if (!isBlockTerminated(m_currentBlock))
            {
                emitJmp(m_mirCtx, m_currentBlock, afterBB);
            }
            m_currentBlock = afterBB;
            break;
        }

        case stmk_switch_case:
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
    if (!init)
    {
        return;
    }
    if (init->kind == dik_expression && init->variant.expression)
    {
        MirOperand *val = lowerExpr(init->variant.expression);
        if (init->variable && val)
        {
            MirOperand *slot = getOrCreateLocalAlloca(init->variable);
            emitStore(m_mirCtx, m_currentBlock, slot, val);
        }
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
            return ob.buildFloat(ty, FlexFloat(dv));
        }
        case ck_address:
            if (con->variant.address.kind == abk_variable && con->variant.address.variant.variable)
            {
                if (auto it = m_globalVars.find(con->variant.address.variant.variable); it != m_globalVars.end())
                {
                    return ob.buildRef(it->second, 0);
                }
            }
            return ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0), 64));
        case ck_string:
        {
            const char *strData = con->variant.string.value ? con->variant.string.value : "";
            const size_t strLen = static_cast<size_t>(con->variant.string.length);
            MirType *arrTy = m_mirCtx.getTypeTable()->getArray(m_mirCtx.getTypeTable()->i8(), strLen > 0 ? strLen : 1);
            std::string gvName = ".str." + std::to_string(reinterpret_cast<uintptr_t>(con));
            MirGlobalVarBuilder gb(&m_mirCtx);
            MirGlobalVar *gv = gb.build(MirLinkage::Internal, arrTy,
                                        std::pmr::string(gvName, m_mirCtx.getGlobalAllocator()), nullptr);
            gv->setConstant(true);
            return ob.buildRef(gv, 0);
        }
        default:
            return ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0), 64));
    }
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
                MirOperandBuilder ob(&m_mirCtx);
                MirOperand *idx64 = convertValue(idxVal, idxVal->getMirType(), m_mirCtx.getTypeTable()->i64(), true);
                MirOperand *stride = ob.buildInt(m_mirCtx.getTypeTable()->i64(), FlexInt(elemSize > 0 ? elemSize : 1, 64));
                MirOperand *byteOff = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::IMUL,
                                                 m_mirCtx.getTypeTable()->i64(), idx64, stride);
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
            return emitLoad(m_mirCtx, m_currentBlock, resTy, addr);
        }

        case eok_assign:
        {
            MirOperand *lhsAddr = lowerLvalue(op0);
            MirOperand *rhsVal = lowerExpr(op1);
            if (lhsAddr && rhsVal)
            {
                MirType *lhsTy = m_typeMapper.mapType(op0->type);
                rhsVal = convertValue(rhsVal, rhsVal->getMirType(), lhsTy, isSignedIntType(op0->type));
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
            return emitBinary(m_mirCtx, m_currentBlock,
                              isFloatType(expr->type) ? MirInstructionOpCode::FADD : MirInstructionOpCode::ADD,
                              resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_subtract:
            return emitBinary(m_mirCtx, m_currentBlock,
                              isFloatType(expr->type) ? MirInstructionOpCode::FSUB : MirInstructionOpCode::SUB,
                              resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_multiply:
            return emitBinary(m_mirCtx, m_currentBlock,
                              isFloatType(expr->type) ? MirInstructionOpCode::FMUL
                              : (isSignedIntType(expr->type) ? MirInstructionOpCode::IMUL : MirInstructionOpCode::IMUL),
                              resTy, lowerExpr(op0), lowerExpr(op1));
        case eok_divide:
            return emitBinary(m_mirCtx, m_currentBlock,
                              isFloatType(expr->type) ? MirInstructionOpCode::FDIV
                              : (isSignedIntType(expr->type) ? MirInstructionOpCode::IDIV : MirInstructionOpCode::DIV),
                              resTy, lowerExpr(op0), lowerExpr(op1));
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
                return emitUnary(m_mirCtx, m_currentBlock, MirInstructionOpCode::NEG, resTy, a);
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
            MirOperand *one = ob.buildInt(tt->i1(), FlexInt(static_cast<int64_t>(1), 1));
            MirOperand *inv = emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::XOR, tt->i1(), a, one);
            return convertValue(inv, tt->i1(), resTy, false);
        }

        case eok_eq:
        case eok_ne:
        case eok_lt:
        case eok_gt:
        case eok_le:
        case eok_ge:
        {
            MirOperand *a = lowerExpr(op0);
            MirOperand *b = lowerExpr(op1);
            MirInstructionOpCode cmpOp = MirInstructionOpCode::CMP_EQ;
            if (isFloatType(op0->type) || isFloatType(op1->type))
            {
                cmpOp = MirInstructionOpCode::FCMP;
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
            MirOperand *cmp = emitBinary(m_mirCtx, m_currentBlock, cmpOp, tt->i1(), a, b);
            return convertValue(cmp, tt->i1(), resTy, false);
        }

        case eok_comma:
            lowerExpr(op0);
            return lowerExpr(op1);

        case eok_question:
        {
            MirOperand *cond = toBool(lowerExpr(op0));
            MirBlock *thenBB = createBlock("tern_then");
            MirBlock *elseBB = createBlock("tern_else");
            MirBlock *mergeBB = createBlock("tern_merge");
            MirOperand *slot = (resTy && resTy != tt->_void()) ? emitAlloca(m_mirCtx, m_entryBlock, resTy) : nullptr;

            emitBrCond(m_mirCtx, m_currentBlock, cond, thenBB, elseBB);

            m_currentBlock = thenBB;
            MirOperand *v1 = lowerExpr(op1);
            if (slot && v1)
            {
                emitStore(m_mirCtx, m_currentBlock, slot, v1);
            }
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = elseBB;
            MirOperand *v2 = lowerExpr(op2);
            if (slot && v2)
            {
                emitStore(m_mirCtx, m_currentBlock, slot, v2);
            }
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = mergeBB;
            return slot ? emitLoad(m_mirCtx, m_currentBlock, resTy, slot) : nullptr;
        }

        case eok_call:
        {
            if (op0 && op0->kind == enk_constant && op0->variant.constant.ptr &&
                op0->variant.constant.ptr->kind == ck_address &&
                op0->variant.constant.ptr->variant.address.kind == abk_routine &&
                op0->variant.constant.ptr->variant.address.variant.routine &&
                op0->variant.constant.ptr->variant.address.variant.routine->source_corresp.name)
            {
                std::string calleeName(op0->variant.constant.ptr->variant.address.variant.routine->source_corresp.name);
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
            }
            MirOperand *callee = lowerExpr(op0);
            if (!callee)
            {
                return (resTy && resTy != tt->_void()) ? makeZero(m_mirCtx, resTy) : nullptr;
            }
            std::vector<MirOperand *> ops;
            MirOperand *dst = (resTy && resTy != tt->_void()) ? ob.buildVReg(resTy, "call_res") : nullptr;
            if (dst)
            {
                ops.push_back(dst);
            }
            ops.push_back(callee);
            for (an_expr_node_ptr a = op1; a != nullptr; a = a->next)
            {
                MirOperand *argOp = lowerExpr(a);
                ops.push_back(argOp ? argOp : makeZero(m_mirCtx, tt->i64()));
            }
            MirInstructionBuilder(&m_mirCtx, m_currentBlock, InsertionType::Append)
                    .build(MirInstructionOpCode::CALL, nullptr, ops);
            return dst;
        }

        case eok_land:
        case eok_lor:
        {
            const bool isAnd = (op == eok_land);
            MirOperand *lhs = toBool(lowerExpr(op0));
            MirBlock *rhsBB = createBlock(isAnd ? "land_rhs" : "lor_rhs");
            MirBlock *shortBB = createBlock(isAnd ? "land_false" : "lor_true");
            MirBlock *mergeBB = createBlock("logic_merge");
            MirOperand *slot = emitAlloca(m_mirCtx, m_entryBlock, tt->i1());

            emitBrCond(m_mirCtx, m_currentBlock, lhs, isAnd ? rhsBB : shortBB, isAnd ? shortBB : rhsBB);

            m_currentBlock = shortBB;
            emitStore(m_mirCtx, m_currentBlock, slot,
                      ob.buildInt(tt->i1(), FlexInt(static_cast<int64_t>(isAnd ? 0 : 1), 1)));
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = rhsBB;
            MirOperand *rhs = toBool(lowerExpr(op1));
            emitStore(m_mirCtx, m_currentBlock, slot, rhs);
            emitJmp(m_mirCtx, m_currentBlock, mergeBB);

            m_currentBlock = mergeBB;
            MirOperand *res = emitLoad(m_mirCtx, m_currentBlock, tt->i1(), slot);
            return convertValue(res, tt->i1(), resTy, false);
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
            MirOperand *step = (valTy && valTy->getKind() == MirTypeKind::Pointer)
                                       ? ob.buildInt(tt->i64(), FlexInt(static_cast<int64_t>(8), 64))
                                       : ob.buildInt(valTy, FlexInt(static_cast<int64_t>(1), valTy->getTotalSizeInBits()));
            MirOperand *newVal = emitBinary(m_mirCtx, m_currentBlock,
                                            isInc ? MirInstructionOpCode::ADD : MirInstructionOpCode::SUB,
                                            valTy, oldVal, step);
            emitStore(m_mirCtx, m_currentBlock, addr, newVal);
            return isPre ? newVal : oldVal;
        }

        case eok_add_assign:
        case eok_subtract_assign:
        case eok_multiply_assign:
        case eok_divide_assign:
        case eok_remainder_assign:
        case eok_and_assign:
        case eok_or_assign:
        case eok_xor_assign:
        case eok_shiftl_assign:
        case eok_shiftr_assign:
        {
            MirOperand *addr = lowerLvalue(op0);
            MirType *lhsTy = m_typeMapper.mapType(op0->type);
            MirOperand *lhsVal = emitLoad(m_mirCtx, m_currentBlock, lhsTy, addr);
            MirOperand *rhsVal = lowerExpr(op1);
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
            MirOperand *ptr = lowerExpr(op0);
            MirOperand *idx = convertValue(lowerExpr(op1), lowerExpr(op1)->getMirType(), tt->i64(), true);
            return emitBinary(m_mirCtx, m_currentBlock,
                              op == eok_padd ? MirInstructionOpCode::ADD : MirInstructionOpCode::SUB,
                              resTy, ptr, idx);
        }

        case eok_pdiff:
            return emitBinary(m_mirCtx, m_currentBlock, MirInstructionOpCode::SUB, resTy,
                              lowerExpr(op0), lowerExpr(op1));

        default:
            return nullptr;
    }
}

} // namespace EzCompiler::CFrontend
