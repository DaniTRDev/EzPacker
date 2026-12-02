#include "Legalizer/MirLegalizer.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Descriptors/TargetDesc.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionMetadata.h"
#include "Legalizer/Actions/LegalizeBitcastAction.h"
#include "Legalizer/Actions/LegalizeCallAction.h"
#include "Legalizer/Actions/LegalizeLibcallAction.h"
#include "Legalizer/Actions/LegalizeNarrowScalarAction.h"
#include "Legalizer/Actions/LegalizeReturnAction.h"
#include "Legalizer/Actions/LegalizeWidenScalarAction.h"
#include "Legalizer/InsertionTracker.h"
#include "Legalizer/LegalizerInfo.h"
#include "Libcall/TargetLibcallRegistry.h"
#include "Operand/MirOperand.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include "Type/MirTypeTable.h"

/// Stores the builder context and target descriptor used to query legality and emit rewrites.
MirLegalizer::MirLegalizer(MirBuilderContext *ctx, TargetDesc *targetDesc) : m_ctx(ctx), m_targetDesc(targetDesc) {}

/**
 * Legalizes every block of func, returning false if any block failed to legalize.
 */
bool MirLegalizer::legalizeFunction(MirFunction *func)
{
    if (!func)
        return false;

    bool allSucceeded = true;
    for (MirBlock *block : func->getBlocks())
    {
        if (!legalizeBlock(block))
        {
            allSucceeded = false;
        }
    }
    return allSucceeded;
}

/**
 * Legalizes a block with a worklist: each instruction is queried, rewritten if illegal, and the
 * newly produced instructions are fed back for verification. A step budget detects cycles.
 */
bool MirLegalizer::legalizeBlock(MirBlock *block)
{
    if (!block || !m_ctx)
        return false;

    // 1. Initialize worklist with all instructions in the block in reverse order
    // so popping from the back processes instructions in forward sequence.
    std::pmr::vector<MirInstruction *> worklist(m_ctx->getGlobalAllocator());
    worklist.reserve(block->getInstructions().size());
    for (auto it = block->getInstructions().rbegin(); it != block->getInstructions().rend(); ++it)
    {
        worklist.push_back(*it);
    }

    // 2. Cycle detection budget (proportional to block size)
    const size_t maxSteps = worklist.size() * 32 + 256;
    size_t stepsTaken = 0;

    // Reuse one stack query for the whole block; fillQuery clears only the slots that became
    // unused, avoiding a full zero-fill of all operand arrays on every worklist item.
    LegalityQuery query;
    size_t prevOperandCount = 0;

    while (!worklist.empty())
    {
        if (++stepsTaken > maxSteps)
        {
            m_ctx->getDiagCollector()->error("MirLegalizer",
                                             "Infinite legalization cycle detected in block '{}'",
                                             block->getName());
            return false;
        }

        MirInstruction *inst = worklist.back();
        worklist.pop_back();

        // Skip instructions erased by prior lowering actions
        if (!inst || inst->isErased())
            continue;

        // 3. Formulate Legality Query (into the reused stack query)
        fillQuery(inst, query, prevOperandCount);

        // 4. Query target legality
        LegalityResponse response;
        if (m_targetDesc && m_targetDesc->getLegalizerInfo())
        {
            response = m_targetDesc->getLegalizerInfo()->query(query);
        }

        // Fast path: instruction is already legal
        if (response.isLegal())
            continue;

        if (response.isUnsupported())
        {
            m_ctx->getDiagCollector()->error("MirLegalizer",
                                             "Unsupported instruction '{}' with operand type(s)",
                                             inst->getOpCodeName())
                    << inst->getSourceRef();
            return false;
        }

        // 5. Track insertion of new instructions during transformation
        InsertionTracker tracker(block, inst);
        LegalizeCtx ctx(m_ctx, m_targetDesc, tracker.getIterator());

        LegalizationResult result = executeAction(response, ctx, inst);
        if (result == LegalizationResult::Failed)
        {
            if (m_ctx && m_ctx->getDiagCollector())
            {
                m_ctx->getDiagCollector()->error(
                        "MirLegalizer",
                        "Legalization action {} failed for opcode '{}' (slot {}, op0 typeKind={}, op0 bits={})",
                        static_cast<int>(response.m_action),
                        inst->getOpCodeName(),
                        response.m_slot,
                        query.m_types[0] ? static_cast<int>(query.m_types[0]->getKind()) : -1,
                        query.m_types[0] ? query.m_types[0]->getTotalSizeInBits() : 0)
                        << inst->getSourceRef();
            }
            return false;
        }

        // 6. Push newly synthesized instructions onto worklist in reverse order for recursive verification
        auto produced = tracker.getProducedInstructions();
        for (auto it = produced.rbegin(); it != produced.rend(); ++it)
        {
            worklist.push_back(*it);
        }
    }

    return true;
}

