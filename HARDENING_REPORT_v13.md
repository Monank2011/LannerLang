# Hardening report v13 (bug-fix pass over v12)

Nine parity/safety defects reported against v12 were fixed. Both frontends changed
together for every item; the trust root was regenerated and re-verified.

## 1. Float->int casts are UB at optimized levels (HIGH)
- Root cause: casts emitted raw `fptosi`/`fptoui`, which is poison for NaN or
  out-of-range values; `-fast`/`-superfast` builds folded it to garbage (a leaked
  address in the repro).
- Fix: every float->int cast lowers through `llvm.fptosi.sat.*` / `llvm.fptoui.sat.*`
  (NaN -> 0, clamps to the destination range, Rust `as` semantics). Intrinsic
  declarations are emitted in the module preamble.
- Files: `src/codegen/llvm_codegen.cpp` (Cast emission + preamble),
  `selfhost/compiler.lan` (`llvmNative3Cast` float branch + `emitNativeLLVM3` preamble).
- Result: `1e30/-1e30/NaN/3.9/-3.9 as i64` print `9223372036854775807`,
  `-9223372036854775808`, `0`, `3`, `-3` identically on both sides at -raw, -fast
  and -superfast.

## 2. push() treated i32 as a wildcard element type (MED-HIGH, both frontends)
- Root cause: the contextual-literal weakening in `TypeChecker::compatible()`
  (oracle) and `compatibleType()` (native exprcheck) applied to ANY type named
  i32/f64, including a typed variable's type, so `v: i32` silently entered `[]u32`
  (and any assignment `u: u32 = v`). The native codegen additionally ignored
  element signedness, so `[]u32.push(i32)` ran with the wrong value.
- Fix: literal-derived default types are now marked (`TypeNode::isUntypedLiteral`
  in the oracle; flag bit 128 in the native) and only marked types adopt another
  numeric type. Bindings created from inferred literals strip the marker, so
  `x = 5` yields a real i32. The core's push path types the argument against the
  element type (width and signedness). Messages: `expected u32, got i32` on the
  pushed value, identical on both sides.
- Files: `src/parser/ast.hpp`, `src/sema/typechecker.cpp`,
  `selfhost/frontend/exprcheck.lan`, `selfhost/frontend/bodycheck.lan`,
  `selfhost/compiler.lan` (push emission).

## 2b. Oracle accepted `u: u32 = v` with `v: i32` (oracle-only)
- Same root cause and fix as item 2; the assignment now fails with
  `Type error at 3:15: expected u32, got i32`, byte-identical to the native.

## 3. Literal-only expressions rejected by native (MED, parity)
- Root cause: the native emitter never propagated an expected integer type into
  parenthesized / unary-negated / literal-only arithmetic subtrees (`r: i8 = (2 ^ 5)`,
  `r: i8 = -(2)`, `-(2) & c`), so they defaulted to i32 and failed the store check.
