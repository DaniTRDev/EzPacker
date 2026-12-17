#include "MirPasses/Passes/MirInlinerPass.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionStackFrame.h"
#include "GlobalVar/MirGlobalVar.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

struct FunctionStats
{
    size_t instCount{ 0 };
    size_t callSiteCount{ 0 };
    bool addressTaken{ false };
    bool hasDynamicAlloca{ false };
    bool hasTargetOrPhysReg{ false };
    std::vector<MirFunction *> directCallees;
};

bool isVoidReturnType(const MirType *retTy)
{
    return !retTy || retTy->getKind() == MirTypeKind::Void;
}

bool parseCallInstruction(MirInstruction *inst,
                          MirBuilderContext *ctx,
                          MirRegister *&outDstReg,
                          MirFunction *&outCallee,
                          std::vector<MirOperand *> &outArgs)
{
    outDstReg = nullptr;
    outCallee = nullptr;
    outArgs.clear();
    if (!inst || inst->isErased() || inst->getOpCode() != MirInstructionOpCode::CALL)
        return false;

    const size_t nOps = inst->getOperandCount();
    if (nOps == 0)
        return false;

    size_t targetIdx = 0;
    MirOperand *op0 = inst->getOperand(0);
    if (op0 && op0->isOfType<MirRegister>())
    {
        outDstReg = op0->get<MirRegister>();
        targetIdx = 1;
    }

    if (targetIdx >= nOps)
        return false;

    MirOperand *targetOp = inst->getOperand(targetIdx);
    if (!targetOp || !targetOp->isOfType<MirReference>())
        return false;

    const MirReference *ref = targetOp->get<MirReference>();
    if (!ref || !ref->isFunction())
        return false;

    outCallee = ctx->getFuncById(ref->getRefId());
    if (!outCallee)
        return false;

    for (size_t i = targetIdx + 1; i < nOps; ++i)
    {
        outArgs.push_back(inst->getOperand(i));
    }
    return true;
}

MirOperand *remapOperand(MirOperand *op,
                         MirOperandBuilder &ob,
                         MirBuilderContext *ctx,
                         const std::unordered_map<MirId, MirRegister *> &vregMap,
                         const std::unordered_map<MirId, MirBlock *> &blockMap,
                         const std::unordered_map<MirId, StackFrameObject *> &stackObjMap)
{
    if (!op)
        return nullptr;

    if (op->isOfType<MirRegister>())
    {
        MirRegister *reg = op->get<MirRegister>();
        if (reg && reg->isVirtual())
        {
            if (auto it = vregMap.find(reg->getRegId()); it != vregMap.end())
            {
                return it->second;
            }
        }
        return op;
    }

    if (op->isOfType<MirReference>())
    {
        const MirReference *ref = op->get<MirReference>();
        if (!ref)
            return op;
        if (ref->isBlock())
        {
            if (auto it = blockMap.find(ref->getRefId()); it != blockMap.end())
            {
                return ob.buildRef(it->second, op->getSourceRef());
            }
        }
        else if (ref->isStackFrameObject())
        {
            if (auto it = stackObjMap.find(ref->getRefId()); it != stackObjMap.end())
            {
                return ob.buildRef(it->second, op->getSourceRef());
            }
        }
        return op;
    }

    if (op->isOfType<MirMemory>())
    {
        const MirMemory *mem = op->get<MirMemory>();
        if (!mem)
            return op;
        MirRegister *base = mem->getBase();
        MirRegister *index = mem->getIndex();
        MirRegister *newBase = base;
        MirRegister *newIndex = index;
        if (base && base->isVirtual())
        {
            if (auto it = vregMap.find(base->getRegId()); it != vregMap.end())
                newBase = it->second;
        }
        if (index && index->isVirtual())
        {
            if (auto it = vregMap.find(index->getRegId()); it != vregMap.end())
                newIndex = it->second;
        }
        if (newBase == base && newIndex == index)
            return op;
        return ob.buildMem(op->getMirType(),
                           newBase,
                           mem->getDisplacement(),
                           newIndex,
                           mem->getScale(),
                           op->getSourceRef());
    }

    (void)ctx;
    return op;
}

