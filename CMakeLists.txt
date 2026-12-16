cmake_minimum_required(VERSION 3.27)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "In-source CMake builds are not allowed (clobbers the source tree). Use an out-of-source build directory such as: cmake -B build")
endif()
project(EzPacker VERSION 1.0.0)
set(EZPACKER_VERSION_PRERELEASE "rc.1")
if(EZPACKER_VERSION_PRERELEASE)
    set(EZPACKER_VERSION_STRING "${PROJECT_VERSION}-${EZPACKER_VERSION_PRERELEASE}")
else()
    set(EZPACKER_VERSION_STRING "${PROJECT_VERSION}")
endif()
add_compile_definitions(EZPACKER_VERSION_STRING="${EZPACKER_VERSION_STRING}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(EZPACKER_BUILD_TESTS "Builds tests for EzPacker" ON)
set(EZPACKER_BUILD_STATIC OFF CACHE BOOL "Builds EzPacker as STATIC" FORCE)

include(FetchContent)
message(STATUS "Retrieving EzLib")

set(EZLIB_BUILD_TESTS OFF CACHE BOOL "Builds tests for EzLib" FORCE)
set(EZLIB_BUILD_STATIC OFF CACHE BOOL "Build EzLib as a SHARED lib" FORCE)
FetchContent_Declare(EzLib
        GIT_REPOSITORY https://github.com/DaniTRDev/EzLib
        GIT_TAG 704f4428570f54fb74f4234b0f659f728bd5bb36
)
FetchContent_MakeAvailable(EzLib)
EzCMK_Bootstrap()
EzCMK_SetLibraryBuildType("SHARED")

include("CMake/Vendor.cmake") # Fetch 3rd party libs.
include("CMake/TestWrapper.cmake")
include("CMake/CopyStandardLibraries.cmake")

option(EZPACKER_ENABLE_SANITIZERS "Enable Address and Undefined Behavior Sanitizers" OFF)
if (EZPACKER_ENABLE_SANITIZERS)
    if (MSVC)
        add_compile_options(/fsanitize=address)
    else ()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif ()
endif ()

if (EZPACKER_BUILD_TESTS)
    enable_testing()
    EzCMK_EnableTestsForCurrentProject()
endif ()

add_subdirectory(LibBf) # https://bellard.org/libbf/
add_subdirectory(EzCore)
add_subdirectory(EzMir)
add_subdirectory(EzDsl)
add_subdirectory(EzCodeEmitter)
add_subdirectory(EzProtector)
add_subdirectory(EzTriple)
add_subdirectory(EzCompiler)
add_subdirectory(EzTargets)

if (MSVC)
    set(EZPROT_RT_PROTECTED_OBJ "${CMAKE_BINARY_DIR}/lib/EzProtectorRuntime_protected.obj")
    set(EZPROT_RT_PROTECTED_LIB "${CMAKE_BINARY_DIR}/lib/EzProtectorRuntime_protected.lib")
    add_custom_target(EzProtectorRuntimeProtected
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/lib"
        COMMAND $<TARGET_FILE:ezc> -ffreestanding -O1 --ezprot-profile light
                "${CMAKE_SOURCE_DIR}/EzProtector/runtime/EzProtectorRuntime.c"
                -o "${EZPROT_RT_PROTECTED_OBJ}"
        COMMAND ${CMAKE_AR} /NOLOGO "/OUT:${EZPROT_RT_PROTECTED_LIB}" "${EZPROT_RT_PROTECTED_OBJ}"
        COMMAND ${CMAKE_COMMAND} -E rm -f "${EZPROT_RT_PROTECTED_OBJ}"
        DEPENDS ezc "${CMAKE_SOURCE_DIR}/EzProtector/runtime/EzProtectorRuntime.c"
        COMMENT "[EzProtector] Compiling & archiving self-protected static library EzProtectorRuntime_protected.lib"
        VERBATIM
    )
else ()
    set(EZPROT_RT_PROTECTED_OBJ "${CMAKE_BINARY_DIR}/lib/EzProtectorRuntime_protected.o")
    set(EZPROT_RT_PROTECTED_LIB "${CMAKE_BINARY_DIR}/lib/libEzProtectorRuntime_protected.a")
    add_custom_target(EzProtectorRuntimeProtected
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/lib"
        COMMAND $<TARGET_FILE:ezc> -ffreestanding -O1 --ezprot-profile light
                "${CMAKE_SOURCE_DIR}/EzProtector/runtime/EzProtectorRuntime.c"
                -o "${EZPROT_RT_PROTECTED_OBJ}"
        COMMAND ${CMAKE_AR} rcs "${EZPROT_RT_PROTECTED_LIB}" "${EZPROT_RT_PROTECTED_OBJ}"
        COMMAND ${CMAKE_COMMAND} -E rm -f "${EZPROT_RT_PROTECTED_OBJ}"
        DEPENDS ezc "${CMAKE_SOURCE_DIR}/EzProtector/runtime/EzProtectorRuntime.c"
        COMMENT "[EzProtector] Compiling & archiving self-protected static library libEzProtectorRuntime_protected.a"
        VERBATIM
    )
endif ()
add_subdirectory(EzLinker)
add_subdirectory(EzMusl)

find_package(Doxygen OPTIONAL_COMPONENTS dot)
if (DOXYGEN_FOUND)
    add_custom_target(docs
        COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/docs/Doxyfile
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Generating API documentation with Doxygen"
        VERBATIM
    )
    if (NOT TARGET doxygen)
        add_custom_target(doxygen DEPENDS docs)
    endif ()
    message(STATUS "Doxygen found (${DOXYGEN_VERSION}): 'docs' and 'doxygen' targets are available")
else ()
    message(STATUS "Doxygen not found: 'docs' and 'doxygen' targets are disabled")
endif ()


if (EZPACKER_BUILD_TESTS)
    add_subdirectory(tests/EzMirTestSuite)
    add_subdirectory(tests/EzDslLexerTestSuite)
    add_subdirectory(tests/EzDslSemaTestSuite)
    add_subdirectory(tests/EzDslCodeGeneratorsTestSuite)
    add_subdirectory(tests/EzDslCliTestSuite)
    add_subdirectory(tests/EzTripleTestSuite)
    add_subdirectory(tests/EzCodeEmitterTestSuite)
    add_subdirectory(tests/EzCompilerTestSuite)
    add_subdirectory(tests/EzCompilerEndToEndTests)
    add_subdirectory(tests/EzLinkerTestSuite)
    add_subdirectory(tests/EzProtectorTestSuite)
    add_subdirectory(tests/YarpgenDifferentialTests)
    add_subdirectory(tests/SqliteTestHarness)

    EzPacker_BuildTests("${CMAKE_CURRENT_SOURCE_DIR}/CMake/TestMain.cpp")
endif ()

if (TARGET EzPacker_CopyStandardLibraries)
    if (TARGET ezc)
        add_dependencies(ezc EzPacker_CopyStandardLibraries)
    endif ()
    if (TARGET ez-ld)
        add_dependencies(ez-ld EzPacker_CopyStandardLibraries)
    endif ()
    if (TARGET EzDslCli)
        add_dependencies(EzDslCli EzPacker_CopyStandardLibraries)
    endif ()
    if (TARGET ez-protect)
        add_dependencies(ez-protect EzPacker_CopyStandardLibraries)
    endif ()
endif ()

include("CMake/InstallRules.cmake")