/**
 * Builds a freshly zero-initialized LegalityQuery for an instruction. Kept for callers that want
 * an owned query; the legalization loop uses fillQuery to reuse a single stack query instead.
 */
LegalityQuery MirLegalizer::buildQuery(MirInstruction *inst)
{
    LegalityQuery q;
    size_t prevOperandCount = 0;
    fillQuery(inst, q, prevOperandCount);
    return q;
}

/**
 * Fills a caller-owned LegalityQuery from an instruction's opcode, flags, operand types, compact
 * ids and operand kinds (register/immediate/memory/...), recording the first immediate
 * encountered. Slots that were populated by the previous fill and are no longer needed are
 * cleared, so a reused query never exposes stale values to the query implementations.
 */
void MirLegalizer::fillQuery(MirInstruction *inst, LegalityQuery &q, size_t &prevOperandCount)
{
    if (!inst)
    {
        return;
    }

    const size_t limit = std::min(inst->getOperandCount(), q.m_types.size());

    // Clear the tail that shrank relative to the previous fill; slots beyond it were already zero.
    for (size_t i = limit; i < prevOperandCount; ++i)
    {
        q.m_types[i] = nullptr;
        q.m_compactIds[i] = 0;
        q.m_operandKinds[i] = ExpectedOperandType::None;
    }
    prevOperandCount = limit;

    q.m_opcode = inst->getOpCode();
    q.m_flags = static_cast<uint32_t>(inst->getFlags());
    q.m_operandCount = inst->getOperandCount();
    q.m_immValue = 0;
    q.m_hasImm = false;

    if (limit == 0)
    {
        q.m_compactIds[0] = 1; // Default to _void (compact ID 1) for zero-operand instructions
    }

    for (size_t i = 0; i < limit; ++i)
    {
        // Reset each populated slot before writing it, in case the previous fill used a null
        // operand at this position.
        q.m_types[i] = nullptr;
        q.m_compactIds[i] = 0;
        q.m_operandKinds[i] = ExpectedOperandType::None;

        MirOperand *op = inst->getOperand(i);
        if (op)
        {
            q.m_types[i] = op->getMirType();
            if (op->getMirType())
            {
                if (op->getMirType()->getKind() == MirTypeKind::Pointer)
                {
                    q.m_compactIds[i] = 3; // Standard compact ID for 'ptr'
                }
                else
                {
                    q.m_compactIds[i] = op->getMirType()->getCompactId();
                }
            }

            if (op->isOfType<MirRegister>())
            {
                q.m_operandKinds[i] = ExpectedOperandType::Register;
            }
            else if (op->isOfType<MirInteger>())
            {
                q.m_operandKinds[i] = ExpectedOperandType::Integer;
                if (!q.m_hasImm)
                {
                    q.m_hasImm = true;
                    q.m_immValue = op->get<MirInteger>()->getValue().getI64();
                }
            }
            else if (op->isOfType<MirFloat>())
            {
                q.m_operandKinds[i] = ExpectedOperandType::FloatingPoint;
            }
            else if (op->isOfType<MirMemory>())
            {
                q.m_operandKinds[i] = ExpectedOperandType::Memory;
            }
            else if (op->isOfType<MirReference>())
            {
                q.m_operandKinds[i] = ExpectedOperandType::Reference;
            }
            else if (op->isOfType<MirRuntimeSymbol>())
            {
                q.m_operandKinds[i] = ExpectedOperandType::RuntimeSymbol;
            }
        }
    }
}