bool inlineCallSite(MirBuilderContext *ctx,
                    MirFunction *caller,
                    MirBlock *callBlock,
                    MirInstruction *callInst,
                    MirRegister *dstReg,
                    MirFunction *callee,
                    const std::vector<MirOperand *> &actualArgs)
{
    MirBlock *calleeEntry = callee->getEntryPoint();
    if (!calleeEntry)
        return false;

    MirBlockBuilder bb(ctx, caller);
    MirOperandBuilder ob(ctx);

    // 1. Split callBlock after callInst into contBlock.
    std::vector<MirInstruction *> trailingInsts;
    bool seenCall = false;
    for (MirInstruction *inst : callBlock->getInstructions())
    {
        if (!inst || inst->isErased())
            continue;
        if (inst == callInst)
        {
            seenCall = true;
            continue;
        }
        if (seenCall)
        {
            trailingInsts.push_back(inst);
        }
    }

    MirBlock *contBlock = bb.build(callInst->getSourceRef(), "inline.cont");
    if (!contBlock)
        return false;

    MirInstructionBuilder contIb(ctx, contBlock, InsertionType::Append);
    for (MirInstruction *tInst : trailingInsts)
    {
        std::vector<MirOperand *> ops;
        ops.reserve(tInst->getOperandCount());
        for (size_t i = 0; i < tInst->getOperandCount(); ++i)
        {
            ops.push_back(tInst->getOperand(i));
        }
        contIb.build(tInst->getOpCode(), tInst->getSourceRef(), ops);
        tInst->eraseFromOwner();
    }

    // Update any PHI nodes in other blocks of caller that reference callBlock -> contBlock.
    for (MirBlock *blk : caller->getBlocks())
    {
        if (!blk || blk == callBlock || blk == contBlock)
            continue;
        std::vector<MirInstruction *> phisToRewrite;
        for (MirInstruction *inst : blk->getInstructions())
        {
            if (!inst || inst->isErased() || inst->getOpCode() != MirInstructionOpCode::PHI)
                continue;
            const size_t nOps = inst->getOperandCount();
            bool needsRewrite = false;
            for (size_t i = 2; i < nOps; i += 2)
            {
                MirOperand *predOp = inst->getOperand(i);
                if (predOp && predOp->isOfType<MirReference>())
                {
                    const MirReference *ref = predOp->get<MirReference>();
                    if (ref && ref->isBlock() && ref->getRefId() == callBlock->getId())
                    {
                        needsRewrite = true;
                        break;
                    }
                }
            }
            if (needsRewrite)
                phisToRewrite.push_back(inst);
        }
        for (MirInstruction *phi : phisToRewrite)
        {
            std::vector<MirOperand *> newOps;
            newOps.reserve(phi->getOperandCount());
            for (size_t i = 0; i < phi->getOperandCount(); ++i)
            {
                MirOperand *op = phi->getOperand(i);
                if (i >= 2 && (i % 2) == 0 && op && op->isOfType<MirReference>())
                {
                    const MirReference *ref = op->get<MirReference>();
                    if (ref && ref->isBlock() && ref->getRefId() == callBlock->getId())
                    {
                        op = ob.buildRef(contBlock, op->getSourceRef());
                    }
                }
                newOps.push_back(op);
            }
            MirInstructionBuilder phiIb(ctx, phi, InsertionType::InsertBefore);
            phiIb.build(MirInstructionOpCode::PHI, phi->getSourceRef(), newOps);
            phi->eraseFromOwner();
        }
    }

    // 2. Clone callee's stack frame objects into caller's stack frame.
    std::unordered_map<MirId, StackFrameObject *> stackObjMap;
    if (MirFunctionStackFrame *calleeFrame = callee->getStackFrame())
    {
        MirFunctionStackFrame *callerFrame = caller->getStackFrame();
        if (!callerFrame)
            return false;
        for (const StackFrameObject *obj : calleeFrame->getObjects())
        {
            if (!obj)
                continue;
            StackFrameObject *newObj = callerFrame->createStaticStackObj(obj->m_type);
            if (!newObj)
                return false;
            stackObjMap[static_cast<MirId>(obj->m_id)] = newObj;
        }
    }

    // 3. Bind formal parameters to fresh vregs in caller and emit MOVs at end of callBlock.
    std::unordered_map<MirId, MirRegister *> vregMap;
    MirInstructionBuilder callIb(ctx, callBlock, InsertionType::Append);
    size_t argIdx = 0;
    for (MirRegister *paramReg : callee->getParameters())
    {
        if (!paramReg || argIdx >= actualArgs.size())
            return false;
        MirRegister *mappedParam = ob.buildVReg(paramReg->getMirType(), "inl.arg");
        if (!mappedParam)
            return false;
        vregMap[paramReg->getRegId()] = mappedParam;
        callIb.MOV(callInst->getSourceRef(), mappedParam, actualArgs[argIdx]);
        ++argIdx;
    }

    // 4. Create cloned blocks in caller for every block in callee, and pre-allocate vregs.
    std::unordered_map<MirId, MirBlock *> blockMap;
    for (MirBlock *cBlk : callee->getBlocks())
    {
        if (!cBlk)
            continue;
        MirBlock *newBlk = bb.build(cBlk->getSourceRef(), "inl");
        if (!newBlk)
            return false;
        blockMap[cBlk->getId()] = newBlk;

        for (MirInstruction *inst : cBlk->getInstructions())
        {
            if (!inst || inst->isErased())
                continue;
            for (size_t i = 0; i < inst->getOperandCount(); ++i)
            {
                MirOperand *op = inst->getOperand(i);
                if (op && op->isOfType<MirRegister>())
                {
                    MirRegister *reg = op->get<MirRegister>();
                    if (reg && reg->isVirtual() && vregMap.find(reg->getRegId()) == vregMap.end())
                    {
                        vregMap[reg->getRegId()] = ob.buildVReg(reg->getMirType(), "inl");
                    }
                }
                else if (op && op->isOfType<MirMemory>())
                {
                    const MirMemory *mem = op->get<MirMemory>();
                    if (mem)
                    {
                        if (MirRegister *b = mem->getBase();
                            b && b->isVirtual() && vregMap.find(b->getRegId()) == vregMap.end())
                        {
                            vregMap[b->getRegId()] = ob.buildVReg(b->getMirType(), "inl");
                        }
                        if (MirRegister *idx = mem->getIndex();
                            idx && idx->isVirtual() && vregMap.find(idx->getRegId()) == vregMap.end())
                        {
                            vregMap[idx->getRegId()] = ob.buildVReg(idx->getMirType(), "inl");
                        }
                    }
                }
            }
        }
    }

    // 5. Clone and remap instructions into the new blocks, lowering RET -> MOV + JMP contBlock.
    for (MirBlock *cBlk : callee->getBlocks())
    {
        if (!cBlk)
            continue;
        MirBlock *newBlk = blockMap[cBlk->getId()];
        MirInstructionBuilder blkIb(ctx, newBlk, InsertionType::Append);

        for (MirInstruction *inst : cBlk->getInstructions())
        {
            if (!inst || inst->isErased())
                continue;

            if (inst->getOpCode() == MirInstructionOpCode::RET)
            {
                if (dstReg && inst->getOperandCount() >= 1 && inst->getOperand(0))
                {
                    MirOperand *retVal =
                            remapOperand(inst->getOperand(0), ob, ctx, vregMap, blockMap, stackObjMap);
                    blkIb.MOV(inst->getSourceRef(), dstReg, retVal);
                }
                blkIb.JMP(inst->getSourceRef(), ob.buildRef(contBlock, inst->getSourceRef()));
                continue;
            }

            std::vector<MirOperand *> newOps;
            newOps.reserve(inst->getOperandCount());
            for (size_t i = 0; i < inst->getOperandCount(); ++i)
            {
                newOps.push_back(remapOperand(inst->getOperand(i), ob, ctx, vregMap, blockMap, stackObjMap));
            }
            if (inst->getOpCode() == MirInstructionOpCode::ALLOC && newOps.size() == 1)
            {
                if (MirBlock *callerEntry = caller->getEntryPoint())
                {
                    if (!callerEntry->getInstructions().empty())
                    {
                        MirInstructionBuilder entryIb(ctx, callerEntry, InsertionType::InsertBefore,
                                                      callerEntry->getInstructions().begin());
                        entryIb.build(MirInstructionOpCode::ALLOC, inst->getSourceRef(), newOps);
                    }
                    else
                    {
                        MirInstructionBuilder entryIb(ctx, callerEntry, InsertionType::Append);
                        entryIb.build(MirInstructionOpCode::ALLOC, inst->getSourceRef(), newOps);
                    }
                    continue;
                }
            }
            blkIb.build(inst->getOpCode(), inst->getSourceRef(), newOps);
        }
    }

    // 6. Erase original CALL and jump from callBlock into cloned callee entry.
    MirBlock *clonedEntry = blockMap[calleeEntry->getId()];
    callIb.JMP(callInst->getSourceRef(), ob.buildRef(clonedEntry, callInst->getSourceRef()));
    callInst->eraseFromOwner();
    return true;
}

} // namespace