- Fix: `llvmNative3ExprAsTypeInt` keeps the expected type live during evaluation;
  the binary-operator path mirrors the oracle exactly (an arithmetic-like LEFT
  operand is typed with the expected type, the RIGHT with the left's), and every
  immediate-creation site adopts the live type with a range check. All typed
  positions (declarations, assignments, returns, call arguments, array/struct
  literals, Optional/Result payloads) route through it.
- Result: `2^5`->7, `-(2)`->-2, `-(2) & c`->12, `(2) + c`->14 agree on both sides;
  `200 + 100`/`128` for i8 are rejected by both (literal does not fit).

## 4. Unannotated slice bindings failed in native codegen (MED)
- Root cause: `xs[0:2]` and `xs[a:b]` share the `Name[field: value]` syntax with
  struct literals; when the name was not a struct the core gave up instead of
  trying slice lowering, so `v = xs[0:2]` died with an opaque codegen failure.
- Fix: the core falls through to slice lowering when no struct of that name exists
  (`llvmNative3ExprImpl` struct-literal branch); the body checker rewrites such a
  node in place into a slice when the name resolves to an array/View local, so the
  checker either accepts the slice or rejects with a located diagnostic.
- Result: `v = xs[0:2]` prints 2 on both sides; `xs[a:b]` with i64 bounds is
  rejected with `expected usize, got i64` on both sides (previously the oracle said
  "unknown struct 'xs'" and the native "unknown struct in function-body initializer").

## 5. Native printed u64 >= 2^63 as negative (MED)
- Root cause: the native print path always used the signed `%ld` format for
  64-bit integers.
- Fix: `print()` selects `%lu` for unsigned 64-bit values (matching the oracle's
  `__lanner_print_u64`); narrower unsigned integers still zero-extend first.
  `printInt` stays signed on both sides by design.

## 6. pop() on an empty array trapped silently (LOW)
- Root cause: the pop bounds branch called `@llvm.trap()` directly, without the
  panic message an out-of-range index prints.
- Fix: it now calls `lanner_panic(@.lanner.msg.bounds)` first; both sides print
  `lanner: index out of bounds` and trap identically.

## 7. Diagnostics (LOW)
- `y: i64 = x` (i32): both sides now report `Type error at L:C: expected i64, got i32`
  (native bodycheck assignment path).
- Slice bounds with i64/u64/i32 variables: `expected usize, got T` (usize rule
  enforced in both checkers).
- The full AST dump that preceded every native semantic error came from the parse
  gate reusing the dump worker; `parse_dump.lan` now prints the dump only in real
  `--dump-ast` mode and validates silently as the parse gate.

## 8. Stale dist-native/MANIFEST.txt (LOW)
- Regenerated from the rebuilt binaries (sha256-prefix + bytes + path table);
  `dist-native/SHA256SUMS` regenerated as well.

## 9. Oracle truncated strings at an embedded NUL (LOW)
- The oracle now rejects any NUL byte in the source with
  `lanner: source contains a NUL byte` (exit 1), the same first line the native
  core prints. Checked in `CompilerDriver::run` right after loading the source.

## Additional fix found during verification
- Native void `main():` was linked as `define void @main()`, so the process exited
  with an undefined status (observed 2/3/6/7) while the oracle exited 0. The core
  now emits a void main as `i32 @main` whose returns exit 0, matching the oracle's
  generated wrapper. (Found by the differential matrix: identical stdout, garbage
  exit codes.)

## Verification
- Trust root: selfhost/compiler.lan changed, so the seed was regenerated through
  the seeded stages; stage-2 and stage-3 IR are byte-identical and the new seed
  reproduces itself (pinned in bootstrap/seed/SEED.sha256).
- Bootstrap gate: all 37 runtime-backed example runs PASS; devops_script exits 20
  on BOTH sides in this sandbox (the documented v12 environment exception; the pin
  of 42 was validated in the original environment).
- Example sweep (tools/sweep_against_oracle.sh): 91 AGREE; the only disagreements
  are game_full and game_graphics, the documented bootstrap-scope exclusions.
- DDC (tools/verify_seed_ddc.sh): the clang-built and g++-built oracles both
  reproduce the seed IR byte-for-byte and agree with the native core on 121/121
  corpus programs.
- Differential fuzz (fuzz/run_diff.py, 105 programs over casts, literal-only
  expressions, push/pop, slices, u64 printing, cross-type assignments, traps):
  105/105 AGREE, 0 NATIVE_DIFF, 0 BOTH_WRONG. -raw and -fast agree with each other.
- Literal-type matrix (184 programs, 8 integer types x 23 literal-only forms):
  identical stdout and exit codes on both sides (both reject the same
  does-not-fit cases).
- Negative corpus (tests/data): no new crashes, hangs, or "internal" messages.
- AST dump parity spot-check: `--dump-ast` byte-identical on views/arrays and the
  checker sources themselves.

## Known gaps carried over from v12
- Loop nesting limit 12, on-host Windows execution, and the worker stack-limit
  note remain as documented in HARDENING_REPORT_v12.md.
