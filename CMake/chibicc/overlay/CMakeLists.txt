cmake_minimum_required(VERSION 3.27)
project(chibicc_frontend C)

set(CHIBICC_SOURCES
    tokenize.c
    preprocess.c
    parse.c
    type.c
    strings.c
    hashmap.c
    unicode.c
)

# Guard unnamed bitfield members (mem->name == NULL, e.g. musl struct timespec padding)
# in chibicc's get_struct_member() so member lookup never dereferences a NULL Token*.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/parse.c" _CHIBICC_PARSE_C)
string(FIND "${_CHIBICC_PARSE_C}" "if (!mem->name)\n      continue;" _HAS_UNNAMED_BF_FIX)
if (_HAS_UNNAMED_BF_FIX EQUAL -1)
    string(REPLACE
        "    // Regular struct member\n    if (mem->name->len == tok->len &&"
        "    // Regular struct member\n    if (!mem->name)\n      continue;\n    if (mem->name->len == tok->len &&"
        _CHIBICC_PARSE_C
        "${_CHIBICC_PARSE_C}"
    )
    file(WRITE "${CMAKE_CURRENT_SOURCE_DIR}/parse.c" "${_CHIBICC_PARSE_C}")
endif ()

add_library(chibicc_frontend STATIC ${CHIBICC_SOURCES})
set_target_properties(chibicc_frontend PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(chibicc_frontend PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/shims"
)

target_compile_features(chibicc_frontend PUBLIC c_std_11)

if (MSVC)
    target_compile_definitions(chibicc_frontend PUBLIC
        _CRT_SECURE_NO_WARNINGS
        _CRT_NONSTDC_NO_DEPRECATE
    )
    target_compile_options(chibicc_frontend PRIVATE
        /wd4018 /wd4244 /wd4267 /wd4996
    )
else ()
    target_compile_options(chibicc_frontend PRIVATE
        -Wno-switch -Wno-unused-parameter -Wno-sign-compare
    )
endif ()
