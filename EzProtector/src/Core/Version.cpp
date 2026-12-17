#include "Core/Version.h"

namespace EzProtector
{

std::string_view getVersionString() noexcept
{
#ifndef EZPACKER_VERSION_STRING
#define EZPACKER_VERSION_STRING "1.0.0"
#endif
    return EZPACKER_VERSION_STRING;
}

} // namespace EzProtector
