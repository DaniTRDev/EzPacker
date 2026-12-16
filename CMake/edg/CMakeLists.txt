cmake_minimum_required(VERSION 3.19)
project(edg_frontend LANGUAGES C CXX)

set(EDG_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(EDG_GEN_INC_DIR "${CMAKE_CURRENT_BINARY_DIR}/includes")
file(MAKE_DIRECTORY "${EDG_GEN_INC_DIR}")

# 1. Build mk_errinfo host tool to generate err_codes.h and err_data.h
add_executable(edg_mk_errinfo "${CMAKE_CURRENT_SOURCE_DIR}/util/mk_errinfo.c")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/util/mk_errinfo.c" PROPERTIES LANGUAGE CXX)
target_compile_features(edg_mk_errinfo PRIVATE cxx_std_14)
target_include_directories(edg_mk_errinfo PRIVATE "${EDG_SRC_DIR}" "${EDG_GEN_INC_DIR}")
target_compile_definitions(edg_mk_errinfo PRIVATE NATIVE_MULTIBYTE_CHARS_SUPPORTED_WITH_UNICODE=0)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(edg_mk_errinfo PRIVATE -x c++ -fno-exceptions -fno-rtti -w)
elseif(MSVC)
    target_compile_options(edg_mk_errinfo PRIVATE /TP /W0)
endif()

set(EDG_ERR_TXT_FILES
    "${EDG_SRC_DIR}/error_msg.txt"
    "${EDG_SRC_DIR}/error_tag.txt"
)
set(EDG_ERR_H_FILES
    "${EDG_GEN_INC_DIR}/err_codes.h"
    "${EDG_GEN_INC_DIR}/err_data.h"
)

add_custom_command(
    OUTPUT ${EDG_ERR_H_FILES}
    COMMAND edg_mk_errinfo ${EDG_ERR_TXT_FILES} ${EDG_ERR_H_FILES}
    DEPENDS edg_mk_errinfo ${EDG_ERR_TXT_FILES}
    COMMENT "[EDG] Generating err_codes.h and err_data.h"
)
add_custom_target(edg_error_info DEPENDS ${EDG_ERR_H_FILES})

# 2. Core EDG front-end sources (excluding standalone cfe.c, cfe_daemon.c, c_gen_be.c, cp_gen_be.c)
set(EDG_CORE_SOURCES
    attribute.c class_decl.c cmd_line.c const_ints.c
    debug.c decl_inits.c decl_spec.c declarator.c decls.c def_arg.c
    disambig.c error.c expr.c exprutil.c extasm.c fe_init.c fe_wrapup.c
    fixed_pt.c float_pt.c floating.c folding.c func_def.c host_envir.c
    ifc_modules.c il.c il_alloc.c il_read.c il_to_str.c il_walk.c
    il_write.c inline.c interpret.c layout.c lexical.c literals.c lookup.c
    lower_c99.c lower_eh.c lower_il.c lower_init.c lower_name.c macro.c
    mem_manage.c modules.c ms_attrib.c overload.c pch.c pragma.c preproc.c
    scope_stk.c src_seq.c statements.c symbol_ref.c symbol_tbl.c sys_predef.c
    target.c templates.c trans_copy.c trans_corresp.c trans_unit.c types.c
)

foreach(opt_file IN ITEMS
    ifc_map_functions.c ifc_map_functions_acc.c ifc_map_functions_dbg.c
    ifc_map_functions_mut.c ifc_map_functions_val.c ifc_modules_read.c
    ifc_modules_templ.c ifc_modules_write.c unicode_name_fsm.c)
    if(EXISTS "${EDG_SRC_DIR}/${opt_file}")
        list(APPEND EDG_CORE_SOURCES "${opt_file}")
    endif()
endforeach()

list(TRANSFORM EDG_CORE_SOURCES PREPEND "${EDG_SRC_DIR}/")

# 3. Build edg_frontend static library
add_library(edg_frontend STATIC ${EDG_CORE_SOURCES} ${EDG_ERR_H_FILES})
set_target_properties(edg_frontend PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_dependencies(edg_frontend edg_error_info)

set_source_files_properties(${EDG_CORE_SOURCES} PROPERTIES LANGUAGE CXX)
target_compile_features(edg_frontend PUBLIC cxx_std_14)

target_include_directories(edg_frontend PUBLIC
    "${EDG_SRC_DIR}"
    "${EDG_GEN_INC_DIR}"
)

target_compile_definitions(edg_frontend PUBLIC
    BACK_END_IS_C_GEN_BE=0
    BACK_END_IS_CP_GEN_BE=0
    DO_IL_LOWERING=1
    IA64_ABI=1
    LOWER_C99_IL=1
    NEED_IL_DISPLAY=0
    STANDALONE_UTILITY_PROGRAM=0
    MAKE_FRONT_END_CALLABLE=1
    CHECKING=0
    EXPENSIVE_CHECKING=0
    DEFAULT_MICROSOFT_MODE=0
    NATIVE_MULTIBYTE_CHARS_SUPPORTED_WITH_UNICODE=0
    INCLUDE_ADDITIONAL_TARGET_CONFIGURATION=0
    LAZY_INITIALIZATION_USES_WEAK_REFERENCES=1
    GNU_EXTENSIONS_ALLOWED=1
    CPPCLI_ENABLING_POSSIBLE=0
    USE_HOST_FP_CONVERSION_ROUTINES=0
)

target_compile_definitions(edg_mk_errinfo PRIVATE NATIVE_MULTIBYTE_CHARS_SUPPORTED_WITH_UNICODE=0)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(edg_frontend PRIVATE -x c++ -fno-exceptions -fno-rtti -w -include math.h)
elseif(MSVC)
    target_compile_options(edg_frontend PRIVATE /TP /bigobj /W0)
endif()
