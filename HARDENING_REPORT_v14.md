# LannerLang 4.0.0 hardened-v14

## What changed

Oracle (src/sema/typechecker.cpp, src/parser/parser.cpp):
- checkBinaryOp types the right operand of `+` once, with the left operand's type as context. The old
  raw-pointer probe typed it with no context, so literal-only subtrees such as `(17 % 3)` fell back to i32.
- Dynamic array literals adopt the declared element type.
- `as` is a level between binary and unary operators (new parseCast), so `-x as T` is `(-x) as T`.

Native (selfhost/compiler.lan, selfhost/frontend/bodycheck.lan):
- The same three behaviors. The body checker drops the rule that kept dynamic-array literal items at
  their default type.
- An arithmetic-only right operand, and an arithmetic-only left operand, keep the expected integer type
  (llvmArithNameTree). Calls, indexing, members, casts and comparisons clear it.
- A top-level `as` in a unary tail splits off first.

Carried forward from v13: saturating float-to-int casts, the push element-type check, unannotated
slices, u64 printing, the pop trap message, located diagnostics, NUL-byte rejection, void main.

## Repairs and benchmark added after the first candidate

- Teaching diagnostic for untyped integer bindings (oracle: typechecker.cpp, native: bodycheck.lan).
  Verified on the shapes `total += big`, `total = big`, `total = total + big`; valid literal-only and
  declared-type controls compile unchanged. Every example keeps its exit code (93/93 compared on the native build).
- Ownership error messages rewritten in plain language on both frontends. Wording only: exit codes unchanged.
- Benchmarks (Benchmarks.md; harness distributed separately): five kernels. All binaries agree on the checksum. Lanner, C++, Rust
  and Zig are within noise on three kernels; on push_sum C++ was 2.1 to 2.6 times slower than the others
  (cause not established).

## Safety fix and ownership fuzzing (4.0.0 release)

- Reassignment hole: `v = xs[0:1]; xs = []i64.new(); print(v[0])` was accepted by both checkers. The view
  then read replaced storage, and the value changed between runs. Fixed in the oracle (assignment path) and
  the native body checker (bodyRejectReassignWhileBorrowed). Valid programs that finish with the view first
  still compile, which the examples confirm (93 of 93 unchanged exit codes).
- Ownership fuzzing (fuzz/ownership, 150 programs): 54 accepted and 96 rejected, with the two checkers
  agreeing on every program. Accepted programs ran clean under ASan and UBSan with output equal to the oracle.
- Limits of the sanitizer evidence: ASan finds heap and array errors in safe code, which allocates through the
  system allocator. A raw-pointer probe was not reliably detected in this pipeline. Stack writes that the
  optimizer removes are invisible to it. "Clean under sanitizers" therefore covers the safe subset tested here,
  not unsafe code.

## Raw-pointer repair and backend removal (4.0.0 release)

- Native raw-pointer indexing was wrong: `p[i]` on a `*T` read byte `i` instead of element `i` (the string
  byte lowering was reused). `258` read through `p[1]` gave `1` where the oracle gives `9`. Reads now scale by
  the pointee type, and writes convert the index like other element addresses. Pointees the compiler does not
  lower (anything other than 8/16/32/64-bit integers) are refused.
- Native build with the repair: 10 raw-pointer probes match the oracle; the three check-heavy kernels compile
  natively in checked and unchecked forms, and their checksums match the reference.
- Custom backend removed (selfhost/backend). The default compile never loaded it; the removal is for
  maintenance and to make LLVM the only backend.
- Gates on the repaired build: bootstrap (seed reproduces, fixed point identical, self-host 81/81); DDC PASS
  (clang and g++ oracles both reproduce the seed and agree on 121/121); crash fuzz 0 of 220; examples 93/93
  exit codes unchanged.

## Trap output and the rustc comparison (4.0.0 release)

