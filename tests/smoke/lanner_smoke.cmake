# Lanner smoke-test suite (CMake script mode; registered by CMakeLists.txt).
#
# Invoked as: cmake -DLANNER_EXE=<compiler> -DLANNER_SOURCE_DIR=<repo> -DLANNER_WORK_DIR=<tmp> -P lanner_smoke.cmake
#
# Checks (all run the freshly built production compiler):
#   1. usage      -- `lanner --help` exits 0 and prints usage; no args exits 2 with usage.
#   2. check      -- `--check` accepts a representative set of examples.
#   3. emit-llvm  -- `--emit-llvm` produces IR containing a define.
#   4. negative   -- `--check` rejects a known-invalid example (borrow_escape.lan).
#   5. run        -- (only when a Clang/LLVM 15+ is available) build and run
#                    hello.lan, expecting "Hello, LANNER!" and exit 0.
# Any failed check exits with a fatal error so ctest reports the suite as failed.

if(NOT DEFINED LANNER_EXE OR NOT DEFINED LANNER_SOURCE_DIR)
    message(FATAL_ERROR "lanner_smoke.cmake requires -DLANNER_EXE=<compiler> -DLANNER_SOURCE_DIR=<repo>")
endif()
if(NOT DEFINED LANNER_WORK_DIR)
    set(LANNER_WORK_DIR "${CMAKE_CURRENT_LIST_DIR}/../smoke-work")
endif()
file(MAKE_DIRECTORY "${LANNER_WORK_DIR}")

set(lanner_failed_checks "")

function(lanner_record result name detail)
    if(result)
        message(STATUS "PASS ${name}")
    else()
        message(STATUS "FAIL ${name}: ${detail}")
        list(APPEND lanner_failed_checks "${name}")
        set(lanner_failed_checks "${lanner_failed_checks}" PARENT_SCOPE)
    endif()
endfunction()

# 1. usage ----------------------------------------------------------------------
execute_process(COMMAND "${LANNER_EXE}" --help RESULT_VARIABLE rc_help OUTPUT_VARIABLE out_help ERROR_VARIABLE err_help)
if(rc_help EQUAL 0 AND (out_help MATCHES "usage" OR err_help MATCHES "usage"))
    lanner_record(TRUE "usage/help" "")
else()
    lanner_record(FALSE "usage/help" "exit=${rc_help} out=${out_help} err=${err_help}")
endif()
execute_process(COMMAND "${LANNER_EXE}" RESULT_VARIABLE rc_bare ERROR_VARIABLE err_bare)
if(NOT rc_bare EQUAL 0 AND err_bare MATCHES "usage")
    lanner_record(TRUE "usage/no-args" "")
else()
    lanner_record(FALSE "usage/no-args" "exit=${rc_bare} err=${err_bare}")
endif()

# 2. --check over a representative example set ----------------------------------
set(check_examples
    hello
    clock
    aggregate
    comptime_fixed_array
    compound_assign
    deref_method_call
    guard_loop_control
    static_function_pointer
    function_pointer_calls
    range_loops
    memory_ownership
    push_struct_literals
    scalar_reference
)
set(check_failures "")
foreach(name IN LISTS check_examples)
    set(file "${LANNER_SOURCE_DIR}/examples/${name}.lan")
    if(NOT EXISTS "${file}")
        list(APPEND check_failures "${name}: example file missing")
        continue()
    endif()
    execute_process(COMMAND "${LANNER_EXE}" "${file}" --check RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(NOT rc EQUAL 0)
        list(APPEND check_failures "${name}: exit=${rc}")
    endif()
endforeach()
if(check_failures STREQUAL "")
    lanner_record(TRUE "check/examples (${check_examples})" "")
else()
    lanner_record(FALSE "check/examples" "${check_failures}")
endif()

# 3. --emit-llvm -----------------------------------------------------------------
set(hello "${LANNER_SOURCE_DIR}/examples/hello.lan")
execute_process(COMMAND "${LANNER_EXE}" "${hello}" --emit-llvm RESULT_VARIABLE rc OUTPUT_VARIABLE ir ERROR_VARIABLE err_ir)
if(rc EQUAL 0 AND ir MATCHES "define")
    lanner_record(TRUE "emit-llvm/hello" "")
else()
    lanner_record(FALSE "emit-llvm/hello" "exit=${rc} err=${err_ir}")
endif()

# 4. negative: a known-invalid program must be rejected ---------------------------
set(bad "${LANNER_SOURCE_DIR}/examples/borrow_escape.lan")
execute_process(COMMAND "${LANNER_EXE}" "${bad}" --check RESULT_VARIABLE rc_bad OUTPUT_QUIET ERROR_QUIET)
if(NOT rc_bad EQUAL 0)
    lanner_record(TRUE "check/negative-borrow-escape" "")
else()
    lanner_record(FALSE "check/negative-borrow-escape" "borrow_escape.lan unexpectedly passed --check (exit 0)")
endif()

# 5. build + run hello.lan when a Clang/LLVM 15+ toolchain is available ------------
set(clang "")
find_program(LANNER_SMOKE_CLANG NAMES clang HINTS ENV PATH)
if(LANNER_SMOKE_CLANG)
    execute_process(COMMAND "${LANNER_SMOKE_CLANG}" --version OUTPUT_VARIABLE clang_ver ERROR_QUIET)
    if(clang_ver MATCHES "version ([0-9]+)")
        if(CMAKE_MATCH_1 GREATER_EQUAL 15)
            set(clang "${LANNER_SMOKE_CLANG}")
        endif()
    endif()
endif()
if(NOT clang)
    message(STATUS "SKIP run/hello (no Clang/LLVM 15+ on PATH; install one to enable the full-build check)")
else()
    set(hello_exe "${LANNER_WORK_DIR}/hello")
    if(WIN32)
        set(hello_exe "${hello_exe}.exe")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env "LANNER_RUNTIME=${LANNER_SOURCE_DIR}/src/runtime/lanner_runtime.c"
                "${LANNER_EXE}" "${hello}" -o "${hello_exe}"
        RESULT_VARIABLE rc_build OUTPUT_QUIET ERROR_VARIABLE err_build)
    if(NOT rc_build EQUAL 0)
        lanner_record(FALSE "run/hello" "build exit=${rc_build} err=${err_build}")
    else()
        execute_process(COMMAND "${hello_exe}" RESULT_VARIABLE rc_run OUTPUT_VARIABLE run_out ERROR_QUIET)
        if(rc_run EQUAL 0 AND run_out MATCHES "Hello, LANNER!")
            lanner_record(TRUE "run/hello" "")
        else()
            lanner_record(FALSE "run/hello" "exit=${rc_run} out=${run_out}")
        endif()
    endif()
endif()

if(lanner_failed_checks)
    message(FATAL_ERROR "lanner smoke suite failed: ${lanner_failed_checks}")
endif()
message(STATUS "lanner smoke suite: all checks passed")
