# Lanner-native production workflow migration

**Status: incremental; not fully self-hosted.** This file is the ownership map for removing C++ compiler implementation from the shipped compile path without breaking the seed bootstrap.

## Current ownership boundary

| Workflow/component | Lanner-written path | Status |
|---|---|---|
| Recursive compiler bootstrap for the supported subset | `selfhost/compiler.lan` + native LLVM lowering | Stage 2 and stage 3 are byte-identical in the current verification run |
| Import graph expansion and namespace rewriting | `selfhost/module_loader.lan` | Native CLI `--expand-imports`; differential check against C++ reference |
| Token dump and lexer error formatting | `selfhost/frontend/lex_dump.lan` | Native CLI `--dump-tokens`; differential check against C++ reference |
| Full lexer/parser used by default production build | `src/lexer/lexer.cpp`, `src/parser/parser.cpp` | C++ remains authoritative; Lanner-native diagnostic workers now match the reference dump modes across the repository corpus |
| Full comptime and declaration/type/ownership checking | `src/comptime/comptime_eval.cpp`, `src/sema/typechecker.cpp` | Lanner comptime/declaration dump workers now match canonical reference output across the repository corpus; full semantic/ownership authority remains C++ |
| LLVM generation | `src/codegen/llvm_codegen.cpp` | C++ remains authoritative for the production language surface |
| CLI dispatch, target/toolchain selection, link/run, project generation | `src/driver/*.cpp`, `src/main.cpp` | A Lanner-core + Clang native launcher now provides LLVM/object/assembly/link/run and Lanner frontend-worker modes; project generation and default production CLI remain C++ |

## Migration sequence

1. Keep stage 0 as a temporary seed and differential oracle. Verify stage 1 -> 2 -> 3 fixed-point equality after every change.
2. Migrate leaf workflows with stable input/output contracts first. Each native path must match the reference on valid inputs, malformed inputs, exit status, stderr/stdout, and `-o` behavior.
3. Resolve module import aliasing and declaration isolation before integrating the large Lanner-written parser/comptime/typechecker graphs into the compiler hot path. A trial AST-dump integration passed a small comparison but caused self-host compilation time to regress enough to stall the CLI gate; it was removed rather than accepted as a bootstrap regression.
4. Port build orchestration into a Lanner-written driver with explicit toolchain capability probes and robust process/exit-code handling. Keep C++ as test oracle only, not a production dispatcher.
5. Replace production semantic analysis and ownership rules, then code generation/ABI/target lowering and platform generators. Maintain broad differential acceptance, diagnostic, codegen, and runtime tests throughout.
6. Only declare removal complete when a clean release build does not compile/link the production C++ compiler sources, while external Clang/LLVM and the hosted runtime are explicit external dependencies.

## Native-only distribution lane added

`tools/build_native_selfhost_release.sh` builds the C++ implementation only as a temporary stage-0 seed/reference, verifies stage 1 -> stage 2 -> stage 3, checks native CLI parity and the Lanner self-host corpus, then assembles `native-release/bin/lanner` from stage 3 alone. `tools/verify_native_no_cpp_linkage.sh` rejects detected C++ runtime dependencies and obvious C++ runtime symbols in that shipped executable.

This is a meaningful packaging boundary, not complete removal from the source/build workflow. The source tree still contains the C++ production implementation, and a clean build still needs it as the stage-0 seed. The native-only compiler does not yet implement the full production language/driver feature set, so it must not silently replace the default `lanner` build. See `docs/NATIVE_SELFHOST_RELEASE.md` for the exact scope and command.

## Current verification commands

```sh
LANNER_BUILD_DIR=build ./tools/verify_selfhost_native_llvm.sh
LANNER_BUILD_DIR=build ./tools/verify_selfhost_native_cli.sh
```

The first verifies the native recursive fixed point and probes; the second verifies the current CLI subset against the C++ reference. Neither, alone or together, proves that the whole production compiler is self-hosted.


## Additional native-driver work in the 2026-10-11 pass

- Added a Lanner-native `Shell.run(string) -> i32` lowering to libc `system()`.
  Exit codes are normalized to the same convention used by the hosted runtime:
  ordinary exit codes are returned directly, signaled commands return 128 + the
  signal number, and `system()` failures return -1. The native CLI verification
  compiles and executes a program whose child command exits 7 and checks that the
  generated program also exits 7.
- Added `tools/lanner-native-driver.sh`, a toolchain-only shell launcher around
  the Lanner-generated core. It requests LLVM from the native core and delegates
  object generation, assembly, linking, target selection, and execution to Clang.
  It does not invoke the C++ compiler or implement language semantics. The
  launcher deliberately rejects Web/mobile/game project-generation flags because
  those generators have not been migrated.
- Added `tools/verify_native_driver.sh` and a CTest gate for native `--check`,
  LLVM output, object output, assembly output, executable linking, `--run`, a host
  target triple, and fail-closed unsupported project options. The current targeted
  run passed all 7 groups.

