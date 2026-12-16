# Lanner-written frontend (4.0.0, in progress)

The goal is a frontend (lexer, parser, typechecker, comptime) written in Lanner that is
**semantically identical** to the C++ one in `src/`. Parity is enforced by differential testing:
both implementations dump the same canonical text and `tools/verify_selfhost_frontend.sh`
requires byte-identical output over every `.lan` file in the repository.

| Stage | Status | Gate |
|---|---|---|
| Lexer (`token.lan`, `lexer.lan`, `lex_dump.lan`) | **parity reached**: identical tokens, positions and error messages | `lanner FILE --dump-tokens` vs `lex_dump.lan` |
| Parser / AST (`ast.lan`, `parser.lan`, `parse_dump.lan`) | **parity reached**: identical AST, positions (including the C++ parser's column quirks) and parse-error text | `lanner FILE --dump-ast` vs `parse_dump.lan` |
| Comptime evaluator (`comptime.lan`, `comptime_dump.lan`, `text.lan`) | **parity reached**: identical values (floats compared by exact IEEE bits), `[N]T` size results and error messages | `lanner FILE --dump-comptime` vs `comptime_dump.lan` |
| Typechecker, declaration level (`decls.lan`, `decls_dump.lan`) | **parity reached**: identical resolved types, sorted-order first-error behaviour and messages for duplicates, unknown types, generics arity, `[N]T` sizes, extern ABI types and static declarations | `lanner FILE --dump-decls` vs `decls_dump.lan` |
| Static initializer expressions (`exprcheck.lan`, `staticcheck_dump.lan`) | **first semantic slice implemented**: contextual numeric literals, scalar operators/casts, integer range checking, atomics, raw-pointer `null`, fixed-array element/count checks, struct fields and function-pointer compatibility | `tools/verify_selfhost_static_initializers.sh` compares pass/fail against production `--check` |
| Simple function bodies (`bodycheck.lan`, `bodycheck_dump.lan`) | **restricted semantic slice implemented**: local/parameter resolution, typed initializers and reassignments, selected scalar expressions and calls, return compatibility, boolean `if`/`while` conditions, integer range loops, array/View collection iteration, struct/array literals, field/index reads and writes, array/View/`EditView` slicing with integer-bound checks, fixed-array count/index/slice-bound checks, `View` versus `EditView` write restrictions, enum-qualified values, basic all-branches-return analysis, and unreachable-statement rejection | `tools/verify_native_frontend_workers.sh` compares pass/fail against production `--check` |
| Local borrow/liveness slice in body checker | **first bounded borrow pass implemented**: tracks local `&`/`&mut` references and `View`/`EditView` bindings; rejects overlapping shared/exclusive borrow conflicts and writes through live shared views; allows exclusive-view writes; uses conservative index/slice overlap, distinguishes disjoint struct fields, and releases tracked borrows after last use in the supported statement subset | `tools/verify_native_frontend_workers.sh` |
| Move/use-after-move tracking (Pass 8) | **bounded ownership pass implemented**: tracks moved locals for supported non-copy values; checks reads after move, terminal moved bindings, owning call arguments, local/projection assignment, return, struct/array literal construction, `push`, active-borrow conflicts, and source-order propagation through `if`/loops. Whole-value moves of reference/View-bearing aggregates remain fail-closed until nested origins are tracked | `tools/verify_selfhost_function_bodies.sh`; `tools/verify_selfhost_move_tracking.sh` pins one known C++ acceptance defect |
| Borrow-origin / escape analysis (Pass 9, 59, 60, 61, 62) | **bounded pass implemented**: resolves direct borrowed aliases, slices, address-of, parameter-tied calls and supported conditional return joins. Pass 60 added stable `while`/`for` loop joins; Pass 61 adds explicit `break` and `continue` facts; Pass 62 permits loop-local View reinitialization only when every write preserves the same loop-entry borrowed-formal origin. Owner-changing rebinding, unrelated scalar writes, nested loops, guards, and general loop-carried state remain PARTIAL. Divergent direct return origins reject. This is not full lifetime analysis | `tools/verify_selfhost_borrow_origins.sh`; `tools/verify_bodycheck_loop_alias_invariant_pass62.sh`; `tools/verify_native_cli_loop_alias_invariant_pass62.sh` |
| Common builtin expression semantics | The body checker recognizes `print`, `printInt`, `writeStdout`, `writeRaw`, `writeIntRaw`, `writeByteRaw`, `stringLen`, `getEnv`, `readFile`, and `parseF64`, validating arity and argument/result types. It also resolves comptime scalar constants and enum variants, and infers explicitly typed empty dynamic arrays and optional fixed-array context | `tools/verify_selfhost_function_bodies.sh` and the native semantic-worker gate; `tools/verify_native_driver.sh` checks 60 examples as expected passes and preserves 5 known production-parity rejections |
| Full expression and statement typechecker, ownership/borrows | still remaining; syntax/inference gaps, path-sensitive control-flow/data-flow, origin propagation through fields/arrays/result variants/calls and nested aggregates, scope-exact lifetime analysis, byte-identical diagnostics, and authoritative production semantics are not covered by the restricted body pass | |
| Codegen, driver | still C++ (`src/`) | |

The AST is a flat, index-addressed node table (see the slot map at the top of `ast.lan`); parse errors are recorded in the parser state (first error wins) instead of thrown.
Diagnostics that embed names and numbers are built with the `Text` buffer (`text.lan`), which the typechecker port reuses.

`decls.lan` ports `TypeChecker::registerTopLevel` and what it calls. Two behaviours are easy to get wrong and are pinned by
`tests/data/decls/`: the C++ keeps structs, enums, functions and statics in `std::map`s, so the **first error is reported in
name-sorted order per kind** (structs, then enums, then functions, then statics), not source order; and statics are declared
into the comptime symbol table as they are checked, so a later `[N]T` size naming an earlier static is `'N' is not a comptime
value`, not `Unknown identifier`. The C++ side of the gate is `TypeChecker::checkDeclarations` (the real code path, stopped
before expression checking) behind `--dump-decls`.
Run the gate: `LANNER=build/lanner tools/verify_selfhost_frontend.sh`. The current native function-body gate contains 55 fixtures (including 10 new borrow/liveness and field-overlap cases); it establishes acceptance parity only for this bounded subset. The new borrow tracking is deliberately not a replacement for production-wide move/lifetime/data-flow analysis.
Input path for the Lanner tools is the `LANNER_SELFHOST_INPUT` environment variable.

`token.lan` is generated from the `TokenType` list in `src/lexer/token.hpp`; keep the order identical.

## Language friction found while writing the frontend (all removed in 4.0.0)

| Friction | Fix |
|---|---|
| No `pop()` on arrays | `xs.pop()` (copy elements; traps when empty) |
| `push` rejected through a struct field | `lx.tokens.push(t)` works for owned and `&mut` structs |
| `fn`, `packed`, `threadLocal` unusable as names | soft keywords |
| One flat namespace across imports | `import "lexer.lan" as lex` |
| `48 + v % 10` rejected (literal on the left) | literal adopts the right operand's type |
| `void` return type mandatory | optional |
| A `comptime` constant could be used by value only once per function | fixed (4.0.0 compiler bug) |

Still true: arrays are move-only structs (read fields in place: `lx.tokens[i].line`), comments are `#`, and parse
errors are recorded in the parser state instead of thrown.


## Static initializer type-checking slice

`exprcheck.lan` is a separate semantic pass so declaration-dump parity retains its original contract. `staticcheck_dump.lan` runs declaration validation, then checks types of constant static initializers against their declared types. The first regression corpus covers numeric context, unary/binary operations, casts, `Atomic[T]` literal initialization, raw-pointer `null`, fixed arrays, struct fields, and function-pointer signatures.

Run `tools/verify_selfhost_static_initializers.sh` to compile the Lanner-written checker with the production compiler and compare its accept/reject decisions with the full production `--check` path. Run `tools/verify_selfhost_function_bodies.sh` for the restricted function-body pass, including simple `if`/`while` blocks and integer range loops with loop-control validation. These gates compare acceptance, not byte-identical diagnostics. The body pass deliberately skips any function containing a statement or expression outside its advertised subset; skipped code is not considered checked. Pass 62 extends the narrower loop return-origin summary: one pre-existing local View may be reinitialized inside a top-level while/for loop only when each whole-binding write resolves to the same borrowed-formal origin established at loop entry. Returns inside that verified loop resolve aliases against the loop-entry boundary. This is an invariant-preserving subset, not general loop-carried dataflow; owner changes, unrelated scalar writes, nested loops, branch-local declarations, guards, and mutations that cannot be resolved remain explicitly PARTIAL.

The native toolchain driver’s `--check` mode chains the native core check with the Lanner-written declaration/static/body workers on import-expanded source. The runtime corpus still compiles/runs 65/65 examples, but five are currently rejected by both production and native `--check` (`ref_forward`, `integ`, `view_methods`, `view_empty`, `comptime_bool`); the driver verification records 60 expected accepts plus these 5 known parity rejects. The body pass remains deliberately bounded: general flow/data-flow analysis, complete ownership/borrow semantics, byte-identical diagnostics, the production code generator/ABI/toolchain driver, and project generators remain open.


## Native backend regression

`tests/bootstrap/native_frontend/comptime_struct_float_array.lan` exercises multiple integer and floating-point comptime declarations. The native LLVM backend must compute a nonzero, ABI-aligned size for dynamic-array elements whose struct contains an `f64` field. The parity verifier includes this fixture explicitly.


## Typechecker port: roadmap, measured (October 2026)

`tools/measure_body_coverage.sh` reports how many function bodies the Lanner-written checker really
checks. A function counts as checked only if it passes the syntax gate **and** inference never meets
a construct it cannot model (`ev.bodyUnsupported`, fail-closed: such a function is skipped and any
error found in it is discarded). Goal: skipped == 0.

| Milestone | Adds | Repo-wide checked | `selfhost/compiler.lan` |
|---|---|---|---|
| baseline (pass 6) | | 70.1% | 129 / 218 |
| M1 (done) | pure queries: `len/isEmpty/capacity` on arrays, `len` on `View`, string `len/contains/startsWith/endsWith/find/equalsIgnoreCase`; `allocAligned/deallocAligned`; `parseF64` accepts `&[]u8`; generated list of compiler-known builtins (`builtins.lan`, `tools/gen_selfhost_builtins.sh`) that fail closed | 79.9% | 165 / 218 |
| M2 (done) | `push/pop/reserve`: arity, element type, fixed arrays, const owners, `&mut` receivers, field chains, conflicts with live borrows/views. Fail-closed: pushing an existing non-copy value (a move), unusual receivers and element types are skipped | 93.3% | 214 / 218 |
| M3 (done for the compiler's own source) | `unsafe` blocks (depth tracking, no new scope), raw-pointer indexing and writes, `Args.count/at`, numeric literal on the left adopts the right operand's type, references transparent in value contexts (`v = v + 1` for `v: &mut i64`), reads of borrowed non-copy values rejected, calls through unsafe function pointers, and a sound subset of `push(moved_value)` (declared locally, never used again, no enclosing loop re-running it) | 93.9% | **218 / 218, 0 skipped, 0 rejected** |
| M3b | still skipped repo-wide: 72 functions by the syntax gate (other methods and namespaced calls such as `free`, `trap`, atomics, threads; arrow guards; `Ok/Err`; `is` match; arena allocation) and 10 by inference | | |
| M3c (Pass 9) | direct borrowed-alias/return-origin checks, conservative nested aggregate scan, parameter-tied return validation, local comptime scope and shadowing; three native checker false accepts closed | **94.0%** | **218 / 218** |
| M4 (Pass 10, bounded ABI slice) | `BACKEND_ABI 2` node-indexed type IDs with resolved/unresolved/non-value states, deterministic dump, and authoritative completeness flag | 94.0% body-check coverage; body coverage remains bounded | `selfhost/backend/typed_dump.lan` |
| M5 (Pass 11, static-expression types) | ABI 2 now records supported static initializer expression types, including nested literals, operators, casts, arrays, structs, pointer `null`, `Atomic`, and function addresses; parent nodes remain unresolved if a child is unresolved | Static expression fixture is fully resolved; unsupported body constructs remain explicit unknowns | `tools/verify_backend_abi2.sh`, `tests/bootstrap/backend_abi/valid_complete.lan` |

Of the 413 functions skipped at baseline, 138 were blocked only by pure queries, 335 by queries plus
`push/pop/reserve`, and 373 by those plus guards and other methods.

Gates for M1 (all pass): `verify_selfhost_function_bodies.sh` (+9 fixtures), `verify_selfhost_frontend.sh`
(396 files, 0 mismatches), `verify_selfhost_static_initializers.sh`, and a three-way differential over
394 repository files (C++ vs previous checker vs this one): 0 new false rejects, 2 newly correct rejects
(`native_selfhost/integ.lan` and `ref_forward.lan` mix `i64` with `usize`, which C++ also rejects).

### Known defects in the production C++ checker (found while porting; not replicated)

* The declared type of a local initialised from a **method-call result** is not checked, and the local
  silently takes the call's type: `n: i32 = xs.len()` is accepted and `n` is `usize` afterwards
  (`s: string = xs.len()` is accepted too). Plain identifiers and function calls are checked correctly.
  The Lanner checker rejects these declarations. Expect differential mismatches until C++ is fixed.
* `string == string` compiles but compares identity, not content (`getEnv("X") == "custom"` is false
  when they are equal). Use `.equals()`. This should be a compile error or a content comparison.
* `push`/`pop`/`reserve` through a **shared** `&[]T` parameter is accepted (the field form `s.items.push` through `&S` is correctly rejected). The Lanner checker rejects the identifier form.
* Moving an outer variable inside a loop is not detected: `p = P[...]` before a `while`, then `ps.push(p)` in the body, is accepted by C++ although `p` is moved on every iteration (the same push followed by a use is rejected). The Lanner checker skips this case.
* A function parameter named `entry` makes the C++ backend emit invalid LLVM IR (it collides with the `entry:` block label), so the program fails to compile. Rename the parameter.
* v3 (3.0.0) accepts an index write while a `View` over the same array is live; 4.0.0 rejects it.

