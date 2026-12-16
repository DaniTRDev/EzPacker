# InstallRules.cmake
# Configures install() targets and CPack portable archives (ZIP on Windows, TGZ on Linux)
# bundling ezc, ez-ld, ez-protect, EzDslCli, runtime shared/static libs, and headers.

include(GNUInstallDirs)

set(_EZPACKER_CLI_TARGETS
    ezc
    ez-ld
    ez-protect
    EzDslCli
)

set(_EZPACKER_RUNTIME_LIBS
    EzLogger
    LibBF
    tommath
    EzCore
    EzMir
    EzDslLexer
    EzDslSema
    EzDslCodeGenerators
    EzDslCliLib
    EzCodeEmitter
    EzProtectorLib
    EzTriple
    EzCompilerLib
    EzTargetsX86_64Dsl
    EzTargetsX86_64
    EzTargetsX86_64Registration
    EzTargetsRiscV64Dsl
    EzTargetsRiscV64
    EzTargetsRiscV64Registration
    EzLinkerLib
)

set(_EZPACKER_STATIC_RUNTIMES
    EzMusl
    EzExceptionRuntime
    EzProtectorRuntime
)

foreach(_TGT IN LISTS _EZPACKER_CLI_TARGETS)
    if(TARGET ${_TGT})
        install(TARGETS ${_TGT}
            RUNTIME DESTINATION bin
        )
    endif()
endforeach()

foreach(_TGT IN LISTS _EZPACKER_RUNTIME_LIBS)
    if(TARGET ${_TGT})
        install(TARGETS ${_TGT}
            RUNTIME DESTINATION bin
            LIBRARY DESTINATION lib
            ARCHIVE DESTINATION lib
        )
    endif()
endforeach()

foreach(_TGT IN LISTS _EZPACKER_STATIC_RUNTIMES)
    if(TARGET ${_TGT})
        install(TARGETS ${_TGT}
            ARCHIVE DESTINATION lib
        )
    endif()
endforeach()

# Install discovered compiler runtime libraries (libstdc++, libgcc_s, libwinpthread, etc.)
if(EZPACKER_FOUND_STD_LIBS)
    install(FILES ${EZPACKER_FOUND_STD_LIBS}
        DESTINATION bin
    )
endif()

# Install freestanding C11 headers and hosted EzMusl headers
if(EXISTS "${CMAKE_SOURCE_DIR}/include/freestanding")
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/include/freestanding/"
        DESTINATION bin/include/freestanding
    )
endif()

if(EXISTS "${CMAKE_BINARY_DIR}/bin/include/musl")
    install(DIRECTORY "${CMAKE_BINARY_DIR}/bin/include/musl/"
        DESTINATION bin/include/musl
    )
elseif(EXISTS "${CMAKE_SOURCE_DIR}/EzMusl/staged_include")
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/EzMusl/staged_include/"
        DESTINATION bin/include/musl
    )
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/EzMusl/compat_include")
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/EzMusl/compat_include/"
        DESTINATION bin/include/musl_compat
    )
endif()

# Top-level docs & license
if(EXISTS "${CMAKE_SOURCE_DIR}/README.md")
    install(FILES "${CMAKE_SOURCE_DIR}/README.md" DESTINATION .)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/CHANGELOG.md")
    install(FILES "${CMAKE_SOURCE_DIR}/CHANGELOG.md" DESTINATION .)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/LICENSE")
    install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" DESTINATION .)
endif()

# CPack configuration
set(CPACK_PACKAGE_NAME "EzPacker")
set(CPACK_PACKAGE_VENDOR "EzPacker")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Modular C11/MIR compiler toolchain, DSL backend, linker, musl runtime, and EzProtector suite")
set(CPACK_PACKAGE_VERSION "${EZPACKER_VERSION_STRING}")
set(CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)

if(WIN32)
    set(CPACK_GENERATOR "ZIP")
    set(CPACK_SYSTEM_NAME "win64")
else()
    set(CPACK_GENERATOR "TGZ")
    set(CPACK_SYSTEM_NAME "linux-${CMAKE_SYSTEM_PROCESSOR}")
endif()

include(CPack)
