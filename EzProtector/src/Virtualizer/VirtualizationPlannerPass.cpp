#include "Virtualizer/VirtualizationPlannerPass.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "GlobalVar/MirGlobalVar.h"
#include "GlobalVar/MirGlobalVarBuilder.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirTypeTable.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Virtualizer/VmBytecodeEngine.h"
#include "Virtualizer/VmOpcodeTable.h"
#include <array>
#include <sstream>

namespace EzProtector
{

namespace
{

MirGlobalVar *createByteArrayGlobal(MirBuilderContext &mir,
                                    const std::string &name,
                                    const std::vector<uint8_t> &bytes)
{
    MirTypeTable *tt = mir.getTypeTable();
    MirType *i8Ty = tt->i8();
    MirType *arrTy = tt->getArray(i8Ty, bytes.size());
    MirGlobalVarBuilder gvBuilder(&mir);
    MirGlobalVar *gv = gvBuilder.build(MirLinkage::External, arrTy, std::pmr::string(name), nullptr);
    gv->setConstant(true);
    gv->setRawBytes(bytes);
    return gv;
}

MirFunction *getOrDeclareVmInvoke(MirBuilderContext &mir)
{
    for (MirFunction *fn : mir.getFunctions())
    {
        if (fn && fn->getName() == "__ezprot_vm_invoke")
        {
            return fn;
        }
    }
    MirTypeTable *tt = mir.getTypeTable();
    MirFunctionBuilder fnBuilder(&mir);
    MirFunction *decl = fnBuilder.build(tt->i64(), {}, "__ezprot_vm_invoke", MirLinkage::External, nullptr, nullptr);
    MirBlockBuilder blkBuilder(&mir, decl);
    std::vector<MirBlock *> oldBlocks;
    for (MirBlock *b : decl->getBlocks())
    {
        oldBlocks.push_back(b);
    }
    for (MirBlock *b : oldBlocks)
    {
        blkBuilder.erase(b);
    }
    return decl;
}

bool isEligibleForReplacement(const MirFunction &fn, const VmBytecodeModule &mod)
{
    const std::string_view name = fn.getName();
    if (name == "main" || name.starts_with("__ezprot_") || name.starts_with("ezprot_") || !mod.symbolTable.empty())
    {
        return false;
    }
    if (fn.getParameters().size() > 8 || mod.encryptedBytecode.empty())
    {
        return false;
    }
    MirType *retTy = fn.getReturnType();
    if (retTy && retTy->getKind() != MirTypeKind::Void && retTy->getKind() != MirTypeKind::Integer)
    {
        return false;
    }
    for (MirRegister *p : fn.getParameters())
    {
        if (!p || !p->getMirType() || p->getMirType()->getKind() != MirTypeKind::Integer)
        {
            return false;
        }
    }
    return true;
}

void replaceWithVmDispatch(MirBuilderContext &mir,
                           MirFunction &fn,
                           const VmBytecodeModule &mod,
                           const VmOpcodeTable &opcodeTable)
{
    MirTypeTable *tt = mir.getTypeTable();
    MirType *i8Ty = tt->i8();
    MirType *i32Ty = tt->i32();
    MirType *i64Ty = tt->i64();
    MirType *i8PtrTy = tt->getPtr(i8Ty);
    MirType *i64PtrTy = tt->getPtr(i64Ty);

    std::vector<uint8_t> decodeBytes(256, 0xFFU);
    for (size_t b = 0; b < 256; ++b)
    {
        if (auto op = opcodeTable.decode(static_cast<uint8_t>(b)))
        {
            decodeBytes[b] = static_cast<uint8_t>(*op);
        }
    }

    const std::string suffix = std::string(fn.getName()) + "_" + std::to_string(fn.getId());
    MirGlobalVar *bcGv = createByteArrayGlobal(mir, "__ezprot_vm_bc_" + suffix, mod.encryptedBytecode);
    MirGlobalVar *dtGv = createByteArrayGlobal(mir, "__ezprot_vm_dt_" + suffix, decodeBytes);
    MirFunction *vmInvokeFn = getOrDeclareVmInvoke(mir);

    MirBlockBuilder blkBuilder(&mir, &fn);
    MirBlock *entry = fn.getBlocks().empty() ? nullptr : fn.getBlocks().front();
    std::vector<MirBlock *> oldBlocks;
    for (MirBlock *blk : fn.getBlocks())
    {
        if (blk != entry)
        {
            oldBlocks.push_back(blk);
        }
    }
    for (MirBlock *blk : oldBlocks)
    {
        blkBuilder.erase(blk);
    }
    if (!entry)
    {
        entry = blkBuilder.build(fn.getSourceRef(), "vm_entry");
    }
    else
    {
        MirInstructionBuilder clearBuilder(&mir, entry, InsertionType::Append);
        std::vector<MirInstruction *> oldInsts;
        for (MirInstruction *inst : entry->getInstructions())
        {
            oldInsts.push_back(inst);
        }
        for (MirInstruction *inst : oldInsts)
        {
            clearBuilder.erase(inst);
        }
    }

    MirOperandBuilder opBuilder(&mir);
    MirInstructionBuilder builder(&mir, entry, InsertionType::Append);
    SourceReference *srcRef = fn.getSourceRef();

    const size_t paramCount = fn.getParameters().size();
    MirOperand *argsPtrOp = opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 0 }, 64));
    if (paramCount > 0)
    {
        MirType *arrTy = tt->getArray(i64Ty, paramCount);
        MirRegister *argsBuf = opBuilder.buildVReg(tt->getPtr(arrTy), "vm_args", srcRef);
        builder.build(MirInstructionOpCode::ALLOC, srcRef, { argsBuf });
        size_t i = 0;
        for (MirRegister *p : fn.getParameters())
        {
            MirRegister *p64 = p;
            if (p->getMirType()->getTotalSizeInBits() < 64)
            {
                p64 = opBuilder.buildVReg(i64Ty, "vm_arg64", srcRef);
                builder.build(MirInstructionOpCode::ZEXT, srcRef, { p64, p });
            }
            MirRegister *slotPtr = argsBuf;
            if (i > 0)
            {
                slotPtr = opBuilder.buildVReg(i64PtrTy, "vm_arg_ptr", srcRef);
                builder.build(MirInstructionOpCode::ADD,
                              srcRef,
                              { slotPtr, argsBuf, opBuilder.buildInt(i64Ty, FlexInt(static_cast<uint64_t>(i * 8), 64)) });
            }
            builder.build(MirInstructionOpCode::STORE, srcRef, { slotPtr, p64 });
            ++i;
        }
        argsPtrOp = argsBuf;
    }

    MirRegister *bcPtr = opBuilder.buildVReg(i8PtrTy, "vm_bc", srcRef);
    builder.build(MirInstructionOpCode::MOV_ADDR, srcRef, { bcPtr, opBuilder.buildRef(bcGv, 0, srcRef) });

    MirRegister *dtPtr = opBuilder.buildVReg(i8PtrTy, "vm_dt", srcRef);
    builder.build(MirInstructionOpCode::MOV_ADDR, srcRef, { dtPtr, opBuilder.buildRef(dtGv, 0, srcRef) });

    MirRegister *res64 = opBuilder.buildVReg(i64Ty, "vm_res", srcRef);
    builder.build(MirInstructionOpCode::CALL,
                  srcRef,
                  { res64,
                    opBuilder.buildRef(vmInvokeFn, srcRef),
                    bcPtr,
                    opBuilder.buildInt(i64Ty, FlexInt(static_cast<uint64_t>(mod.encryptedBytecode.size()), 64)),
                    opBuilder.buildInt(i64Ty, FlexInt(mod.rollingKeySeed, 64)),
                    opBuilder.buildInt(i32Ty, FlexInt(static_cast<uint64_t>(mod.bytecodeCrc32c), 32)),
                    opBuilder.buildInt(i32Ty, FlexInt(static_cast<uint64_t>(mod.paramCount), 32)),
                    opBuilder.buildInt(i32Ty, FlexInt(static_cast<uint64_t>(mod.localSlotCount), 32)),
                    dtPtr,
                    argsPtrOp,
                    opBuilder.buildInt(i64Ty, FlexInt(static_cast<uint64_t>(paramCount), 64)) });

    MirType *retTy = fn.getReturnType();
    if (!retTy || retTy->getKind() == MirTypeKind::Void)
    {
        builder.build(MirInstructionOpCode::RET, srcRef, {});
    }
    else if (retTy->getTotalSizeInBits() < 64)
    {
        MirRegister *retVal = opBuilder.buildVReg(retTy, "vm_ret", srcRef);
        builder.build(MirInstructionOpCode::TRUNC, srcRef, { retVal, res64 });
        builder.build(MirInstructionOpCode::RET, srcRef, { retVal });
    }
    else
    {
        builder.build(MirInstructionOpCode::RET, srcRef, { res64 });
    }
}

} // namespace

