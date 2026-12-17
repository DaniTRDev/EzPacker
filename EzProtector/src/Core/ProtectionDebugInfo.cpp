#include "Core/ProtectionDebugInfo.h"
#include <sstream>

namespace EzProtector
{

void ProtectionDebugInfo::recordEvent(ProtectionDebugEvent evt)
{
    m_events.push_back(std::move(evt));
}

std::string ProtectionDebugInfo::formatReport() const
{
    std::ostringstream oss;
    oss << "=== EzProtector Debug Info (" << m_events.size() << " event(s)) ===\n";
    for (const auto &e : m_events)
    {
        oss << "  [" << e.passId << "] " << e.functionName;
        if (!e.blockName.empty())
        {
            oss << "::" << e.blockName;
        }
        if (!e.originOp.empty())
        {
            oss << " (" << e.originOp << ")";
        }
        if (e.vmPc != 0)
        {
            oss << " @vmPc=" << e.vmPc;
        }
        if (!e.detail.empty())
        {
            oss << " -> " << e.detail;
        }
        oss << "\n";
    }
    return oss.str();
}

} // namespace EzProtector
