# **Lanner 4.0.0 Bootstrap**

Lanner contains a Lanner-written compiler track and recursive self-hosting verification.

## **Production path**

```text
Lanner source
    |
    v
C++ bootstrap compiler
    |
    v
LLVM IR
    |
    v
Clang/LLVM
    |
    v
Native executable
```

## **Native self-hosting**

The Lanner-written compiler is located under **`selfhost/`**.

The native LLVM self-hosting verifier compiles the Lanner-written compiler through the Lanner compiler and compares the resulting stages.

The validated production path reaches a **byte-identical stage-2/stage-3 fixed point**.

## **Production C++ build**

The production C++ compiler under `src/` builds with CMake and any C++17 toolchain (it does not link against LLVM; it shells out to Clang 15+ for object, assembly, and executable modes):

```sh
cmake -S . -B build -DLANNER_BUILD_TESTS=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

`LANNER_CLANG_EXECUTABLE` bakes a default Clang into the binary at configure time; `LANNER_RUNTIME_SOURCE` can bake the hosted runtime path. The native seeded bootstrap (`bootstrap.sh`) remains the preferred release path and does not use the C++ compiler.

## **Retired legacy HIR**

The optional C++ HIR/SSA backend and generated-C++ bootstrap were retired during the 4.0.0 migration cleanup. The production C++ frontend/backend remain until native feature parity is established. The Lanner-written seeded bootstrap is the preferred self-host path.

## **Verification tools**

Important scripts include:

```text
tools/verify_selfhost.sh
tools/verify_selfhost_native_llvm.sh
tools/verify_selfhost_native_cli.sh
tools/verify_selfhost_typed_frontend.sh
tools/verify_native_selfhost.sh
tools/verify_llvm_compat.sh
tools/verify_native_readfile_failure.sh
```

LLVM toolchain selection is available through **`LANNER_CLANG`** and **`LLVM_CC`**.


## **Current bootstrap boundary**

The recursive native bootstrap is a **supported-subset fixed point**, not a claim that the entire 1.0 compiler is self-hosted. The full production compiler remains implemented in C++ for the authoritative lexer, parser, typechecker, comptime evaluator, native LLVM code generator, command-line/toolchain driver, and mobile/game project generators. The old optional HIR backend is no longer part of the tree.

The Lanner-written compiler currently does not cover the Step 2-7 runtime namespaces (Web, backend/cloud, ML/AI, Mobile, Game, and DevOps) or the complete systems/unsafe/toolchain surface.


## **Self-hosted frontend (4.0.0)**

`selfhost/frontend/` holds a frontend written in Lanner that is being brought to exact parity with the C++ one.
The **lexer, parser and comptime evaluator are complete**: `tools/verify_selfhost_frontend.sh` compares them with the C++ lexer,
parser and evaluator (`lanner FILE --dump-tokens` / `--dump-ast` / `--dump-comptime` / `--dump-decls`) over every `.lan` file in the repository, including
deliberate lexing-, parse- and comptime-error cases, and requires byte-identical output (tokens, AST, positions,
comptime values down to exact IEEE float bits, and error messages). Files that import others are compared after
`--expand-imports`, so the whole flattened frontend is parsed by both implementations.
The **declaration-level typechecker** (top-level registration, struct/enum/function-signature/static validation, type and
generics validation, `[N]T` size resolution, extern ABI checks) is also at byte-identical parity via `--dump-decls`.
The Lanner-written frontend has two additional, explicitly bounded semantic passes. Static-initializer typing covers contextual scalar literals with integer range checks, operator/cast rules, `Atomic[T]`, raw-pointer `null`, fixed-array element/count checks, struct fields, and function-pointer compatibility. The restricted function-body pass checks parameter/local names, typed local initialization and reassignment, selected scalar expressions and direct named calls, return compatibility, boolean `if`/`while` conditions, integer range-bound types, read-only loop variables, `break`/`continue` placement, struct/array literals, field/index reads and writes, array/View iteration, fixed-array counts and index bounds, bounded array/View/EditView slicing with integer and fixed-array-bound validation, `View` versus `EditView` mutation restrictions, enum-qualified values, basic all-branches-return behavior, and unreachable statements. Pass 54 adds a bounded moved-state fixed point for supported `while`/`for` bodies and ensures condition-expression ownership effects are reevaluated on each while backedge; convergence failure is rejected rather than accepted. Complete slice semantics, full expression/method coverage, complete data-flow, and ownership/borrow analysis remain unsupported by this pass. `tools/verify_selfhost_static_initializers.sh` and `tools/verify_selfhost_function_bodies.sh` compare accept/reject behavior against the production `--check` path. The body pass skips functions with unsupported syntax instead of claiming to have checked them. The current function-body gate contains 70 fixtures (21 valid, 49 invalid). These tests establish bounded acceptance parity, not complete semantic or diagnostic parity.

The latest native LLVM continuation includes a Lanner-written import loader (`selfhost/module_loader.lan`) which resolves relative and absolute paths, tracks already-loaded modules, detects import cycles, and rewrites alias-qualified names without changing strings, comments, member fields, or enum variants. `selfhost/module_loader_dump.lan` exposes its expanded output for differential testing; expansion of the compiler and several frontend roots is byte-identical to the production C++ driver's output. The native compiler's `main` now uses this loader directly rather than requiring the C++ driver to flatten its input first. Its native entry point receives `argc`/`argv`, implements `Args.count()` and `Args.at()`, and accepts a positional input path plus `--help` while preserving `LANNER_SELFHOST_INPUT` for test/bootstrap use. The native LLVM backend also places fixed temporary stack slots in a dedicated one-time prologue block, preventing a loop from repeatedly growing the native stack at Clang's default optimization level. Native lowering fixes include string-element array indexing, content-based string equality, floating unary negation, range-loop `continue` targets, and restoration of moved/drop bookkeeping after terminating `if` arms. Full command-line/toolchain handling, complete expression/statement and ownership/borrow checking, the authoritative production pipeline, and runtime namespace generators remain C++.
See `selfhost/frontend/README.md` and `docs/BOOTSTRAP_PROGRESS_2026-10.md` for the updated verified status and the remaining milestones.


## One-command bootstrap release gate

Run `tools/verify_bootstrap_release.sh` (optionally with a work directory argument). It runs, in order: the source manifest; C++ reference oracle builds with clang and g++; the trust-root DDC check; the native driver; the native self-host corpus; the native linkage check; frontend worker parity; the native-vs-oracle sweep over examples; and the bootstrap scope check. Every step must pass. The source drop does not include a CMake or CTest tree, so the script does not configure one. The gates verify the documented bootstrap subset; they do not certify complete production self-hosting.

## Native-only bootstrap (no C++ compiler)

For the seeded Lanner-native compiler path, see [`docs/NATIVE_BOOTSTRAP.md`](docs/NATIVE_BOOTSTRAP.md). The self-host bootstrap kit provides `.bootstrap/lanner-native-core`, so `./bootstrap.sh` rebuilds stages 1–3 without invoking C++ and verifies the stage-2/stage-3 fixed point plus the native example corpus. CMake users can use `-DLANNER_NATIVE_ONLY=ON`; that mode configures with `LANGUAGES NONE` and does not build the production C++ target.

This native-only route is currently a verified supported-subset compiler. The regular production CMake build remains C++-based until the Lanner implementation reaches full feature parity; deleting the C++ implementation before the outstanding semantics, backend, and driver work is ported would break existing 4.0.0 features.
