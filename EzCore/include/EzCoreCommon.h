#ifndef EZCORE_COMMON_H
#define EZCORE_COMMON_H

/**
 * @def EZ_CORE_API
 * Symbol visibility macro for EzCore public classes and functions across shared/static builds.
 */
#if defined(_WIN32)
  #if defined(EZCORE_EXPORTS)
    #define EZ_CORE_API __declspec(dllexport)
  #else
    #define EZ_CORE_API
  #endif
#else
  #define EZ_CORE_API __attribute__((visibility("default")))
#endif

#include <memory>
#include <vector>
#include <string>
#include <cstdint>
#include <unordered_map>
#include <list>
#include <memory_resource>
#include <cmath>

#include <tommath.h>

#include "LibBFWrapper.h"

#include <EzLogger.h>

/**
 * Global synchronous logger instance used across all EzPacker compiler subsystems.
 * Initialized eagerly via an immediately invoked lambda expression (IIFE) using
 * EzLogger's synchronous logger creation factory with channel name "EzPacker".
 */
inline std::unique_ptr<SyncLogger> g_logger = []() { return EzLogger::createSyncLogger("EzPacker"); }();

#endif // EZCORE_COMMON_H