- A failed runtime check trapped with buffered stdout still unflushed, so already-printed output was lost when
  stdout was not a terminal. The runtime now installs a SIGILL handler that flushes stdout, then re-raises the
  signal. The exit status is unchanged. The handler is not async-signal-safe in general, but it only runs from
  a trap raised in user code, not inside a libc call.
- Open: an out-of-range slice still stops without its own diagnostic (code-generation change).
- Ownership against rustc: 200 matched programs, no accept/reject disagreement among Lanner (native and oracle)
  and rustc. Scope is limited to the fragment in fuzz/rust-compare. Not a proof of Rust-level safety.

## Final verification (4.0.0 release)

- Trust root: tools/verify_seed_ddc.sh PASS, with a clang and a g++ oracle built from the shipped source.
  Both reproduce the seed byte for byte and agree with the native core on 121 of 121 corpus programs.
- Acceptance: 466 programs (Rust comparison, ownership fuzzer, examples, reference probes). The native checker
  matches the shipped oracle on every program except the documented exclusions (eight examples: FFI, freestanding,
  game and NNUE).
- Benchmark kit rerun: the generated LLVM IR of all five kernels is byte-identical to the previous compiler's.

## Verification (this release)

- Native-seeded bootstrap (tools/bootstrap_native_seed.sh): passed. Stage 2 and stage 3 LLVM IR are
  byte-identical (e09d0578…). Native self-host corpus: 81 passed, 0 failed.
- Seed trust root (tools/verify_seed_ddc.sh): PASS. The clang-built and g++-built oracles each reproduce
  the seed IR byte-for-byte and agree with the native core on 121/121 corpus programs.
- Examples (93): exit codes identical to v13 for all 93. Where both builds run successfully, output matches
  the oracle. Where both reject, they reject with the same exit code. The three game_* examples fail
  natively, as they did in v13: they are documented bootstrap-scope exclusions.
- Differential fuzz (64 cases, 8 per integer type, seed 2024): 64/64 agree with the oracle and the
  expected value. The previous build failed 4 of these.
- Literal and nested-literal probes (lit/, lit2/, leak/, reg/): every program matches the oracle, or both
  reject with the same exit code.
- Crash fuzz (220 mutated examples, native --check): 0 crashes, 0 hangs, 0 internal messages.
  Rejections carry located diagnostics.
- Oracle-only changes: all 93 examples produce the same output on the new oracle and the previous one.

## Known issues (not fixed in this release)

1. Worker stack overflow, outside the supported entry point. GLM's crash dump (a SIGSEGV in
   lanner-check-bodies, stack-region fault) comes from running that worker directly, not through the
   core or the driver. I could not reproduce it through any supported path, and I could not recover a
   stack trace: the dump has no matching symbols. Tested through the driver under an 8 MB stack: operator
   chains to 4000 terms, nested calls to 400 levels, nested unary operators to 700 levels, and parenthesis
   nests to the parser's limit (about 380). Deeper inputs get a located "expression nesting is too deep"
   error from the parser or the checker. Remaining risk: an input shape not covered above could overflow a
   worker run outside the core. Planned: a worker-side guard calibrated per node kind, plus a regression
   test built from the crash dump's input once it is recovered.
2. Native diagnostics are generic in many cases ("expression type rule violated"). Outcomes match the
   oracle. Messages do not, and native often omits the location.
3. Untyped integer bindings stay i32. `total = 0` followed by `total += big` (i64) is rejected. This is
   the most common beginner trap. Planned: a teaching diagnostic in 4.0.x, and inference from the first
   typed use in a later release.
4. Ownership errors still read like borrow-checker messages ("cannot mutate while an overlapping borrow
   is active"). Simplifying the memory model is a design change, not part of this release.
5. No performance claims. Lanner has not been benchmarked against C, C++, Rust or Zig in this release.
6. Windows is not verified.
7. game_full, game_graphics, game_opengl: bootstrap-scope exclusions (windowing and OpenGL runtime).
