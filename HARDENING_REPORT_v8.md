# LannerLang 4.0.0 — Hardening Report (v8)

Scope: audited the whole C++ frontend (`src/`), the C runtime, and the generated-IR
safety story; fixed every confirmed bug; verified with the project's own fixture
corpus, an ASan/UBSan sweep of all 900+ `.lan` files in all six frontend modes,
1,180 fuzz runs, and end-to-end native execution of generated code.

## Confirmed bugs found and fixed

1. **Stack-overflow segfault on deeply nested expressions (6 sites).**
   `1+1+1...` (~6,000 terms) or `((((1))))` (~30,000 parens) crashed the compiler
   with SIGSEGV in the recursive-descent parser, the call-graph walker in
   `checkProgram`, `checkExpr`, the AST dumper, the comptime evaluator, and
   `emitExpr` in codegen. Every recursive walker now carries a depth counter
   (parser: 2048, walkers: 4096, comptime: 2048, AST dump budget: 8192 — all far
   above human-written code, far below the 8 MiB stack limit) and reports a
   located `expression nesting is too deep` diagnostic instead of crashing.
   Files: `parser.{hpp,cpp}`, `typechecker.{hpp,cpp}`, `ast_dump.cpp`,
   `comptime_eval.{hpp,cpp}`, `llvm_codegen.{hpp,cpp}`.

2. **Useless crash on out-of-range float literals.** `x = 1e999` escaped as
   `error: stod` with no source location. Both the codegen path and the comptime
   evaluator now emit `floating-point literal '1e999' is out of range` with the
   real line/column. Files: `llvm_codegen.cpp`, `comptime_eval.cpp`.

3. **Digit-separator mis-lexing.** `1_` lexed as `1` plus identifier `_`;
   `1__0` as `1` + `__0`; `1_e3` as `1` + `_e3`; `0xFF_x` as `0xFF` + `_x` —
   producing confusing downstream parse errors instead of one clean lex error.
   A separator is now only a separator when a digit follows, and a number
   immediately followed by identifier characters is rejected at the lexer with
   `unexpected character in number literal` (same policy as Rust/Zig).
   File: `lexer.cpp`.

4. **Oversized shift counts were LLVM poison (undefined behavior).**
   `x << 40` on i32 emitted `shl i32 1, 40` — poison in LLVM IR, UB in C, and
   the optimizer may do anything with it downstream. For a memory-safe language
   this is unacceptable: shifts whose count cannot be proven `< bit width` now
   trap at runtime with `lanner: shift count exceeds integer bit width`
   (mirroring the existing div-by-zero trap; provably-safe constant counts skip
   the check, so `-O` codegen stays fast). File: `llvm_codegen.cpp`.

## Audited and found already sound (no change needed)

- **Bounds checking**: dynamic and fixed arrays trap on out-of-range indices
  (constant OOB is caught at compile time; runtime checks are `ult`-based so
  negative indices fail closed). Verified by execution.
- **Division**: zero divisor and `MIN / -1` trap with a defined message.
- **Arena/buffer growth**: capacity-doubling has explicit `SIZE_MAX/2` overflow
  guards; `mul.with.overflow` is used for element-size math.
- **Runtime C code**: no `strcpy`/`sprintf`/`gets` into fixed buffers; the
  regex engine validates patterns before matching; `__lanner_parse_f64_range`
  handles the >64-byte path via heap with proper cleanup.
- **Lexer**: NUL bytes and no-progress scans are handled (documented in-code);
  CRLF, tabs-for-indent, and unterminated strings all produce clean errors.

## Verification

- Full rebuild with the project's own `tools/build_reference_oracle.sh` (g++ 14, C++17): OK.
- Whole-corpus sweep (915 files × 6 modes) under AddressSanitizer + UBSan: **0 findings**.
- Mutation + grammar-aware fuzzing (1,180 runs, truncation/byte-flip/splice/random token soup): **0 crashes, 0 hangs**.
- Fixture suite: identical results to the pre-fix baseline (338 pass / 21 known by-design rejections, all documented in the repo's pass notes) — **zero regressions**.
- End-to-end native execution of generated IR (object code + runtime linked): `aggregate.lan` returns 42; loop/sum/optional program prints 45, 42, `done` and exits 45; shift-trap and both bounds-trap programs abort with the correct message and non-zero exit.

## Notes for your performance goal

The backend is a textual-LLVM-IR emitter that hands off to clang, so your
optimization ceiling is whatever LLVM does with the IR — the IR it emits is
already in good shape (`inbounds` GEPs, `llvm.expect` on checks, overflow-checked
growth in one shared outlined path). The new shift guard uses the same
prove-then-check pattern as the bounds checker, so hot loops with constant
shifts pay nothing. One thing you may want to revisit: integer `+ - *` on
signed types wraps silently (two's complement) rather than trapping — Zig
traps by default. That's a language-design decision, not a bug, so I didn't
change the semantics; say the word if you want checked arithmetic.

SHA256SUMS.txt has been regenerated to match the fixed sources.
