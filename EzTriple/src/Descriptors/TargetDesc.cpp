#include "Descriptors/TargetDesc.h"
#include "FrameLowerer/MirFrameLowerer.h"
#include "GenericCodeEmitter.h"
#include "InstructionSelector/MirAddressingModeMatcher.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "Legalizer/MirLegalizer.h"
#include "Libcall/LibcallKind.h"
#include "Libcall/TargetLibcallRegistry.h"
#include "Operand/MirRegisterBank.h"
#include "Operand/MirRegisterClass.h"
#include "RegisterAllocator/MirRegisterAllocator.h"

/**
 * Default emitter factory for targets that do not provide one.
 */
std::unique_ptr<GenericCodeEmitter> TargetDesc::createCodeEmitter()
{
    return nullptr;
}

std::unique_ptr<MirInstructionSelector> TargetDesc::createInstructionSelector() { return nullptr; }
std::unique_ptr<MirAddressingModeMatcher> TargetDesc::createAddressingModeMatcher() { return nullptr; }
std::unique_ptr<MirLegalizer> TargetDesc::createLegalizer() { return nullptr; }
std::unique_ptr<MirFrameLowerer> TargetDesc::createFrameLowerer() { return nullptr; }
std::unique_ptr<MirRegisterAllocator> TargetDesc::createRegisterAllocator() { return nullptr; }

std::string_view TargetDesc::getLibcallStr(LibcallKind kind)
{
    if (auto *reg = getLibcallRegistry())
    {
        return reg->getLibcallName(kind);
    }
    return getDefaultLibcallName(kind);
}

const MirTargetInstructionDesc *TargetDesc::getRegMoveInstructionDesc(const MirRegisterClass *regClass) const
{
    if (!regClass || !regClass->getBank())
    {
        return nullptr;
    }

    const MirRegisterBankKind kind = regClass->getBank()->getKind();
    const size_t bits = regClass->getWidthBits();

    if (kind == MirRegisterBankKind::GPR)
    {
        if (bits == 64)
        {
            if (auto *d = findInstructionDesc("MOV64rr"))
                return d;
            return findInstructionDesc("MV");
        }
        if (bits == 32)
        {
            if (auto *d = findInstructionDesc("MOV32rr"))
                return d;
            return findInstructionDesc("MV");
        }
        if (bits == 16)
        {
            return findInstructionDesc("MOV16rr");
        }
        if (bits == 8)
        {
            return findInstructionDesc("MOV8rr");
        }
    }
    else if (kind == MirRegisterBankKind::FPR || kind == MirRegisterBankKind::VR)
    {
        if (bits == 64)
        {
            if (auto *d = findInstructionDesc("MOVSDrr"))
                return d;
            return findInstructionDesc("FMV_D");
        }
        if (bits == 32)
        {
            if (auto *d = findInstructionDesc("MOVSSrr"))
                return d;
            return findInstructionDesc("FMV_S");
        }
    }

    return nullptr;
}