ProtectionPassResult VirtualizationPlannerPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &policy = ctx.getPolicy();
    const auto &vcfg = policy.virtualization;
    auto subRng = ctx.getRng().deriveSubRng(getId());
    const VmOpcodeTable opcodeTable = VmOpcodeTable::generate(subRng, vcfg.randomizeOpcodes);
    ctx.setVmOpcodeTable(opcodeTable);

    size_t planned = 0;
    size_t compiled = 0;
    size_t totalMba = 0;
    size_t totalConst = 0;
    size_t totalOpaque = 0;

    for (auto it = mir.getFunctions().begin(); it != mir.getFunctions().end(); ++it)
    {
        if (planned >= vcfg.maxVirtualizedFunctions)
        {
            break;
        }
        MirFunction *fn = *it;
        if (!fn || fn->isDeclaration())
        {
            continue;
        }
        const std::string_view fnName = fn->getName();
        if (const auto *tag = ctx.findFunctionTag(fnName))
        {
            if (tag->excludeVirtualize)
            {
                continue;
            }
        }
        if (const auto rule = policy.resolveRuleForSymbol(fnName))
        {
            if (rule->exclude)
            {
                continue;
            }
        }

        const size_t blockCount = fn->getBlocks().size();
        const VmCompileOptions opts = VmCompileOptions::fromPolicy(policy, subRng.nextU64());
        std::string compileErr;
        if (auto modOpt = VmBytecodeCompiler::compile(*fn, opcodeTable, opts, compileErr, &mir))
        {
            modOpt->vmKind = vcfg.vmKind;
            totalMba += modOpt->mbaExpansions;
            totalConst += modOpt->encryptedConstants;
            totalOpaque += modOpt->opaquePredicates;
            ctx.getVirtualizationPlans().push_back(
                    { std::string(fnName), blockCount, modOpt->encryptedBytecode.size(), vcfg.vmKind });
            if (policy.enableDebugInfo)
            {
                ctx.getDebugInfo().recordEvent({ std::string(getId()),
                                                 std::string(fnName),
                                                 "",
                                                 "VM_COMPILE",
                                                 "compiled " + std::to_string(modOpt->encryptedBytecode.size()) +
                                                         "B bytecode, " + std::to_string(modOpt->debugMappings.size()) +
                                                         " debug mappings" });
            }
            if (isEligibleForReplacement(*fn, *modOpt))
            {
                replaceWithVmDispatch(mir, *fn, *modOpt, opcodeTable);
            }
            ctx.getVirtualizedModules().push_back(std::move(*modOpt));
            ++compiled;
        }
        else
        {
            ctx.getVirtualizationPlans().push_back(
                    { std::string(fnName), blockCount, blockCount * 24 + 16, vcfg.vmKind });
        }
        ++planned;
    }

    result.modified = (compiled > 0);
    std::ostringstream oss;
    oss << "planned " << planned << ", compiled " << compiled << " VM module(s) (mba=" << totalMba
        << ", constEnc=" << totalConst << ", opaque=" << totalOpaque << ")";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
