#ifndef EZPROTECTOR_COMMON_H
#define EZPROTECTOR_COMMON_H

/**
 * @def EZPROTECTOR_API
 * Symbol visibility macro for EzProtector public classes and functions across shared/static builds.
 */
#if defined(_WIN32)
  #if defined(EZPROTECTOR_EXPORTS)
    #define EZPROTECTOR_API __declspec(dllexport)
  #else
    #define EZPROTECTOR_API
  #endif
#else
  #define EZPROTECTOR_API __attribute__((visibility("default")))
#endif

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#endif // EZPROTECTOR_COMMON_H
