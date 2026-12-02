set(EZPROTECTOR_LIB_FILES_LIST
        "include/EzProtectorCommon.h"
        "include/Core/Version.h"
        "include/Core/DeterministicRng.h"
        "include/Core/ProtectionPolicy.h"
        "include/Core/ProtectionTelemetry.h"
        "include/Core/ProtectionDebugInfo.h"
        "include/Core/ProtectionContext.h"
        "include/Target/TargetPlatformSpec.h"
        "include/Target/IPlatformBackend.h"
        "include/Target/WindowsPlatformBackend.h"
        "include/Target/LinuxPlatformBackend.h"
        "include/Target/PlatformBackendFactory.h"
        "include/Pipeline/ProtectionPhase.h"
        "include/Pipeline/IProtectionPass.h"
        "include/Pipeline/ProtectionPassRegistry.h"
        "include/Pipeline/ProtectionPipeline.h"
        "include/Integrity/IntegrityEngine.h"
        "include/Integrity/SectionEncryptionPass.h"
        "include/Virtualizer/VmOpcodeTable.h"
        "include/Virtualizer/VmBytecodeEngine.h"
        "include/Virtualizer/VirtualizationPlannerPass.h"
        "include/Mir/ObfuscationPlannerPass.h"
        "include/Mir/MbaSubstitutionPass.h"
        "include/Mir/ConstantEncryptionPass.h"

        "src/Core/Version.cpp"
        "src/Core/DeterministicRng.cpp"
        "src/Core/ProtectionPolicy.cpp"
        "src/Core/ProtectionTelemetry.cpp"
        "src/Core/ProtectionDebugInfo.cpp"
        "src/Core/ProtectionContext.cpp"
        "src/Target/TargetPlatformSpec.cpp"
        "src/Target/WindowsPlatformBackend.cpp"
        "src/Target/LinuxPlatformBackend.cpp"
        "src/Target/PlatformBackendFactory.cpp"
        "src/Pipeline/ProtectionPhase.cpp"
        "src/Pipeline/ProtectionPassRegistry.cpp"
        "src/Pipeline/ProtectionPipeline.cpp"
        "src/Integrity/IntegrityEngine.cpp"
        "src/Integrity/SectionEncryptionPass.cpp"
        "src/Virtualizer/VmOpcodeTable.cpp"
        "src/Virtualizer/VmBytecodeEngine.cpp"
        "src/Virtualizer/VirtualizationPlannerPass.cpp"
        "src/Mir/ObfuscationPlannerPass.cpp"
        "src/Mir/MbaSubstitutionPass.cpp"
        "src/Mir/ConstantEncryptionPass.cpp"
)

EzCMK_ConfigureLib(NAME "EzProtectorLib"
        FILE_LIST ${EZPROTECTOR_LIB_FILES_LIST}
        PRECOMPILED_HEADER "include/EzProtectorCommon.h"
        LINKED_LIBRARIES "EzCodeEmitter;EzMir;EzCore"
        INCLUDED_DIRS "include;../EzCodeEmitter/include;../EzMir/include;../EzCore/include"
)

target_compile_definitions(EzProtectorLib PRIVATE EZPROTECTOR_EXPORTS)

EzCMK_AddExecutable(NAME "ez-protect"
        FILE_LIST "src/Main.cpp"
        PRECOMPILED_HEADER "include/EzProtectorCommon.h"
        LINKED_LIBRARIES "EzProtectorLib;argparse"
        INCLUDED_DIRS "include;../EzCodeEmitter/include;../EzMir/include;../EzCore/include"
)

add_library(EzProtectorRuntime STATIC
        "runtime/EzProtectorRuntime.h"
        "runtime/EzProtectorRuntime.c"
)
target_include_directories(EzProtectorRuntime PUBLIC "runtime")

add_custom_target(EzProtector DEPENDS ez-protect EzProtectorRuntime)