This advances the **native toolchain workflow**, not complete feature parity.
The source build still compiles the C++ implementation as a stage-0 seed, and the
Lanner-native semantic/backend pipeline remains a supported subset rather than a
replacement for every production type, ownership rule, diagnostic, ABI, target,
and generator path. Do not mark the full C++ removal criterion as complete.



## Native-seeded bootstrap without C++ (11 October 2026)

`tools/bootstrap_native_seed.sh` now provides a no-C++ bootstrap route when an existing Lanner-native core is supplied as stage 0. Run it from the source tree with:

```bash
LANNER_NATIVE_SEED=/path/to/bin/lanner-native-core \
  LANNER_NATIVE_BOOTSTRAP_DIR="$PWD/build-native-seeded" \
  bash tools/bootstrap_native_seed.sh
```

The seed builds stage 1, stage 1 emits stage-2 LLVM, Clang builds stage 2, and stage 2 emits stage-3 LLVM. The script requires stage-2 and stage-3 LLVM to match byte-for-byte, checks the native core for C++ runtime dependencies, runs the 8-group native toolchain gate, and smoke-tests the result. The stage-2/stage-3 fixed-point SHA-256 observed in this pass is `9831dd6acd3a994a3c4a130df06311f7aebd1e1ac718dc1aa6fb0fc593d19ead`.

The seed-based bootstrap command passed in this environment. Separately, `tools/verify_native_selfhost.sh` passed all 65 native examples using the generated stage-3 compiler as `LANNERC`, without using the C++ compiler. These results demonstrate the native subset can rebuild from a previously built native seed. They do not eliminate the C++ production sources, change the default CMake build, or establish complete language/CLI parity. The C++ compiler remains useful as a reference for differential tests until parity is complete.


## Native Lanner front-end worker integration (12 October 2026)

The native launcher now exposes five standalone Lanner-written front-end/checking workers:
`--dump-ast`, `--dump-comptime`, `--dump-decls`, `--check-static`, and `--check-bodies`.
`bootstrap.sh` compiles them with the freshly generated native stage-3 compiler and Clang, audits each executable for C++ runtime dependencies/symbols, installs them under `dist-native/bin/frontend`, and updates `SHA256SUMS`.

The production-reference differential gate is `tools/verify_native_frontend_workers.sh`. On the current source snapshot, lexer, AST, comptime and declaration-dump modes match byte-for-byte on all 378 `.lan` files in the tree (1,512 mode/file comparisons, zero mismatches). It also passes the struct-with-f64 dynamic-array regression and compares 14 static-initializer fixtures plus 45 bounded function-body fixtures against the production checker's acceptance behavior. The native body worker is intentionally a bounded checker, not yet a replacement for the whole production typechecker.

A native backend bug found by the comptime worker was fixed: `llvmStructByteSize` now handles `f32`/`f64` fields using target storage size and alignment. Previously a struct containing an `f64` could report a zero-byte size, causing an illegal-instruction/segfault when a dynamic array of such structs grew. The permanent regression is `tests/bootstrap/native_frontend/comptime_struct_float_array.lan`.

The fixed-point hash for this compiler-source snapshot is `294f8f6e68897eb2234440f933893c31a2f311a452f1d812a4aaece2bebc2b5e`. A bounded local-borrow pass was added to `selfhost/frontend/bodycheck.lan`: it tracks local references and views, rejects conflicting borrows and writes to overlapping places while a shared view is live, permits writes through an exclusive `EditView`, distinguishes disjoint struct fields, and expires tracked borrows after their last syntactic use in the supported statement subset. Eight new fixtures cover these decisions. The full production typechecker, complete ownership/borrow analysis, complete ABI/backend, and game/web/mobile project-generation pipeline remain C++-owned. The default production CMake build has not been switched to the subset.


## Integrated native semantic-check lane (12 October 2026)

The installed native driver's `--check` mode now runs the native core check, expands imports using the native module loader, and then applies the Lanner-written declaration/static-initializer/function-body checker to the flattened source. It preserves `OK: input accepted` on success and returns the checker failure status and diagnostics on rejection. `tools/verify_native_driver.sh` checks the self-host compiler source, valid/invalid builtin calls, and all 65 native example programs. The current gate passes 8/8 groups and reports 65/65 example checks accepted.

The function-body checker has explicit rules for common I/O/text/file builtins (`print`, `printInt`, `writeStdout`, `writeRaw`, `writeIntRaw`, `writeByteRaw`, `stringLen`, `getEnv`, `readFile`, and `parseF64`), comptime scalar constants, enum variants, explicitly typed empty arrays, and optional fixed-array arguments. Four negative builtin fixtures ensure bad argument types/arities are rejected even when the core checker alone accepts them. The production-reference function-body suite and static-initializer suite both pass. This integration is intentionally still bounded: unsupported body expressions/control-flow forms are skipped by the worker, so it must not yet be presented as complete production semantic parity.
