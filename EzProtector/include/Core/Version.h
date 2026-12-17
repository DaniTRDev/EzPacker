#ifndef EZPROTECTOR_CORE_VERSION_H
#define EZPROTECTOR_CORE_VERSION_H

#include "EzProtectorCommon.h"

namespace EzProtector
{

/**
 * Returns the semantic version string of the EzProtector engine.
 */
EZPROTECTOR_API std::string_view getVersionString() noexcept;

} // namespace EzProtector

#endif // EZPROTECTOR_CORE_VERSION_H
