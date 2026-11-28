#include "Descriptors/TargetDesc.h"
#include "FrameLowerer/MirFrameLowerer.h"
#include "GenericCodeEmitter.h"
#include "InstructionSelector/MirAddressingModeMatcher.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "Legalizer/MirLegalizer.h"
#include "Libcall/LibcallKind.h"
#include "Libcall/TargetLibcallRegistry.h"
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
