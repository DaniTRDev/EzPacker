# Regression guard: ensure target-agnostic EzMir/src contains no hardcoded target/ABI literals.
file(GLOB_RECURSE EZMIR_SOURCES "${CMAKE_CURRENT_LIST_DIR}/../EzMir/src/*.cpp")

set(_violations "")
foreach(_file ${EZMIR_SOURCES})
    file(STRINGS "${_file}" _lines)
    foreach(_line ${_lines})
        string(STRIP "${_line}" _trimmed)
        if(_trimmed MATCHES "^(//|/\\*|\\*)")
            continue()
        endif()
        if(_trimmed MATCHES "\"(Win64|SysV_AMD64|x86_64|riscv64)\"")
            list(APPEND _violations "${_file}: ${_trimmed}")
        endif()
    endforeach()
endforeach()

if(_violations)
    list(JOIN _violations "\n  " _msg)
    message(FATAL_ERROR "[TargetAbstractionLint] Forbidden target/ABI literals in EzMir/src:\n  ${_msg}")
endif()

message(STATUS "[TargetAbstractionLint] PASS (0 violations in EzMir/src)")
