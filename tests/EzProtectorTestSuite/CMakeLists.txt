set(EZPROTECTORTESTSUITE_FILES_LIST
        "include/EzProtectorTestSuite.h"
        "src/EzProtectorTestSuite.cpp"
)

EzCMK_ConfigureLib(NAME "EzProtectorTestSuite"
        FILE_LIST ${EZPROTECTORTESTSUITE_FILES_LIST}
        PRECOMPILED_HEADER ""
        LINKED_LIBRARIES "EzProtectorLib;EzProtectorRuntime;EzCodeEmitter;EzMir;EzCore;gtest;GTest::gtest_main"
        INCLUDED_DIRS "include;../../EzProtector/include;../../EzProtector/runtime;../../EzCodeEmitter/include;../../EzMir/include;../../EzCore/include"
)

EzPacker_AddTest(
        "T_ProtectionCore"
        "EzProtectorTestSuite"
        ""
        "tests/T_ProtectionCore.cpp"
)

EzPacker_AddTest(
        "T_PlatformBackends"
        "EzProtectorTestSuite"
        ""
        "tests/T_PlatformBackends.cpp"
)

EzPacker_AddTest(
        "T_ProtectionPipeline"
        "EzProtectorTestSuite"
        ""
        "tests/T_ProtectionPipeline.cpp"
)

EzPacker_AddTest(
        "T_IntegrityAndVirtualizer"
        "EzProtectorTestSuite"
        ""
        "tests/T_IntegrityAndVirtualizer.cpp"
)

EzPacker_AddTest(
        "T_MirObfuscation"
        "EzProtectorTestSuite"
        ""
        "tests/T_MirObfuscation.cpp"
)

EzPacker_AddTest(
        "T_VmBytecodeEngine"
        "EzProtectorTestSuite"
        ""
        "tests/T_VmBytecodeEngine.cpp"
)

EzPacker_AddTest(
        "T_ProtectorRuntime"
        "EzProtectorTestSuite"
        ""
        "tests/T_ProtectorRuntime.cpp"
)

EzPacker_AddTest(
        "T_TieredVmAndCia"
        "EzProtectorTestSuite"
        ""
        "tests/T_TieredVmAndCia.cpp"
)

EzPacker_AddTest(
        "T_NonLinearMbaAndObf"
        "EzProtectorTestSuite"
        ""
        "tests/T_NonLinearMbaAndObf.cpp"
)

EzPacker_AddTest(
        "T_MemoryAndAntiHook"
        "EzProtectorTestSuite"
        ""
        "tests/T_MemoryAndAntiHook.cpp"
)
