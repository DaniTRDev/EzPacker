set(EZPROTECTOR_LIB_FILES_LIST
        "include/EzProtectorCommon.h"
        "include/Core/Version.h"

        "src/Core/Version.cpp"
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

add_custom_target(EzProtector DEPENDS ez-protect)
