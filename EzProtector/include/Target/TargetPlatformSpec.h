#ifndef EZPROTECTOR_TARGET_PLATFORM_SPEC_H
#define EZPROTECTOR_TARGET_PLATFORM_SPEC_H

#include "EzProtectorCommon.h"

namespace EzProtector
{

/**
 * Target CPU architecture supported by EzProtector.
 */
enum class TargetArch : uint8_t
{
    X86_64,
    RiscV64,
    Arm64,
    Unknown
};

/**
 * Target operating system for OS-specific runtime protection mechanisms.
 */
enum class TargetOs : uint8_t
{
    Windows,
    Linux,
    Unknown
};

/**
 * Object / executable binary container format.
 */
enum class BinaryFormat : uint8_t
{
    CoffPe,
    Elf64,
    Unknown
};

/**
 * Normalized target specification decoupled from host OS so Windows and Linux
 * binaries can be protected or cross-targeted from either host.
 */
struct EZPROTECTOR_API TargetPlatformSpec
{
    TargetArch arch{ TargetArch::Unknown };
    TargetOs os{ TargetOs::Unknown };
    BinaryFormat format{ BinaryFormat::Unknown };
    std::string rawTriple;

    /**
     * Parses a canonical target triple (e.g. "x86_64-pc-windows-msvc",
     * "x86_64-unknown-linux-gnu", "riscv64-unknown-linux-gnu") or shorthand
     * ("windows", "linux", "x86_64-windows", "x86_64-linux").
     */
    static TargetPlatformSpec fromTriple(std::string_view triple);

    /**
     * Detects the host machine's TargetPlatformSpec at compile/runtime.
     */
    static TargetPlatformSpec detectHost();

    /**
     * Returns true if both OS and architecture are supported by EzProtector.
     */
    bool isSupported() const noexcept;

    /**
     * Returns the canonical `<arch>-<vendor>-<os>-<abi>` triple string.
     */
    std::string toTripleString() const;
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_PLATFORM_SPEC_H
