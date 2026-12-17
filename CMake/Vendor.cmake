EzCMK_GetLibraryBuildType(BUILD_TYPE)

if (BUILD_TYPE EQUAL "STATIC")
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Builds sub projects as static libraries" FORCE)
    set(EZLIB_BUILD_STATIC ON)
else ()
    set(BUILD_SHARED_LIBS ON CACHE BOOL "Builds sub projects as shared libraries" FORCE)
    set(EZLIB_BUILD_STATIC OFF)
endif ()

set(INSTALL_GTEST OFF CACHE BOOL "Installs gtest" FORCE)

EzCMK_AddVendor(https://github.com/google/googletest
        52eb8108c5bdec04579160ae17225d66034bd723
        GTest
)

EzCMK_AddVendor(https://github.com/libtom/libtommath
        994f6df64cc9dd86a4f7994fe0530861470b5fa4
        libtommath
)

EzCMK_AddVendor(https://github.com/foonathan/lexy
        c1358c4117752393e9ce27d6c885d9146846f2f9
        lexy
)

EzCMK_AddVendor(https://github.com/p-ranav/argparse
        d924b84eba1f0f0adf38b20b7b4829f6f65b6570
        argparse
)

EzCMK_AddVendor(https://github.com/intel/yarpgen
        1adb290f453505838f3aa33dc571f292b0c1810f
        yarpgen
)

# Use GitHub's immutable commit tarball URL instead of GIT_SHALLOW TRUE with a
# pinned SHA (shallow git clones fail once upstream HEAD advances past the SHA).
FetchContent_Declare(
        edg
        URL https://github.com/edgcpp/compiler/archive/7d987c9fcd73c5cdb6be6fb972f038dc5d73f2e9.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        PATCH_COMMAND ${CMAKE_COMMAND} -E copy
                      "${CMAKE_CURRENT_SOURCE_DIR}/CMake/edg/CMakeLists.txt"
                      "<SOURCE_DIR>/CMakeLists.txt"
)

FetchContent_MakeAvailable(edg)
set(edg_SOURCE_DIR "${edg_SOURCE_DIR}")