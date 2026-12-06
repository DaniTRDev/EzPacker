cmake_minimum_required(VERSION 3.27)

option(EZPACKER_BUILD_SQLITE_HARNESS "Enable SQLite amalgamation compilation & verification harness targets" ON)
if(NOT EZPACKER_BUILD_SQLITE_HARNESS)
    return()
endif()

find_package(Python3 COMPONENTS Interpreter)
if(NOT Python3_FOUND)
    message(STATUS "[SqliteTestHarness] Python 3 interpreter not detected; SQLite harness targets skipped.")
    return()
endif()

set(SQLITE_AMALGAMATION_DIR "" CACHE PATH "Directory containing sqlite3.c and sqlite3.h")
if(NOT SQLITE_AMALGAMATION_DIR)
    file(GLOB _sqlite_candidates LIST_DIRECTORIES true "${CMAKE_BINARY_DIR}/sqlite/sqlite-amalgamation-*")
    list(SORT _sqlite_candidates ORDER DESCENDING)
    foreach(_cand IN LISTS _sqlite_candidates)
        if(EXISTS "${_cand}/sqlite3.c" AND EXISTS "${_cand}/sqlite3.h")
            set(SQLITE_AMALGAMATION_DIR "${_cand}")
            break()
        endif()
    endforeach()
endif()
set(SQLITE_HARNESS_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/sqlite_harness.py")

if(CMAKE_C_COMPILER)
    set(SQLITE_REF_CC "${CMAKE_C_COMPILER}")
else()
    find_program(SQLITE_REF_CC NAMES gcc clang)
endif()

set(SQLITE_DIR_ARGS "")
if(SQLITE_AMALGAMATION_DIR AND EXISTS "${SQLITE_AMALGAMATION_DIR}/sqlite3.c")
    set(SQLITE_DIR_ARGS --sqlite-dir "${SQLITE_AMALGAMATION_DIR}")
endif()

set(SQLITE_REF_ARGS "")
if(SQLITE_REF_CC)
    set(SQLITE_REF_ARGS --ref-compiler "${SQLITE_REF_CC}" --link-and-run)
endif()

add_custom_target(sqlite-test-harness
    COMMAND ${Python3_EXECUTABLE} "${SQLITE_HARNESS_SCRIPT}"
        --ezc-bin "$<TARGET_FILE:ezc>"
        ${SQLITE_DIR_ARGS}
        ${SQLITE_REF_ARGS}
        --opts O0,O1,O2
        --jobs 1,4
        --verify-determinism
        --protect-profiles light
    DEPENDS ezc
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Running SQLite amalgamation compilation, determinism, and runtime verification harness"
)

add_custom_target(sqlite-benchmark
    COMMAND ${Python3_EXECUTABLE} "${SQLITE_HARNESS_SCRIPT}"
        --ezc-bin "$<TARGET_FILE:ezc>"
        ${SQLITE_DIR_ARGS}
        ${SQLITE_REF_ARGS}
        --compare
        --opts O0,O1,O2
        --jobs 1,2,4,8
        --verify-determinism
        --json-out "${CMAKE_BINARY_DIR}/sqlite_harness_report.json"
    DEPENDS ezc
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Running SQLite amalgamation full benchmark comparison (ezc vs reference compiler)"
)

if(SQLITE_AMALGAMATION_DIR AND EXISTS "${SQLITE_AMALGAMATION_DIR}/sqlite3.c")
    add_test(
        NAME SqliteAmalgamation_EzCompiler
        COMMAND ${Python3_EXECUTABLE} "${SQLITE_HARNESS_SCRIPT}"
            --ezc-bin "$<TARGET_FILE:ezc>"
            --sqlite-dir "${SQLITE_AMALGAMATION_DIR}"
            ${SQLITE_REF_ARGS}
            --opts O2
            --jobs 1,4
            --verify-determinism
            --iters 10000
            --trials 1
    )
    add_test(
        NAME SqliteAmalgamation_EzProtector
        COMMAND ${Python3_EXECUTABLE} "${SQLITE_HARNESS_SCRIPT}"
            --ezc-bin "$<TARGET_FILE:ezc>"
            --sqlite-dir "${SQLITE_AMALGAMATION_DIR}"
            ${SQLITE_REF_ARGS}
            --opts O2
            --jobs 1
            --skip-unprotected
            --protect-profiles light
            --iters 10000
            --trials 1
    )
endif()