MirInlinerPass::MirInlinerPass(MirBuilderContext *ctx, MirInlinerConfig config)
    : m_ctx(ctx), m_config(config)
{
}

const char *MirInlinerPass::getName() const { return "MirInlinerPass"; }

MirPassIterationPlace MirInlinerPass::getIterationPlace() const { return MirPassIterationPlace::Module; }

void MirInlinerPass::printResult()
{
    if (m_ctx && m_ctx->getDiagCollector())
    {
        m_ctx->getDiagCollector()->trace(getName(), "Inliner: inlined {} call sites", m_inlinedCount);
    }
}

void MirInlinerPass::reset() { m_inlinedCount = 0; }

MirPassResult MirInlinerPass::runOnModule(MirBuilderContext *ctx, MirPassManager * /*passManager*/)
{
    MirBuilderContext *activeCtx = ctx ? ctx : m_ctx;
    if (!activeCtx)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // 1. Collect all defined functions and compute call-graph statistics.
    std::vector<MirFunction *> definedFuncs;
    std::unordered_map<MirFunction *, FunctionStats> statsMap;
    for (MirFunction *func : activeCtx->getFunctions())
    {
        if (func && func->isDefinition())
        {
            definedFuncs.push_back(func);
            statsMap[func] = FunctionStats{};
        }
    }

    if (definedFuncs.size() < 2)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    std::unordered_set<std::string> referencedGlobalSymbols;
    for (MirGlobalVar *gvar : activeCtx->getGlobalVars())
    {
        if (!gvar)
            continue;
        for (const MirGlobalRelocation &reloc : gvar->getRelocations())
        {
            if (!reloc.m_symbolName.empty())
            {
                referencedGlobalSymbols.insert(reloc.m_symbolName);
            }
        }
        if (MirOperand *init = gvar->getInitializer(); init && init->isOfType<MirReference>())
        {
            const MirReference *ref = init->get<MirReference>();
            if (ref && ref->isFunction())
            {
                if (MirFunction *refFunc = activeCtx->getFuncById(ref->getRefId()))
                {
                    if (auto it = statsMap.find(refFunc); it != statsMap.end())
                    {
                        it->second.addressTaken = true;
                    }
                }
            }
        }
    }
    for (MirFunction *func : definedFuncs)
    {
        if (referencedGlobalSymbols.count(std::string(func->getName())) > 0)
        {
            statsMap[func].addressTaken = true;
        }
    }

    for (MirFunction *func : definedFuncs)
    {
        FunctionStats &fStats = statsMap[func];
        if (func->getAnalysisData() && func->getAnalysisData()->m_hasDynamicAllocs)
        {
            fStats.hasDynamicAlloca = true;
        }
        for (MirBlock *blk : func->getBlocks())
        {
            if (!blk)
                continue;
            for (MirInstruction *inst : blk->getInstructions())
            {
                if (!inst || inst->isErased())
                    continue;
                ++fStats.instCount;

                if (inst->getOpCode() == MirInstructionOpCode::ALLOC && inst->getOperandCount() != 1)
                {
                    fStats.hasDynamicAlloca = true;
                }
                if (inst->isSelected() || inst->getOpCode() == MirInstructionOpCode::TARGET_INST ||
                    inst->getTargetDesc() != nullptr)
                {
                    fStats.hasTargetOrPhysReg = true;
                }
                for (size_t i = 0; i < inst->getOperandCount(); ++i)
                {
                    if (const MirOperand *op = inst->getOperand(i))
                    {
                        if (op->getType() == MirOperandType::Register)
                        {
                            if (const auto *r = op->get<MirRegister>(); r && !r->isVirtual())
                            {
                                fStats.hasTargetOrPhysReg = true;
                            }
                        }
                    }
                }

                MirRegister *dstReg = nullptr;
                MirFunction *callee = nullptr;
                std::vector<MirOperand *> args;
                const bool isDirectCall = parseCallInstruction(inst, activeCtx, dstReg, callee, args);
                if (isDirectCall && callee)
                {
                    fStats.directCallees.push_back(callee);
                    if (auto it = statsMap.find(callee); it != statsMap.end())
                    {
                        ++it->second.callSiteCount;
                    }
                }

                // Check for address-taken function references outside direct CALL target.
                const size_t nOps = inst->getOperandCount();
                for (size_t i = 0; i < nOps; ++i)
                {
                    if (isDirectCall && ((dstReg && i == 1) || (!dstReg && i == 0)))
                        continue;
                    MirOperand *op = inst->getOperand(i);
                    if (op && op->isOfType<MirReference>())
                    {
                        const MirReference *ref = op->get<MirReference>();
                        if (ref && ref->isFunction())
                        {
                            if (MirFunction *refFunc = activeCtx->getFuncById(ref->getRefId()))
                            {
                                if (auto it = statsMap.find(refFunc); it != statsMap.end())
                                {
                                    it->second.addressTaken = true;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. Compute bottom-up post-order over the call graph so leaf callees are inlined first.
    std::vector<MirFunction *> postOrder;
    postOrder.reserve(definedFuncs.size());
    std::unordered_set<MirFunction *> visited;
    std::unordered_set<MirFunction *> visiting;

    auto dfs = [&](auto &self, MirFunction *f) -> void
    {
        if (visited.count(f) > 0 || visiting.count(f) > 0)
            return;
        visiting.insert(f);
        for (MirFunction *callee : statsMap[f].directCallees)
        {
            if (statsMap.count(callee) > 0)
            {
                self(self, callee);
            }
        }
        visiting.erase(f);
        visited.insert(f);
        postOrder.push_back(f);
    };

    for (MirFunction *f : definedFuncs)
    {
        dfs(dfs, f);
    }

    // 3. Inline eligible call sites in each caller.
    bool anyModified = false;
    for (MirFunction *caller : postOrder)
    {
        MirBuilderContext::setActiveFunction(caller);
        size_t &callerInsts = statsMap[caller].instCount;

        for (size_t depth = 0; depth < m_config.m_maxInlineDepth; ++depth)
        {
            bool roundInlined = false;

            // Snapshot blocks because inlineCallSite appends new blocks to caller.
            std::vector<MirBlock *> blocks;
            for (MirBlock *b : caller->getBlocks())
            {
                if (b)
                    blocks.push_back(b);
            }

            for (MirBlock *blk : blocks)
            {
                // Find first eligible CALL in blk (after splitting, remaining instructions move to contBlock).
                MirInstruction *targetCall = nullptr;
                MirRegister *targetDst = nullptr;
                MirFunction *targetCallee = nullptr;
                std::vector<MirOperand *> targetArgs;

                for (MirInstruction *inst : blk->getInstructions())
                {
                    if (!inst || inst->isErased() || inst->getOpCode() != MirInstructionOpCode::CALL)
                        continue;

                    MirRegister *dstReg = nullptr;
                    MirFunction *callee = nullptr;
                    std::vector<MirOperand *> args;
                    if (!parseCallInstruction(inst, activeCtx, dstReg, callee, args))
                        continue;

                    if (!callee || callee == caller || !callee->isDefinition())
                        continue;
                    if (callee->getLinkage() == MirLinkage::Weak)
                        continue;
                    if (callee->getAnalysisData() && callee->getAnalysisData()->m_isVariadic)
                        continue;

                    const auto itCallee = statsMap.find(callee);
                    if (itCallee == statsMap.end())
                        continue;
                    const FunctionStats &cStats = itCallee->second;
                    if (cStats.hasDynamicAlloca || cStats.hasTargetOrPhysReg)
                        continue;

                    if (args.size() != callee->getParamCount())
                        continue;
                    const bool hasRetVal = !isVoidReturnType(callee->getReturnType());
                    if ((dstReg != nullptr) != hasRetVal)
                        continue;

                    const bool isSingleCallInternal =
                            (callee->getLinkage() == MirLinkage::Internal && cStats.callSiteCount == 1 &&
                             !cStats.addressTaken);
                    const size_t threshold =
                            isSingleCallInternal ? m_config.m_singleCallInternalMaxInsts : m_config.m_maxCalleeInsts;
                    if (cStats.instCount > threshold)
                        continue;
                    if (callerInsts + cStats.instCount > m_config.m_maxCallerInsts)
                        continue;

                    targetCall = inst;
                    targetDst = dstReg;
                    targetCallee = callee;
                    targetArgs = std::move(args);
                    break;
                }

                if (targetCall && targetCallee)
                {
                    if (inlineCallSite(activeCtx, caller, blk, targetCall, targetDst, targetCallee, targetArgs))
                    {
                        callerInsts += statsMap[targetCallee].instCount;
                        ++m_inlinedCount;
                        anyModified = true;
                        roundInlined = true;
                    }
                }
            }

            if (!roundInlined)
                break;
        }
    }

    // 4. Transitive dead internal function elimination (runs even if no calls were inlined).
    {
        std::unordered_map<MirFunction *, std::vector<MirFunction *>> fnRefs;
        for (MirFunction *func : activeCtx->getFunctions())
        {
            if (!func || !func->isDefinition())
                continue;
            auto &outList = fnRefs[func];
            for (MirBlock *blk : func->getBlocks())
            {
                if (!blk)
                    continue;
                for (MirInstruction *inst : blk->getInstructions())
                {
                    if (!inst || inst->isErased())
                        continue;
                    const size_t nOps = inst->getOperandCount();
                    for (size_t i = 0; i < nOps; ++i)
                    {
                        MirOperand *op = inst->getOperand(i);
                        if (op && op->isOfType<MirReference>())
                        {
                            const MirReference *ref = op->get<MirReference>();
                            if (ref && ref->isFunction())
                            {
                                if (MirFunction *target = activeCtx->getFuncById(ref->getRefId()))
                                {
                                    outList.push_back(target);
                                }
                            }
                        }
                    }
                }
            }
        }

        std::unordered_set<MirFunction *> liveFuncs;
        std::vector<MirFunction *> worklist;
        auto markLive = [&](MirFunction *f)
        {
            if (f && f->isDefinition() && liveFuncs.insert(f).second)
            {
                worklist.push_back(f);
            }
        };

        for (MirFunction *func : activeCtx->getFunctions())
        {
            if (!func || !func->isDefinition())
                continue;
            if (func->getLinkage() != MirLinkage::Internal ||
                func->getName() == "main" ||
                referencedGlobalSymbols.count(std::string(func->getName())) > 0)
            {
                markLive(func);
            }
        }

        for (MirGlobalVar *gvar : activeCtx->getGlobalVars())
        {
            if (!gvar)
                continue;
            if (MirOperand *init = gvar->getInitializer(); init && init->isOfType<MirReference>())
            {
                const MirReference *ref = init->get<MirReference>();
                if (ref && ref->isFunction())
                {
                    markLive(activeCtx->getFuncById(ref->getRefId()));
                }
            }
        }

        while (!worklist.empty())
        {
            MirFunction *cur = worklist.back();
            worklist.pop_back();
            auto it = fnRefs.find(cur);
            if (it != fnRefs.end())
            {
                for (MirFunction *callee : it->second)
                {
                    markLive(callee);
                }
            }
        }

        std::vector<MirFunction *> deadInternalFuncs;
        for (MirFunction *func : activeCtx->getFunctions())
        {
            if (func && func->isDefinition() && func->getLinkage() == MirLinkage::Internal &&
                liveFuncs.find(func) == liveFuncs.end())
            {
                deadInternalFuncs.push_back(func);
            }
        }
        for (MirFunction *deadFn : deadInternalFuncs)
        {
            activeCtx->getFunctions().remove(deadFn);
            anyModified = true;
        }
    }

    MirBuilderContext::setActiveFunction(nullptr);
    return { .m_modifiedMir = anyModified, .m_executed = true, .m_succeeded = true };
}
