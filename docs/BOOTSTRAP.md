# LannerLang 4.0.0 bootstrap status

## Supported bootstrap paths

Lanner has a Lanner-written compiler subset that can recursively rebuild itself from a trusted native stage-0 seed. The supported seed-based command is:

```sh
./bootstrap.sh
```

The bootstrap kit includes `.bootstrap/lanner-native-core`. Clang/LLVM is used to assemble Lanner-generated LLVM; this is an external toolchain dependency, not a C++ implementation of the compiler.

The native bootstrap verifies that stage-2 and stage-3 LLVM output is byte-identical, audits the generated native core for detected C++ runtime dependencies, runs native toolchain checks, and executes the supported example corpus.

For the C++ production compiler, configure and run its regression suite with:

```sh
cmake -S . -B build -DLANNER_BUILD_TESTS=ON
cmake --build build -j2
ctest --test-dir build --output-on-failure
```

## Current ownership boundary

The optional C++ HIR/SSA backend and its generated-C++ stage bridge have been removed. The production compiler still uses C++ for the authoritative lexer/parser, full typechecker and ownership rules, comptime evaluator, production LLVM code generator, diagnostics, driver, and mobile/game project generation. These components are not replaced merely because the bounded Lanner compiler reaches a recursive fixed point.

The Lanner-written frontend modules under `selfhost/frontend/` have differential gates against the production frontend. The current function-body checker covers a bounded subset and does not provide full flow-sensitive ownership/borrow analysis or full production diagnostics. The native launcher can turn emitted LLVM into objects, assembly, executables, and run programs, but it explicitly rejects unsupported project-generator modes.

## Verification entry points

```sh
tools/verify_selfhost.sh
tools/verify_selfhost_native_llvm.sh
tools/verify_selfhost_native_cli.sh
tools/verify_selfhost_typed_frontend.sh
tools/verify_native_selfhost.sh
tools/verify_bootstrap_release.sh
tools/verify_legacy_hir_retired.sh
```

## Release criterion

Full C++ removal is not complete until the authoritative Lanner-written compiler implements the entire supported production language/toolchain surface, differential acceptance/diagnostic/runtime tests pass, and a clean production release build no longer compiles or links the C++ compiler implementation. External Clang/LLVM and the separately hosted runtime can remain dependencies. The repository must not delete still-authoritative C++ code before those replacements exist.
