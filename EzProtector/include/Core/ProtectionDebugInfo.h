#ifndef EZPROTECTOR_CORE_PROTECTION_DEBUG_INFO_H
#define EZPROTECTOR_CORE_PROTECTION_DEBUG_INFO_H

#include "EzProtectorCommon.h"

namespace EzProtector
{

/**
 * Diagnostic/debug event emitted by an EzProtector pass when --ezprot_debug is enabled.
 */
struct ProtectionDebugEvent
{
    std::string passId;
    std::string functionName;
    std::string blockName;
    std::string originOp;
    std::string detail;
    uint32_t vmPc{ 0 };
};

/**
 * Maps a virtualized bytecode PC back to the originating MIR block and instruction
 * so protection-generated code bugs and uncaught VM exceptions can be diagnosed.
 */
struct VmDebugMapping
{
    uint32_t vmPc{ 0 };
    uint32_t blockId{ 0 };
    std::string blockName;
    uint32_t mirInstIndex{ 0 };
    std::string mirOpcodeName;
};

/**
 * Collects protection debug events for --ezprot_debug builds.
 */
class EZPROTECTOR_API ProtectionDebugInfo
{
  public:
    void recordEvent(ProtectionDebugEvent evt);
    const std::vector<ProtectionDebugEvent> &getEvents() const noexcept { return m_events; }
    void clear() noexcept { m_events.clear(); }
    std::string formatReport() const;

  private:
    std::vector<ProtectionDebugEvent> m_events;
};

} // namespace EzProtector

#endif // EZPROTECTOR_CORE_PROTECTION_DEBUG_INFO_H
