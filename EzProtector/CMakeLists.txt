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
        "include/Target/ITargetSecurityHooks.h"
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
        "include/Mir/HotLoopExclusionPass.h"
        "include/Mir/NonLinearMbaEngine.h"
        "include/Mir/MbaSubstitutionPass.h"
        "include/Mir/ConstantEncryptionPass.h"
        "include/Mir/StringEncryptionPass.h"
        "include/Mir/BiOpaquePredicatePass.h"
        "include/Mir/SvpAntiDsePass.h"
        "include/Mir/ControlFlowFlatteningPass.h"
        "include/Mir/InstructionMutationPass.h"
        "include/Target/AntiDisassemblyPass.h"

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
        "src/Mir/HotLoopExclusionPass.cpp"
        "src/Mir/NonLinearMbaEngine.cpp"
        "src/Mir/MbaSubstitutionPass.cpp"
        "src/Mir/ConstantEncryptionPass.cpp"
        "src/Mir/StringEncryptionPass.cpp"
        "src/Mir/BiOpaquePredicatePass.cpp"
        "src/Mir/SvpAntiDsePass.cpp"
        "src/Mir/ControlFlowFlatteningPass.cpp"
        "src/Mir/InstructionMutationPass.cpp"
        "src/Target/AntiDisassemblyPass.cpp"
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

set(EZPROTECTOR_RUNTIME_SOURCES
        "runtime/EzProtectorRuntime.h"
        "runtime/EzProtectorRuntime.c"
        "runtime/EzProtectorPlatform.h"
        "runtime/EzProtectorSdk.h"
        "runtime/EzProtGuardNetwork.c"
        "runtime/EzProtTamperResponse.c"
        "runtime/EzProtTelemetry.c"
        "runtime/EzProtEnvAttest.c"
)

set(EZPROTECTOR_PLATFORM_SOURCES)
if(WIN32)
    list(APPEND EZPROTECTOR_PLATFORM_SOURCES
            "runtime/win/EzProtWinSyscall.c"
            "runtime/win/EzProtWinImports.c"
            "runtime/win/EzProtWinMemory.c"
            "runtime/win/EzProtWinIntegrity.c"
    )
    if(MSVC)
        enable_language(ASM_MASM)
        list(APPEND EZPROTECTOR_PLATFORM_SOURCES "runtime/win/EzProtWinThunks.asm")
    else()
        enable_language(ASM)
        list(APPEND EZPROTECTOR_PLATFORM_SOURCES "runtime/win/EzProtWinThunks.S")
    endif()
elseif(UNIX AND NOT APPLE)
    enable_language(ASM)
    list(APPEND EZPROTECTOR_PLATFORM_SOURCES
            "runtime/linux/EzProtLinuxImports.c"
            "runtime/linux/EzProtLinuxMemory.c"
            "runtime/linux/EzProtLinuxIntegrity.c"
            "runtime/linux/EzProtLinuxThunks.S"
    )
endif()

list(APPEND EZPROTECTOR_RUNTIME_SOURCES ${EZPROTECTOR_PLATFORM_SOURCES})

add_library(EzProtectorRuntime STATIC ${EZPROTECTOR_RUNTIME_SOURCES})
target_include_directories(EzProtectorRuntime PUBLIC "runtime")
if(WIN32)
    target_link_libraries(EzProtectorRuntime PUBLIC psapi)
endif()

add_library(EzProtectorPlatformSupport STATIC ${EZPROTECTOR_PLATFORM_SOURCES})
target_include_directories(EzProtectorPlatformSupport PUBLIC "runtime")
set_target_properties(EzProtectorPlatformSupport PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/runtime/ezprotector"
)
if(WIN32)
    target_link_libraries(EzProtectorPlatformSupport PUBLIC psapi)
endif()

add_custom_target(EzProtectorRuntimeStage ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/bin/runtime/ezprotector"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtectorRuntime.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtectorRuntime.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtectorPlatform.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtectorSdk.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtGuardNetwork.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtTamperResponse.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtTelemetry.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/EzProtEnvAttest.c"
                "${CMAKE_BINARY_DIR}/bin/runtime/ezprotector/"
        COMMENT "Staging EzProtector runtime C sources to ${CMAKE_BINARY_DIR}/bin/runtime/ezprotector"
)

add_custom_target(EzProtector DEPENDS ez-protect EzProtectorRuntime EzProtectorPlatformSupport EzProtectorRuntimeStage)
