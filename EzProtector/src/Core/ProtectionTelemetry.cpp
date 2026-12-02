#include "Core/ProtectionTelemetry.h"
#include <iomanip>
#include <sstream>

namespace EzProtector
{

void ProtectionTelemetry::recordPass(PassTelemetryEntry entry)
{
    m_entries.push_back(std::move(entry));
}

void ProtectionTelemetry::clear() noexcept
{
    m_entries.clear();
}

double ProtectionTelemetry::getTotalDurationMs() const noexcept
{
    double total = 0.0;
    for (const auto &entry : m_entries)
    {
        total += entry.durationMs;
    }
    return total;
}

size_t ProtectionTelemetry::getExecutedCount() const noexcept
{
    size_t count = 0;
    for (const auto &entry : m_entries)
    {
        if (entry.executed)
        {
            ++count;
        }
    }
    return count;
}

std::string ProtectionTelemetry::formatReport() const
{
    std::ostringstream oss;
    oss << "=== EzProtector Telemetry (" << getExecutedCount() << "/" << m_entries.size()
        << " passes executed, total=" << std::fixed << std::setprecision(3) << getTotalDurationMs() << " ms) ===\n";
    for (const auto &entry : m_entries)
    {
        oss << "  [" << toString(entry.phase) << "] " << entry.passId << " (" << entry.passName << "): "
            << (entry.executed ? (entry.succeeded ? "OK" : "FAIL") : "SKIP") << ", " << std::fixed
            << std::setprecision(3) << entry.durationMs << " ms";
        if (!entry.summary.empty())
        {
            oss << " - " << entry.summary;
        }
        oss << "\n";
    }
    return oss.str();
}

} // namespace EzProtector