/**
 * Dispatches a legality response to the concrete legalization action, resolving the target type
 * for type-changing actions and the symbol/handler for libcalls and custom lowering.
 */
LegalizationResult MirLegalizer::executeAction(const LegalityResponse &response, LegalizeCtx &ctx, MirInstruction *inst)
{
    MirType *targetType = nullptr;
    if (response.m_targetCompactId != 0)
    {
        targetType = m_ctx->getTypeTable()->getTypeByCompactId(response.m_targetCompactId);
    }

    switch (response.m_action)
    {
        case LegalizeActionKind::Legal:
            return LegalizationResult::NotModified;

        case LegalizeActionKind::WidenScalar:
        {
            if (!targetType)
            {
                m_ctx->getDiagCollector()->error("MirLegalizer",
                                                 "Target type not found for WidenScalar on opcode '{}'",
                                                 inst->getOpCodeName())
                        << inst->getSourceRef();
                return LegalizationResult::Failed;
            }
            return LegalizeActions::LegalizeWidenScalar(ctx, response.m_slot, targetType);
        }

        case LegalizeActionKind::NarrowScalar:
        {
            if (!targetType)
            {
                m_ctx->getDiagCollector()->error("MirLegalizer",
                                                 "Target type not found for NarrowScalar on opcode '{}'",
                                                 inst->getOpCodeName())
                        << inst->getSourceRef();
                return LegalizationResult::Failed;
            }
            return LegalizeActions::LegalizeNarrowScalar(ctx, response.m_slot, targetType);
        }

        case LegalizeActionKind::Bitcast:
        {
            if (!targetType)
            {
                m_ctx->getDiagCollector()->error("MirLegalizer",
                                                 "Target type not found for Bitcast on opcode '{}'",
                                                 inst->getOpCodeName())
                        << inst->getSourceRef();
                return LegalizationResult::Failed;
            }
            return LegalizeActions::LegalizeBitcast(ctx, response.m_slot, targetType);
        }

        case LegalizeActionKind::Libcall:
        {
            if (m_targetDesc && m_targetDesc->getLegalizerInfo())
            {
                if (auto kindOpt = m_targetDesc->getLegalizerInfo()->getLibcallKind(response.m_handlerOrStringId))
                {
                    return LegalizeActions::LegalizeLibcall(ctx, *kindOpt);
                }
            }

            std::string_view sym;
            if (m_targetDesc && m_targetDesc->getLegalizerInfo())
            {
                sym = m_targetDesc->getLegalizerInfo()->getLibcallSymbol(response.m_handlerOrStringId);
            }
            if (sym.empty() && m_targetDesc)
            {
                sym = m_targetDesc->getLibcallStr(static_cast<uint8_t>(response.m_handlerOrStringId));
            }
            if (!sym.empty())
            {
                if (m_targetDesc && m_targetDesc->getLibcallRegistry())
                {
                    if (auto kind = m_targetDesc->getLibcallRegistry()->findKindByName(sym))
                    {
                        return LegalizeActions::LegalizeLibcall(ctx, *kind);
                    }
                }
                return LegalizeActions::LegalizeLibcall(ctx, sym);
            }

            m_ctx->getDiagCollector()->error("MirLegalizer",
                                             "Invalid libcall symbol for opcode '{}'",
                                             inst->getOpCodeName())
                    << inst->getSourceRef();
            return LegalizationResult::Failed;
        }

        case LegalizeActionKind::Lower:
        case LegalizeActionKind::Custom:
        {
            if (m_targetDesc && m_targetDesc->getLegalizerInfo())
            {
                return m_targetDesc->getLegalizerInfo()->executeCustom(ctx, response.m_handlerOrStringId);
            }
            return LegalizationResult::Failed;
        }

        case LegalizeActionKind::Unsupported:
        default:
            m_ctx->getDiagCollector()->error("MirLegalizer",
                                             "Unsupported action for opcode '{}'",
                                             inst->getOpCodeName())
                    << inst->getSourceRef();
            return LegalizationResult::Failed;
    }
}