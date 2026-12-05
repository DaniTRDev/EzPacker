#include "Mir/StringEncryptionPass.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Core/ProtectionContext.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "GlobalVar/MirGlobalVar.h"
#include "GlobalVar/MirGlobalVarBuilder.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "MirTypeTable.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"

#include <unordered_map>
#include <vector>

namespace EzProtector
{

namespace
{

uint8_t cipherByte(uint8_t plain, uint64_t &state, uint8_t cipherId, size_t idx) noexcept
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    const uint8_t k = static_cast<uint8_t>((state >> ((idx & 7U) * 8U)) & 0xFFU);
    switch (cipherId & 3U)
    {
    case 0:
        return static_cast<uint8_t>(plain ^ k);
    case 1:
        return static_cast<uint8_t>((plain + k) & 0xFFU);
    case 2:
        return static_cast<uint8_t>(((plain ^ k) + static_cast<uint8_t>(idx * 13U)) & 0xFFU);
    default:
        return static_cast<uint8_t>(((plain << 3) | (plain >> 5)) ^ k);
    }
}

struct EncryptedGvInfo
{
    uint64_t seed{ 0 };
    uint8_t cipherId{ 0 };
    size_t len{ 0 };
    MirGlobalVar *flagGv{ nullptr };
};

MirFunction *getOrDeclareDecryptFn(MirBuilderContext &mir)
{
    for (MirFunction *fn : mir.getFunctions())
    {
        if (fn && fn->getName() == "__ezprot_decrypt_string_inplace")
        {
            return fn;
        }
    }

    MirTypeTable *tt = mir.getTypeTable();
    MirFunctionBuilder fnBuilder(&mir);
    return fnBuilder.build(tt->_void(), {}, "__ezprot_decrypt_string_inplace", MirLinkage::External, nullptr, nullptr);
}

} // namespace

ProtectionPassResult StringEncryptionPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    auto &records = ctx.getEncryptedStrings();
    records.clear();

    DeterministicRng rng = ctx.getRng().deriveSubRng(getId());
    MirOperandBuilder opBuilder(&mir);
    MirTypeTable *tt = mir.getTypeTable();
    MirType *i8Ty = tt->i8();
    MirType *i64Ty = tt->i64();
    MirType *i8PtrTy = tt->getPtr(i8Ty);

    std::unordered_map<MirId, EncryptedGvInfo> encryptedByGvId;
    size_t encryptedCount = 0;

    std::vector<MirGlobalVar *> gvars;
    for (MirGlobalVar *gv : mir.getGlobalVars())
    {
        gvars.push_back(gv);
    }

    for (MirGlobalVar *gv : gvars)
    {
        if (!gv || !gv->isConstant() || gv->isDeclaration() || gv->hasRelocations())
        {
            continue;
        }

        MirOperand *init = gv->getInitializer();
        if (!init || init->getType() != MirOperandType::Integer)
        {
            continue;
        }

        MirType *initType = init->getMirType();
        const size_t gvSize = initType ? (initType->getTotalSizeInBits() + 7) / 8 : 0;
        if (gvSize < 2)
        {
            continue;
        }

        std::vector<uint8_t> bytes(gvSize, 0);
        init->get<MirInteger>()->getValue().writeBytes(bytes, Endianness::Little);

        const uint64_t seed = rng.nextU64() | 1ULL;
        const uint8_t cipherId = static_cast<uint8_t>(rng.nextRange(4));
        uint64_t state = seed;
        for (size_t i = 0; i < gvSize; ++i)
        {
            bytes[i] = cipherByte(bytes[i], state, cipherId, i);
        }

        FlexInt encInt(uint64_t{ 0 }, initType->getTotalSizeInBits());
        for (size_t i = bytes.size(); i > 0; --i)
        {
            encInt = (encInt << 8) | FlexInt(static_cast<uint64_t>(bytes[i - 1]), initType->getTotalSizeInBits());
        }
        gv->setInitializer(opBuilder.buildInt(initType, encInt));
        gv->setConstant(false);

        const std::string flagName = "__ezprot_str_flag_" + std::to_string(gv->getId());
        MirOperand *zeroInit = opBuilder.buildInt(i8Ty, FlexInt(uint64_t{ 0 }, 8));
        MirGlobalVarBuilder gvBuilder(&mir);
        MirGlobalVar *flagGv = gvBuilder.build(
                MirLinkage::Internal, tt->getPtr(i8Ty), std::pmr::string(flagName), gv->getSourceRef());
        flagGv->setConstant(false);
        flagGv->setInitializer(zeroInit);

        encryptedByGvId.emplace(gv->getId(), EncryptedGvInfo{ seed, cipherId, gvSize, flagGv });
        records.push_back(EncryptedStringRecord{
                std::string(gv->getName()),
                seed,
                cipherId,
                gvSize });
        ++encryptedCount;
    }

    if (!encryptedByGvId.empty())
    {
        MirFunction *decryptFn = getOrDeclareDecryptFn(mir);
        MirOperand *decryptFnRef = opBuilder.buildRef(decryptFn, nullptr);

        for (MirFunction *fn : mir.getFunctions())
        {
            if (!fn || fn->isDeclaration() || fn->getName() == "__ezprot_decrypt_string_inplace")
            {
                continue;
            }

            for (MirBlock *blk : fn->getBlocks())
            {
                std::vector<MirInstruction *> movAddrs;
                for (MirInstruction *inst : blk->getInstructions())
                {
                    if (inst && inst->getOpCode() == MirInstructionOpCode::MOV_ADDR && inst->getOperandCount() >= 2)
                    {
                        movAddrs.push_back(inst);
                    }
                }

                for (MirInstruction *inst : movAddrs)
                {
                    MirOperand *dstOp = inst->getOperand(0);
                    MirOperand *srcOp = inst->getOperand(1);
                    if (!dstOp || !srcOp || srcOp->getType() != MirOperandType::Reference)
                    {
                        continue;
                    }
                    const auto *ref = srcOp->get<MirReference>();
                    if (!ref || !ref->isGlobalVar())
                    {
                        continue;
                    }
                    auto it = encryptedByGvId.find(ref->getRefId());
                    if (it == encryptedByGvId.end())
                    {
                        continue;
                    }

                    const EncryptedGvInfo &info = it->second;
                    SourceReference *srcRef = inst->getSourceRef();
                    MirInstructionBuilder builder(&mir, inst, InsertionType::InsertAfter);

                    MirRegister *flagPtr = opBuilder.buildVReg(i8PtrTy, "str_flag", srcRef);
                    MirInstruction *flagMov = builder.build(
                            MirInstructionOpCode::MOV_ADDR,
                            srcRef,
                            { flagPtr, opBuilder.buildRef(info.flagGv, 0, srcRef) });

                    MirInstructionBuilder callBuilder(&mir, flagMov, InsertionType::InsertAfter);
                    callBuilder.build(
                            MirInstructionOpCode::CALL,
                            srcRef,
                            { decryptFnRef,
                              dstOp,
                              opBuilder.buildInt(i64Ty, FlexInt(static_cast<uint64_t>(info.len), 64)),
                              opBuilder.buildInt(i64Ty, FlexInt(info.seed, 64)),
                              opBuilder.buildInt(i8Ty, FlexInt(static_cast<uint64_t>(info.cipherId), 8)),
                              flagPtr });
                }
            }
        }
    }

    return ProtectionPassResult::ok(
            "Polymorphically encrypted " + std::to_string(encryptedCount) + " constant string literals");
}

} // namespace EzProtector
