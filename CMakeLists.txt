cmake_minimum_required(VERSION 3.16)
project(Lanner LANGUAGES CXX VERSION 4.0.0)

# Lanner production C++ compiler.
#
# The compiler itself only needs a C++17 toolchain: it emits LLVM IR as text and
# shells out to Clang/LLVM 15 or newer for object/assembly/executable modes. Set
# LANNER_CLANG_EXECUTABLE to bake a default Clang path into the binary, or set
# LANNER_CLANG / LLVM_CC in the environment at run time. LANNER_RUNTIME_SOURCE
# bakes a default path to lanner_runtime.c (empty by default; the installers
# set LANNER_RUNTIME in the wrapper instead, so a relocated install keeps working).

option(LANNER_BUILD_TESTS "Build and register the smoke-test suite (ctest)" OFF)
set(LANNER_CLANG_EXECUTABLE "" CACHE STRING "Default Clang executable baked into the compiler (empty: use PATH or LANNER_CLANG)")
set(LANNER_RUNTIME_SOURCE "" CACHE STRING "Default lanner_runtime.c path baked into the compiler (empty: use LANNER_RUNTIME at run time)")

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(lanner
    src/main.cpp
    src/codegen/llvm_codegen.cpp
    src/comptime/comptime_eval.cpp
    src/diagnostics/diagnostic.cpp
    src/driver/compiler_driver.cpp
    src/driver/compiler_driver_game.cpp
    src/driver/compiler_driver_mobile.cpp
    src/driver/module_namespaces.cpp
    src/lexer/lexer.cpp
    src/parser/ast_dump.cpp
    src/parser/parser.cpp
    src/sema/comptime_dump.cpp
    src/sema/decl_dump.cpp
    src/sema/ownership_cfg.cpp
    src/sema/symbol_table.cpp
    src/sema/typechecker.cpp
)
target_include_directories(lanner PRIVATE src)

if(LANNER_CLANG_EXECUTABLE)
    target_compile_definitions(lanner PRIVATE LANNER_CLANG_EXECUTABLE="${LANNER_CLANG_EXECUTABLE}")
endif()
if(LANNER_RUNTIME_SOURCE)
    target_compile_definitions(lanner PRIVATE LANNER_RUNTIME_SOURCE="${LANNER_RUNTIME_SOURCE}")
endif()

# Windows PE binaries default to a 1 MiB stack reserve, too small for Lanner's deep
# recursive checking and emission passes (about 4-8 MiB; see the matching comment in
# src/driver/compiler_driver.cpp). Match the 64 MiB soft limit the driver raises on
# POSIX at run time. MSVC takes /STACK:bytes; MinGW/GNU-style linkers take --stack.
if(MSVC)
    target_link_options(lanner PRIVATE "/STACK:67108864")
elseif(WIN32)
    target_link_options(lanner PRIVATE "-Wl,--stack,67108864")
endif()
# POSIX systems size the stack at run time (the driver raises the soft limit to
# 64 MiB itself; see src/main.cpp), so no extra link options are needed there.

include(GNUInstallDirs)
install(TARGETS lanner RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES src/runtime/lanner_runtime.c DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/lanner/runtime)
install(DIRECTORY examples DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/lanner)

if(LANNER_BUILD_TESTS)
    enable_testing()
    # Portable CMake-script smoke suite: runs the freshly built compiler over the
    # examples corpus (usage, --check, --emit-llvm, a negative case, and a full
    # compile+run when a Clang 15+ toolchain is available). See tests/smoke/.
    add_test(
        NAME lanner_smoke_suite
        COMMAND "${CMAKE_COMMAND}"
            -DLANNER_EXE=$<TARGET_FILE:lanner>
            -DLANNER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DLANNER_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/lanner-smoke-work
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke/lanner_smoke.cmake
    )
endif()
