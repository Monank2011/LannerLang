# Native self-hosted release pipeline

The native release pipeline assembles an executable from Lanner source, rather
than packaging the C++ production compiler:

1. Build the current C++ compiler as a temporary stage-0 seed/reference.
2. Use it to emit stage 1 from `selfhost/compiler.lan`.
3. Have stage 1 compile the Lanner compiler into stage 2, then stage 2 compile
   it into stage 3.
4. Require stage-2 and stage-3 LLVM to be byte-identical, pass the native CLI
   and 65-example self-host corpus plus the namespaced-module regression, and
   compile/run a smoke program.
5. Compile the Lanner-written AST, comptime, declaration, static-check and
   bounded body-check workers with the native stage-3 core; audit each executable
   for C++ runtime dependencies/symbols.
6. Copy the core and frontend workers into `dist-native` and write checksums.
   The resulting native executables are checked for detected C++ runtime
   dependencies and C++-specific symbols.

Run from the source root:

```sh
./tools/build_native_selfhost_release.sh
```

`LANNER_BUILD_DIR` selects the build tree, `LANNER_NATIVE_RELEASE_DIR` selects
where the isolated distribution is assembled, and `LANNER_BOOTSTRAP_CLANG`
selects the Clang executable.

## Important boundary

This removes the C++ production compiler implementation from the *assembled
native executable*, but it does not yet remove all C++ source from the overall
source/build workflow. C++ remains a temporary bootstrap seed and the
feature-complete reference implementation. The native implementation currently
covers a subset of the production language/CLI; it is not safe to replace the
full production `lanner` binary until broad semantic, diagnostic, backend,
ABI, target, and runtime parity passes. The linkage check is a regression
sentinel, not a proof of source-level self-hosting or feature parity.


## Native-seeded bootstrap (no C++ invoked)

Use the compiler core in this distribution as a seed for rebuilding the current native compiler subset from the Lanner sources:

```bash
LANNER_NATIVE_SEED=/path/to/bin/lanner-native-core \
  LANNER_NATIVE_BOOTSTRAP_DIR="$PWD/build-native-seeded" \
  bash tools/bootstrap_native_seed.sh
```

The seed bootstrap builds stage 1, builds stage 2 from stage-1-emitted LLVM, then builds stage 3 from stage-2-emitted LLVM and verifies the fixed point. It does not invoke CMake or the production C++ compiler. This is a seeded bootstrap of the native subset, not a claim that the full production compiler or all 4.0.0 features have moved to Lanner. The default production CMake build still includes C++ until the remaining parity work is completed.


## Frontend parity workers (12 October 2026)

The native launcher also exposes `--dump-ast`, `--dump-comptime`, `--dump-decls`,
`--check-static`, and `--check-bodies`. The first three use Lanner-written
frontend workers. The two check modes are deliberately scoped subsets. The
reference verification command is:

```sh
LANNER_REFERENCE=/path/to/production/lanner \
  LANNER_NATIVE_DRIVER="$PWD/tools/lanner-native-driver.sh" \
  LANNER_NATIVE_CORE=/path/to/native-core \
  LANNER_NATIVE_FRONTEND_DIR=/path/to/frontend-workers \
  bash tools/verify_native_frontend_workers.sh
```

On the current snapshot, lexer tokens, parser AST dumps, comptime dumps, and
public declaration dumps match the production reference on 388 source files per
mode (1,552 byte/output/exit-status comparisons, zero mismatches). The static
initializer gate passes 14 fixtures and the bounded function-body/borrow gate
passes 55 fixtures. The body checker covers local borrow conflicts, array/view
write protection, last-use release in its supported statement subset, and
disjoint struct-field paths. These tests prove only that bounded surface; they
do not make it equivalent to the full production semantic and ownership checker.

The native backend's struct storage sizing was fixed for floating-point fields
and covered by `tests/bootstrap/native_frontend/comptime_struct_float_array.lan`.
Stage-2/stage-3 LLVM equality on this compiler-source snapshot is SHA-256
`294f8f6e68897eb2234440f933893c31a2f311a452f1d812a4aaece2bebc2b5e`. The later body-checker and driver integration changes do not alter `selfhost/compiler.lan`, so they do not change the compiler-core fixed point.
