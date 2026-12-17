#ifndef EZCORE_TARGET_DEBUG_INFO_H
#define EZCORE_TARGET_DEBUG_INFO_H

#include "EzCoreCommon.h"
#include <cstdint>

namespace EzCore::Debug
{

/**
 * Target-supplied debug and unwind metadata consumed by target-agnostic debug emitters
 * (DWARF5, CodeView) without branching on target architecture enums or names.
 */
struct TargetDebugInfo
{
    using DwarfRegMapper = uint16_t (*)(uint32_t regId, bool isFpr);
    using CodeViewRegMapper = uint16_t (*)(uint32_t regId, bool isFpr, uint32_t byteSize);

    uint8_t pointerSize{ 8 };           ///< Target pointer size in bytes (4 or 8).
    bool isLittleEndian{ true };        ///< Target byte order.
    uint8_t minInstLen{ 1 };            ///< DWARF .debug_line minimum_instruction_length.
    uint8_t cieCodeAlign{ 1 };          ///< DWARF CIE code_alignment_factor.
    int8_t cieDataAlign{ -8 };          ///< DWARF CIE data_alignment_factor.
    uint16_t dwarfSpReg{ 0 };           ///< DWARF register number for the stack pointer.
    uint16_t dwarfFpReg{ 0 };           ///< DWARF register number for the frame pointer.
    uint16_t dwarfReturnAddrReg{ 0 };   ///< DWARF CIE return_address_register.
    uint16_t codeViewSpReg{ 0 };        ///< CodeView CV_HREG_e ID for the stack pointer.
    uint16_t codeViewFpReg{ 0 };        ///< CodeView CV_HREG_e ID for the frame pointer.
    DwarfRegMapper mapDwarfRegFn{ nullptr };
    CodeViewRegMapper mapCodeViewRegFn{ nullptr };

    uint16_t mapDwarfReg(uint32_t regId, bool isFpr) const
    {
        return mapDwarfRegFn ? mapDwarfRegFn(regId, isFpr) : 0xFFFF;
    }

    uint16_t mapCodeViewReg(uint32_t regId, bool isFpr, uint32_t byteSize) const
    {
        return mapCodeViewRegFn ? mapCodeViewRegFn(regId, isFpr, byteSize) : 0;
    }
};

} // namespace EzCore::Debug

#endif // EZCORE_TARGET_DEBUG_INFO_H
