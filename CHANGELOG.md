## 4.0.0

- Zero-initialized statics (native track): a `static mut` of an integer scalar or a fixed-size array of integers may now omit its initializer (`static mut TTK: [524288]u64`). The parser accepts the missing `=`, the declaration checker admits the form only for mutable integer scalars/arrays, and the native LLVM emitter emits `zeroinitializer` storage, which the linker places in .bss. This removes the last reason to link a C object for large shared mutable tables (LazySMP transposition tables): multi-megabyte tables need no giant literal in source (previously a 3 MB literal exhausted small-RAM build hosts and forced the tt.c workaround) and cost no binary size. Immutable statics, non-integer element types, and thread-local statics still require an initializer.
- Version strings (core `--version`/usage, driver usage, `VERSION`, handbook title) updated to 4.0.0; handbook §10.1 documents the new form with its rationale.
- The retired C++ production frontend (`src/`) is unchanged and does not accept initializer-less statics; the native self-hosted track is the production path.

## 4.0.0 (release)

- Installer fixes (release readiness): `tools/install.sh` was unusable from the release package: it looked for the compiler
  one directory above the package root (`../bin/lanner`), and installed only the driver script without `lanner-native-core`,
  the `bin/frontend` workers, or `share/lanner/runtime`, so every installed mode failed. It now installs the complete native
  toolchain from the package, reuses a system Clang/LLVM 15+ (or downloads the pinned LLVM 23.1.2, checksum-verified, into the
  prefix), writes a `lanner` wrapper and a `lanner-uninstall` command, manages PATH rustup-style, and smoke-compiles
  `examples/hello.lan`. New options: `--system`, `-y`, `--no-modify-path`, `--no-llvm`, `--llvm-archive FILE`, `--help`.
- `tools/package-release.sh` now ships `install.sh` (executable, at the package root) and a generated `README.txt` inside the
  tarball, and regenerates the package `SHA256SUMS` over every file in the package. Without this, `lanner-install` and the
  documented `./install.sh` quick start could not work at all.
- The C++ production build files were missing from the source drop while README, CONTRIBUTING, docs/INSTALL.md and
  `tools/install-from-source-g++.sh` all documented `cmake -S . -B build`. Restored: `CMakeLists.txt` (C++17, MSVC/MinGW stack
  reserve, `LANNER_CLANG_EXECUTABLE` / `LANNER_RUNTIME_SOURCE` options, install rules) plus a portable CTest smoke suite under
  `tests/smoke/` (usage, example corpus `--check`, `--emit-llvm`, a negative case, and a full build+run when Clang 15+ exists).
  Bootstrap.md documents the production C++ build again.
- `tools/install-from-source-g++.sh` now builds from a local tree with `LANNER_SOURCE_DIR` (no clone needed), installs the
  hosted runtime under `share/lanner/runtime`, the examples, a `lanner` wrapper that supplies the runtime and Clang discovery,
  and a `lanner-uninstall` command; it verifies the freshly built compiler before and after install.
- Native driver (`tools/lanner-native-driver.sh`, shipped as `bin/lanner`): Clang is now required only by the IR-emitting and
  linking modes (`--emit-llvm`, `--emit-object`, `--emit-asm`, executable builds, `--run`, `--script`). `--help`, `--version`,
  `--check`, the dump/check-static/check-bodies workers and `--expand-imports` work on machines without a Clang install.
  Previously `lanner --help` exited 127 with "Clang is required".
- `packaging/python/lanner_installer.py`: Windows ZIP extraction now gets the same unsafe-path rejection the Linux tar path
  had; the release tag is stripped of one optional leading `v` (not `lstrip`); a missing installer in the package produces a
  clear message instead of a traceback; `-y`, `--no-llvm` and `--no-modify-path` are forwarded to the in-package installer.
- `tools/install.ps1` honors the `LANNER_PREFIX` environment variable passed by the pip bootstrapper (it previously always
  installed to `%USERPROFILE%\.lanner` while reporting a different path to the user).
- `docs/release/README.md` and `docs/INSTALL.md` now describe the real package layout and the working install paths; the
  Windows quick start no longer points at a non-existent `%LOCALAPPDATA%` location.
- Root `SHA256SUMS.txt` regenerated: it now also covers two `tests/bootstrap/function_body` fixtures that were missing from
  the manifest, plus the restored build files. Verified with `tools/verify_sha256sums.sh` (1053 files).

- Oracle and native code generator: a read-only file open or read failure in `readFile` prints
  `lanner: readFile could not open or read the file` before stopping. Exit status is unchanged (illegal-instruction trap, 132).
- Oracle and native code generator: an out-of-range slice prints `lanner: slice out of range` before stopping. Exit status is unchanged.
- Native parser: `as` binds looser than unary operators, as in the oracle. `-x as i64` is `(-x) as i64`, and `*p as u64`
  is `(*p) as u64`. Before, the native parser grouped these as `-(x as i64)` and `(*(p as u64))`.
- Native parser: zero-size and negative fixed-array sizes are no longer rejected at parse time. The checker rejects them
  with the same message in every position, as the oracle does.
- Native static checker: `~` on an unsuffixed literal takes the contextual type, so `static W: i64 = ~3` is accepted, as in the oracle.
- Native checker, found by differential fuzzing against the oracle (three to four false accepts fixed):
  a bare `return` in a function returning `&void` is rejected, as in the oracle; `void` is only void when it has no
  reference, array, optional or raw-pointer flag. A cast to a reference or other non-allowlisted type is rejected,
  using the oracle's allowlist for non-pointer casts. A typed local's annotation is validated, so an unknown name
  in an array size is rejected; comptime constants declared earlier in the body are visible to that check. Arithmetic with a concrete operand keeps that operand's type, so `return x + 1`
  with `x: i32` cannot satisfy a `u8` return; only all-literal arithmetic takes its type from context.
- Native checker: a direct `&place` expression is not read through where a value is expected. `y: u64 = &s` and
  `return &s` (with a `u64` result) are rejected, as in the oracle. A reference-typed name is still read through.
- Known limitation: the native checker is bounded. It reports some valid programs as incomplete and rejects them
  (for example `take ... is Ok(...)` guards, some method calls, and reassigning a reference). The oracle accepts
  these. Use the oracle, or rewrite the code, until the native checker covers those forms.
- Gate corrections: `valid_owner_rebind_with_view` and `valid_scalar_rebind_with_reference` were labelled valid but both the oracle
  and the native checker reject them (a view or reference is used after its owner is replaced); renamed to `bad_*`.
  `bad_mixed_width_arithmetic` was valid code; rewritten as `(3 as i32) * (4 as i64)`, which both reject.
  Three function-body gate cases pointed at files that moved to `examples/oracle_rejected/`; repointed, and the gate now fails on a missing fixture.
- Release gate: `tools/verify_bootstrap_release.sh` runs manifest, oracle, DDC, driver, self-host, linkage, frontend parity, sweep and scope
  checks in order. `Bootstrap.md` no longer claims a CMake/CTest build, which the source drop does not contain.
- Verified: `bootstrap.sh` passes; DDC passes with clang and g++ oracles; native driver 9/9; self-host 81/81; frontend worker parity
  901/901 for lexer, parser, comptime and declarations; bounded semantic gates pass; native-vs-oracle sweep agrees on every
  in-scope example; bootstrap scope passes.
- Environment note: `devops_script.lan` needs `cmake` on PATH; without it the example exits 20.

- Native checker: a struct field that holds a reference is refused when read as an owned value in a value context,
  as the oracle does. Before, the checker accepted it and the code generator then refused the program.
  The native checker and the oracle now agree on every program except the documented exclusions (FFI, freestanding,
  game and NNUE examples).
- The oracle narrows the call-argument borrow rule to explicit `&x` / `&mut x` arguments; reborrows of references
  already held are not new accesses. This fixed a rejection of the native compiler's own source found by DDC.
- Reference-typed struct fields in value contexts remain a usability gap: they must be borrowed (`&h`) rather than read
  as values. Rust reads them with `*h.r`; Lanner does not yet have that syntax.


- Borrow fixes in both the oracle and the native checker:
  - A write through a `&mut` holder (`m = 2`) counts as a use of that holder, so a shared access before the write while the holder is still used is rejected (rustc rejects the same programs).
  - A call argument that borrows an owner (`f(&x)`) conflicts with a live `&mut` of that owner.
  - A field access reads its base's type without the whole-owner borrow test, so `&mut p.x` and `&mut p.y` stay disjoint. A let-bound `&mut p.x` records the field place, not the whole owner.
- Verified: 466 programs (Rust comparison, ownership fuzzer, examples, reference probes). The native checker changed on three programs, all now rejected as rustc requires. It differs from the oracle only on the documented exclusions (FFI, freestanding, game, NNUE examples) and on `g3_struct_ref_by_borrow.lan`, which the native checker accepts and its code generator refuses (fail closed; no output is produced).
- Struct fields that hold a reference: reading one as a plain value is rejected by both the oracle and the native checker, so
  the native checker no longer accepts a shape that code generation then refuses. The language has no `*h.r` syntax yet;
  borrow the field (`&h.r`) instead. This is a usability gap, not a soundness gap.
- Oracle: the reference binary now raises its soft stack limit to 64 MB at startup on Linux and macOS (best effort).
  Before, a 200,000-term expression chain segfaulted the oracle; it now gets the same "expression nesting is too deep"
  rejection as the native compiler. Stack use is unchanged for ordinary programs.
- Runtime, POSIX stdin: `while Stdin.hasInput():` never ended on piped input, because end of input was reported as
  readable and `Stdin.readLine()` then returned empty lines forever. `hasInput` and `readLine` now share one runtime buffer:
  end of input is reported as no input, bytes already read are never hidden, and a line of any length comes back whole
  (the old 4095-byte cut split long lines into two). Throughput: 2 million lines read in 29 ms, against 36 ms for C `fgets`.
  The Windows path is unchanged and not tested here.
- Documented: `Stdin.readLine()` returns a string that is valid until the next `Stdin.readLine()` call. Copy the text if
  it must outlive that call. Making string results owned is a language-level change and is not done here.
- Driver, LLVM versions: the driver searched only clang, clang-18, clang-17 and clang-16, so a machine with a newer LLVM
  (24 and up) and no plain `clang` was reported as having no Clang. It now searches clang-60 down to clang-15, newest first,
  and then `clang`. It rejects a clang older than LLVM 15 with a clear message. There is no upper version limit.
  Tested here with LLVM 18, 19 and 20. LLVM 24 and newer have not been tested; they need the same test before release.
- Driver, ThinLTO: the superfast profile looks for `ld.lld-<clang major>` first, so a versioned LLD works.
- Driver, `-native`: clang's host-CPU feature warning (for example `invalid feature combination: +avx10.1-256`) is silenced
  for `-native` builds only. It is clang's warning, not a Lanner diagnostic.
- Installer: `tools/lanner-init.sh` installs Lanner under `~/.lanner` (rustup-style). It uses a system Clang 15+ if one is
  found; otherwise it downloads the pinned official LLVM/Clang 23.1.2 (about 2 GB), checked against its SHA-256, and
  extracts only clang and its resource headers (about 400 MB). It adds `~/.lanner/bin` to the PATH in your shell start-up
  files, checks for the GNU linker `ld`, and runs a hello-world smoke test. `tools/lanner-uninstall.sh` removes it.
  `tools/package-release.sh` builds the Linux x86_64 package and its checksum. Set `LANNER_DIST_URL` to the hosted location
  before running the one-line install.
- Windows installer (not yet tested on Windows): `tools/install.ps1` is rewritten to match the Linux installer. It installs
  from a Windows package, uses a system Clang 15+ or the pinned LLVM 23.1.2 (its SHA-256 was checked against the official
  archive), keeps only clang.exe, lld-link.exe and the clang headers, checks for Visual Studio C++ build tools, updates the
  user PATH, and runs a hello-world check. `tools/uninstall.ps1` removes it. The release does not yet include a Windows
  package: the compiler driver is a bash script and the frontend workers are Linux binaries, so a Windows build of the
  compiler still has to be produced.
- Release plan: 4.0.0 uses Clang/LLVM for codegen and linking. 5.0 makes the C++ oracle the production compiler. After 5.0
  the native compiler becomes production and Clang is dropped. See ROADMAP.md.
- Known limitation: direct invocation of a frontend worker (`dist-native/bin/frontend/*`, outside the driver) needs a
  64 MB stack. A 1,500-level block nest overflows an 8 MB stack. The driver raises the limit itself, so driver use is
  unaffected. Run workers as `ulimit -s 65536` if you call them directly.
- Untyped integers keep the i32 default, so ordinary arithmetic and arrays stay as fast as before. The default was
  silently truncating large untyped literals, though: `x = 5000000000` wrapped to a different value in the oracle
  (exit 193) than in the native compiler (exit 136). Now an untyped binding whose literal does not fit i32 is a compile
  error, with the fix spelled out (`x: i64 = 5000000000`). `-2147483648` still fits. Typed contexts (`x: i64 = ...`,
  `comptime` constants, call arguments and returns) are unaffected. Oracle and native agree on every case tested.
- Not verified here: Windows builds and runs. The link-time 64 MB stack reserve is in place, but it has not been tested on Windows.


- Oracle: a call argument that borrows an owner (`f(&x)`) now records a borrow access, so it conflicts with a
  live `&mut` holder of the same owner that is used later. Checked against 350 programs (Rust-comparison and
  ownership sets): no verdict changed except the intended rejections.
- Open, not fixed: a write through a `&mut` holder (`m = 2`) does not yet count as a use of that holder, so
  `print(peek(&x)); m = 2` is still accepted by the oracle and rejected by rustc. The native checker does not
  yet have the call-argument rule; its codegen fails closed on these shapes.
- Open, not fixed: a struct field holding a reference cannot be read as a value. An attempted fix was reverted
  because it returned the field's address instead of its value.

- Removed the custom backend prototype (`selfhost/backend/`) and its documentation. LLVM is the only backend, and the default compile never loaded that code.
- Raw-pointer indexing in the native compiler scales by the pointee type. Before, `p[i]` on a `*i64` read byte `i` (a silent wrong result). Unsupported pointees are refused, not guessed.

- Safety fix: reassigning an owner while a view or reference into it is still in use (`xs = ...` after
  `v = xs[0:1]`, with `v` used later) is now rejected, on both the oracle and the native checker. It was
  accepted before, and the view then read memory that had been replaced. Same rule as push() and pop().
  A view that is finished before the reassignment is still accepted.
- Ownership fuzzing: `fuzz/ownership/` generates programs that mix moves, views and borrows. The first batch of
  150 found the hole above. After the fix, the accepted set changed by exactly those two programs, and every
  remaining accepted program ran clean under AddressSanitizer and UndefinedBehaviorSanitizer with output
  equal to the oracle's.
- Ownership messages, teaching diagnostic and benchmark results as in the hardened-v14 entry below.

## 4.0.0-hardened-v14 (repairs and benchmarks)

- Teaching diagnostic: a binding created from an untyped integer (`total = 0`) is i32, and using it with a
  different integer type now says why and shows the declaration that fixes it (`total: i64 = 0`). Oracle and
  native. Programs that compiled before still compile, and programs that were rejected are still rejected.
- Ownership messages rewritten in plain language: moved values, views and references in use, returning a
  reference to a local, passing one value twice in a call, and moving out of a field. Oracle and native.
- Benchmarks: five kernels against C++, Rust and Zig, with results in `Benchmarks.md`. The harness is distributed separately.

## 4.0.0-hardened-v14

- Native and oracle: a literal-only subtree inherits the expected integer type all the way down an
  arithmetic spine, so `a + ((17 % 3) * a)` and `((-(22)) & a) % 5` type correctly. Previously the
  raw-pointer probe typed the right operand with no context, and the native emitter cleared the
  context at operand boundaries.
- Oracle and native: a dynamic array literal adopts the declared element type (`b: []u8 = [1, 2, 3]`).
  The native body checker had copied an older rule that rejected this.
- Oracle and native: `as` binds looser than unary operators, as in Rust and C. `-x as T` is `(-x) as T`,
  so `-big as i64` saturates before negation instead of negating a saturated value. No shipped `.lan`
  source uses a negated cast.
- Native seed regenerated from the fixed compiler. Stage 2 and stage 3 IR are byte-identical, and the
  clang-built and g++-built oracles both reproduce the seed (tools/verify_seed_ddc.sh: PASS).
- Known issue: an unsupported direct invocation of `lanner-check-bodies` (outside the core) can overflow
  its stack; the driver path is covered by its nesting guards. See HARDENING_REPORT_v14.md.

## 4.0.0-hardened-v12

- Loop-analysis memoization repaired and enabled: environments now move by value through the
  chain wrapper instead of field-by-field through references (the v11 corruption), and the
  shared loop-nesting limit lifts from 9 to 12 with byte-identical rejection text
  (HARDENING_REPORT_v12).
- Oracle: pushing an owning struct no longer double-frees it (the source place is marked moved
  after emission). Native: projection stores through references (`dst.f = src.g`) are rejected
  like the oracle's pass 102 instead of silently double-destroying.
- Statement nesting is enforced in the check phase like the oracle (1024, same wording and
  location); the parser guard becomes an 8192 stack-safety backstop, and --dump-ast of deep
  statement nests is byte-identical to the oracle.
- Deep finite struct types no longer false-reject (type-walker safety guards raised to 4096);
  the fieldchain family matches at 407=407 with identical text.
- Error text aligned with the oracle: per-method fixed-array messages, const-assignment
  wording with the binding name, range-bound type lists, and struct-literal `expected T, got U`.
- Trust root re-pinned: the seeded stages were regenerated for the changed compiler.lan and
  stage-2/stage-3 IR equality re-verified; dist-native rebuilt through bootstrap.sh.
## 4.0.0-hardened-v11

- Loop-nesting limit lifted from 8 to 9 on both oracle and native; native body checking gains
  a bounded-work budget that fails closed instead of running unbounded (HARDENING_REPORT_v11).
- Windows stack reserve of 64 MiB applied at every link (oracle build and program links,
  bootstrap stages, frontend workers, native driver), with MSVC and MinGW flag selection from
  the effective clang target.
- dist-native/ rebuilt through bootstrap.sh from the unchanged trust-root seed.
- Native gains a faithful port of the oracle's check-phase shape walker: every postfix field,
  index, call, cast and arena link is counted with the same 4096 budget, the same traversal
  order and the same first-error location; the parse-time height approximation is gone, and
  the AST dumper gains the reference's 8192-node budget.
- Error contract unified: body rejections are `ERROR Type error at LINE:COL: message` on both
  sides; the oracle prints the same machine line for rejected check/build/run; the parity
  harness compares rejection text, not just acceptance.
## Native optimization profiles (10 November 2026)

- Added `-raw`, `-balance`, `-fast` (default), and `-superfast` to the Lanner-written Native toolchain driver. The profiles map to Clang/LLVM `-O0`, `-O1`, `-O2`, and `-O3`; `-superfast` additionally specializes for the build host and uses ThinLTO for final executable links when `ld.lld` is available.
- `-balance` and `-fast` retain the target triple's baseline ISA. `-superfast` is host-specific, checks that Clang accepts the detected CPU flags, rejects explicit cross-target/sysroot builds, and is documented as potentially incompatible with older CPUs. Optimized `--emit-llvm` now runs the selected profile through Clang; `-raw` preserves Native-emitted LLVM. Host tuning is applied to native machine-code outputs and is not serialized into textual LLVM IR. The native driver rejects legacy `-O` flags with migration guidance; production C++ compiler flags remain unchanged.
- Expanded native-driver verification to cover the four profiles, profile conflicts, legacy-flag rejection, and cross-target safety. See `docs/NATIVE_OPTIMIZATION_PROFILES.md`.
- Added `-native` as an independent host-CPU tuning modifier. It can be combined with `-raw`, `-balance`, or `-fast` without changing their optimization level; `-native` alone uses the default `-fast` profile. `-superfast` remains the convenience combination of `-O3` and host tuning. The modifier rejects explicit target triples/sysroots to avoid accidentally compiling a cross-target binary with host CPU features.

## Native code-generation optimization pass (10 November 2026)

- Ported whole-program internal linkage, reference `nonnull`, `nounwind`, proven range-loop overflow flags, likely-path hints for view bounds checks and dynamic-array pushes, scalarized dynamic-array header access, and a shared cold dynamic-array growth helper into the Lanner-written Native LLVM emitter. Oracle is unchanged.
- Stage-1 and stage-2 Native cores each pass 81/81 selfhost fixtures plus `modules_main`; targeted generated LLVM fixtures compile and run with Clang `-O3`. A full stage-1/2/3 fixed-point and fresh runtime benchmark run are not claimed. See `docs/NATIVE_CODEGEN_OPTIMIZATIONS_2026-11-10.md` for exact scope and deferred work.

## Pass 95 — separate borrow-candidate replay and native active-borrow snapshots (19 October 2026)

- Added a borrow-state lattice alongside move state, with branch `MAYBE_CANDIDATE`, unknown-effect poisoning, and ambiguity accounting for moves while a borrow candidate may be active.
- Added native active-borrow seed input keyed by declaration-node identity. BodyGuard maps owner names only when unique; ambiguous/missing mappings fail closed.
- Fixed the BodyGuard installer parser-reference mutability mismatch; the full `bodycheck.lan --check` now passes and is a registered CTest.
- Pass 95 CTests: 4/4 passed, including the generated native checker under ASan/leak checks and the 70-feature inventory. The bounded runtime-drop-count test still uses synthetic CFG predictions, so same-source BodyGuard-plan parity remains unverified. Production cleanup emission remains disabled.

## Pass 93 update (19 October 2026)

Pass 93 adds bounded edge-sensitive replay for source-CFG ownership-event candidates. The replay uses resolved binding declaration IDs, a conservative five-state lattice, edge-local state propagation, bounded fixed-point convergence, and precomputed per-node event ranges. Mixed live/move-candidate paths become `MAYBE_MOVED`; unidentified MOVE edges and unknown call/expression effects become `UNKNOWN`. Candidate state is not promoted to a proven ownership disposition. Assignment event collection now processes the right-hand side before the target-write event.

BodyGuard carries compact replay validation/convergence/iteration/ambiguity metadata, and its general-body coverage gate remains closed on ambiguity. The actual event stream is not copied into legacy plan structures. Pass 92 and Pass 93 registered tests passed 6/6 in 33.28 seconds; the generated checker passed native linkage and ASan/leak checks. The bounded Pass 89 runtime destructor-count verifier also passed: five synthetic CFG predictions match runtime counts, while loop and nested aggregate counts remain observation-only. Full `bodycheck.lan --check` exceeded the 240-second window; full project CTest, a fresh Pass 93 C++ compiler build, and stage-1/2/3 bootstrap fixed-point are not claimed. Production cleanup emission remains disabled.

## Pass 92 update (19 October 2026)

Pass 92 adds typed ownership-event candidates to the parsed source-body CFG visitor: statement markers, reads, writes, possible moves/return transfers/borrows, unknown calls and unknown expressions. Candidate events retain source AST/CFG identities, source locations, and type/binding-resolution evidence; candidates are never marked as proven ownership dispositions. The BodyGuard audit graph and plan now carry summary counters and completeness metadata, and the general-body gate requires typed-summary coverage in addition to source-CFG coverage and identity mapping. The detailed event list stays in the visitor analysis rather than being copied into the large legacy graph/plan structs.

The visitor-generated checker passes its no-C++-linkage and AddressSanitizer/leak checks. A fresh GCC `-O0 -DNDEBUG -g0` production compiler build succeeds, and the Pass 92 CTest selection passes 3/3 in 14.02 seconds. Import expansion and AST parsing of `bodycheck.lan` pass. However, full semantic `bodycheck.lan --check` timed out with the O0 compiler; a baseline attempt on Pass 91 also exceeded its 120-second window, so the BodyGuard summary integration is not claimed as semantically type-checked. The fresh GCC O1 build timed out while compiling `llvm_codegen.cpp`; full project CTest and fresh stage-1/2/3 bootstrap fixed point are not claimed. Candidate events are not yet replayed into native BodyEnv, BodyGuard-plan predicted drop counts are not compared with runtime counts from the same source programs, and cleanup emission/parity remain disabled. See the Pass 92 report, remaining-work list, ownership/bootstrap notes and 60-feature inventory.

## Pass 90 update (19 October 2026)

Pass 90 adds `selfhost/frontend/source_cfg_visitor.lan`, a general source-statement CFG visitor over the real parser AST. It keeps stable AST node identities and synthesizes explicit graph nodes/edges for `if`/`elif`/`else`, `while`/`for`, nested loops, `break`, `continue`, `return`, ordinary fallthrough, `unsafe` blocks, arrow guards, and direct zero-argument `trap()` / `unreachable()` terminals. Unsupported statement forms and invalid out-of-loop jumps preserve fail-closed coverage rather than being flattened into a misleading straight-line graph.

The native-generated visitor checker parses an actual source fixture, validates entry reachability and exit classification, checks loop backedges, verifies terminal nodes have no successors, and confirms an out-of-loop `break` leaves topology completeness false. Its no-C++-linkage audit passes. The visitor currently provides topology only: it is not yet connected to general typed ownership/drop obligations or the BodyGuard cleanup planner, and it does not establish production/native cleanup parity. Production cleanup emission remains disabled. The Pass 90 feature inventory contains 53 scoped records. See the Pass 90 report, remaining-work list, ownership/bootstrap notes, and inventory.

## Pass 89 update (19 October 2026)

Pass 89 hardens `SourceCFG` by independently checking entry reachability and validating declared backedges against reachable cycles. It adds a conservative acyclic cleanup-count planner: per-exit predictions are accepted only when topology is complete and every path agrees, while loop/ambiguous joins fail closed. The existing tagged-take BodyGuard AST-flow graph is now adapted into SourceCFG and its audit-only plan retains and validates candidate per-exit payload-drop predictions. This adapter is bounded; it is not a general source-body visitor.

Five hand-authored SourceCFG models match observed `__lanner_arena_destroy` counts at `-O0` and `-O3` for scope exit (1), owner rebind (2), branch rebind (2), owner transfer (1), and owned return (1). Loop rebind (3) and nested aggregate replacement (5) remain runtime-only because the bounded planner does not handle cycles or recursive field paths. The counts are not predictions extracted from the BodyGuard plan for the same source program, so they do not establish production plan/runtime parity. Production cleanup emission remains disabled and parity remains false.

A fresh Release/O1 production compiler build succeeded and the four registered Pass 89 CTests passed 4/4 in 28.20 seconds. Existing cleanup-control-flow, field-drop and borrow-CFG regressions passed in the composite. A broader 246-test selection and the all-target build did not complete within the execution window; the full project suite and stage-1/2/3 bootstrap are not claimed. See the Pass 89 report, remaining-work, ownership/bootstrap notes and 52-feature inventory.

## Pass 88 update (19 October 2026)

Pass 88 adds a standalone, syntax-neutral `SourceCFG` API for stable nodes/edges, source-supplied reachability and backedge facts, transfer kinds, and reachable exit counting. The API validates IDs/endpoints and defaults `topologyComplete` to false; the existing bounded tagged-take checker is not claimed as a general source visitor. A test-only runtime counter now measures actual production-emitted Arena destroy calls for seven basic ownership/control-flow fixtures plus a nested aggregate replacement at `-O0` and `-O3`.

Fresh CMake Debug (`-O0 -g0`) and Release/O1 (`-O1 -DNDEBUG -g0`) `lanner` builds succeed, the source-CFG checker and runtime counter gate pass, and all four registered Pass 88 CTests pass in 34.44 seconds when the expensive composite reuses body-checker IR generated during this pass. The composite now forwards its audited checker binary through nested compatibility gates to avoid duplicate compilation. Initial attempts before that optimization exceeded the command window; the bootstrap audit records this distinction. Runtime drop counts are not yet compared to candidate-plan predictions. Production cleanup emission and production parity remain disabled/unverified; full project CTest and fresh stage-1/2/3 bootstrap fixed point are not claimed. See the Pass 88 report, remaining-work list, ownership note, bootstrap audit, and feature inventory.

## Pass 87 (19 October 2026): edge-local borrow fixed point and conservative last-use inference

- Changed the audit-side borrow solver to propagate post-edge states through the fixed point. CFG joins now consume each reachable edge's transferred state rather than a stale post-node state. The solver applies edge `MOVE` transfer and edge-attached `MOVE`/ambiguous borrow events before propagating downstream states, and records edge-local before/after values.
- Added synthetic regression coverage for a graph with two backedges and two exits, edge-transfer owner moves, edge-attached owner-move events, and rejection of branch-containing graphs for last-use inference.
- Added deliberately narrow AST last-use inference for a direct, no-argument pure-query call on a borrower in an acyclic, non-branching chain. Rebinding, possible escaping returns, unknown expression forms, branches, and cycles leave the inference unavailable and retain conservative scope-exit evidence.
- Registered the Pass 87 resource-evidence verifier and feature-inventory check in CTest. The Pass 87 inventory contains 46 explicitly scoped features.
- Production cleanup emission remains disabled and production parity remains unverified. Runtime regression exit codes at `-O0`/`-O3` remain useful cleanup checks, but Pass 87 did not add an observed destructor counter; exact destructor counts and plan-to-runtime parity remain unverified. Full project CTest and fresh recursive stage-1/2/3 bootstrap are not claimed by this pass.

See `LannerLang-Pass-87-Report.md`, `LannerLang-Pass-87-Remaining-Work.txt`, the Pass 87 ownership/bootstrap notes, and `docs/production-native-feature-inventory-pass87.md`.

## Pass 86 (18 October 2026): bounded borrow backedge fixed point and last-use evidence

- Replaced the audit-side per-edge borrow-state one-pass node sweep with a bounded fixed-point replay. `UNREACHED` is now a solver bottom distinct from semantic `UNKNOWN`; reachable predecessor states are repeatedly joined across backedges, and convergence plus iteration count are retained for audit.
- The borrow-balance gate now requires convergence. If the replay exceeds its iteration cap, it fails closed rather than validating a partial edge-state solution.
- Added `BODY_GUARD_BACKEND_BORROW_END_LAST_USE` for an explicit paired last-use event. A matching AST MOVE event for the tracked owner conservatively invalidates the candidate loan state instead of pretending a move ends the borrow.
- Added synthetic tests for a self-loop/backedge, an explicit last-use transition, and invalidation on owner MOVE. Added the Pass 86 composite verifier, two CTest registrations, and a 42-feature production/native inventory.
- The Pass 86 composite verifier passes the Pass 79 12-outcome ownership matrix, cleanup and field-drop regressions at `-O0`/`-O3` with leak checks where supported, borrow CFG and transfer-edge tests, and Pass 81-86 inventory validation. Focused Pass 86 CTest passes 2/2. A fresh optimized CMake build exceeded the tool command window while compiling `llvm_codegen.cpp`, so the focused CTest reused the existing production compiler binary; no clean optimized rebuild or full project-wide release CTest is claimed.
- Production cleanup emission and production parity remain disabled/unverified. General source CFG support, typed last-use inference, full native loan-state replay, recursive aggregate paths, measured destructor counts, and fresh stage-1/2/3 bootstrap fixed point remain open. See `LannerLang-Pass-86-Report.md`, `LannerLang-Pass-86-Remaining-Work.txt`, the ownership/bootstrap notes and Pass 86 inventory.

## Pass 85 (18 October 2026): native borrow-ledger identity reconciliation

- Added `nativeBorrowLedgerIdentitiesMatched` to the bounded AST-flow graph and audit-only cleanup plan. The matcher validates the entry/outer native `BodyEnv` baseline, subtracts pre-existing borrow records one-to-one, and matches supported new BEGIN candidates to previously unmatched native ledger records.
- Borrow identity includes the recognized borrower and owner, source-place AST identity and shared/exclusive mode; active-state counts are compared separately. Wrong place, owner, exclusivity and unexplained duplicate records fail closed. Rebind/scope-exit candidates inherit only identity correspondence and remain unvalidated for path-specific liveness.
- Made complete resource evidence conjunctively depend on native identity reconciliation. Added synthetic positive, baseline-subtraction and mismatch/duplicate tests; updated Pass 82-84 verifier contracts, CTest integration, a 40-feature inventory, and the Pass 82 verifier's cached-checker option.
- The generated checker passes the no-C++-linkage audit. The Pass 85 focused CTest selection passes 2/2; the composite verifier passes the Pass 79 12-outcome ownership matrix, cleanup and field-drop regressions, borrow CFG/transfer suites and Pass 81-85 inventory validators. Pass 82 and Pass 83 compatibility verifier runs pass. An initial sequential invocation hit the Pass 84 wrapper timeout; after adding support for reusing the prebuilt checker, the full Pass 84 compatibility gate passed independently.
- `resourceEvidenceValidated`, `productionParityVerified` and `emissionEnabled` remain fail-closed; actual drop counts, path-sensitive native loan activity, move/last-use proofs, recursive aggregate paths and general CFG/backedge convergence remain incomplete. No full project CTest release run or fresh stage-1/2/3 bootstrap fixed point is claimed because the input package lacks a verified native stage-0 seed. See `LannerLang-Pass-85-Report.md`, `LannerLang-Pass-85-Remaining-Work.txt`, and the Pass 85 ownership/bootstrap notes and feature inventory.

## Pass 84 (18 October 2026): per-edge resource evidence and planned drop accounting

- Added a bounded per-edge borrow-state replay for known borrow tokens with `INACTIVE`, `ACTIVE`, `MAYBE_ACTIVE`, and `UNKNOWN` states; join conflicts remain visible, and unknown entry-ledger state cannot be normalized into proof. Terminal scope-exit candidates receive explicit synthetic edge snapshots.
- Added `plannedDropCount` to payload lifetime records while retaining `observedDropCount = -1`; transfer plans zero drops and DROP plans one. Invalid counts are rejected by synthetic tests.
- Added narrow non-owning classification for the current body-checker's pure-query method family. Unknown and unsupported temporary result classes still block coverage; owned/borrowed return typing and exact temporary destruction order remain incomplete.
- Added Pass 84 verifier and CTest registrations plus a 39-feature inventory. The generated checker resource/plan/flow test modes, no-C++-linkage audit, Pass 79 12-outcome matrix, cleanup/field-drop regressions at `-O0`/`-O3`, and borrow CFG/transfer suites pass. The focused Pass 84 CTest selection passes 2/2.
- `resourceEvidenceValidated`, `productionParityVerified`, and `emissionEnabled` remain false; recursive field expansion remains unsupported and native borrow-ledger parity has not been proven. A full project CTest release run or fresh stage-1/2/3 bootstrap fixed point is not claimed because no verified stage-0 seed is included. See `LannerLang-Pass-84-Report.md`, the ownership note, bootstrap audit, remaining-work file, and Pass 84 inventory.

## Pass 83 (18 October 2026): fail-closed resource lifetime evidence for cleanup plans

- Extended `BodyGuardBackendCleanupPlan` with explicit payload-lifetime transitions, call-result temporary candidates, direct owner-field exit dispositions, and AST-derived borrow transitions. These are evidence records, not cleanup instructions; the production LLVM cleanup emitter remains unchanged.
- Payload transitions are derived from validated bounded tagged-take cleanup obligations and validated exactly once per modeled return/fall-through exit. Duplicate dispositions are rejected.
- Call-result temporary candidates carry recursive expression evaluation order and a full-expression anchor, but their ownership disposition remains `UNKNOWN`. Direct field snapshots are shallow, recursive field-drop expansion is explicitly unsupported, and borrow events are not yet balanced path-by-path against the native ledger.
- Added synthetic fail-closed tests, a composite production/native resource-evidence verifier, a Pass 83 feature-inventory validator/report, and two Pass 83 CTest registrations. The Pass 83 resource-evidence CTest and inventory CTest pass individually (2/2); the composite verifier, Pass 82 regression verifier, and Pass 79 12-outcome body-check matrix also pass. Cleanup, aggregate-field, and borrow runtime regressions pass at `-O0` and `-O3` with ASan/leak checks where supported.
- `resourceEvidenceValidated`, `productionParityVerified`, and `emissionEnabled` remain false. The source-only package does not contain a native stage-0 seed, so no new stage-1/2/3 bootstrap fixed point or full-project CTest release run is claimed. See `LannerLang-Pass-83-Report.md`, `LannerLang-Pass-83-Remaining-Work.txt`, the Pass 83 ownership/bootstrap notes, and the Pass 83 inventory.

## Pass 77 (18 October 2026): AST-derived basic-block graph for supported tagged-take bodies

- Added `BodyGuardASTFlowGraph` to the Lanner-written body checker. The graph is built from the parsed statement nodes of supported consuming tagged-`take` bodies rather than inferred only from the three-edge plan summary.
- Nested terminal `if/else` trees now have one branch node per AST conditional, explicit true/false edges, and independent return-leaf nodes. The bounded conditional payload-return/fall-through form has an explicit false-path fall-through node. Flat continuation bodies are represented as ordered operation nodes followed by a fall-through exit.
- Added graph-shape validation for deterministic local node/edge IDs, reachable nodes, edge endpoints, predecessor/successor counts, branch arity, terminal exits, and linear operation edges. Registered Pass 77 CTest gates and a 29-feature inventory.
- The Pass 66-73 production/native compatibility matrix passes 12/12 through the updated native body checker, and the generated checker passes the no-C++-linkage audit. This is only the generated checker executable, not the full compiler. The full project CTest suite, whole-tree four-mode frontend audit, and fresh recursive stage-0-to-stage-3 bootstrap were not run as release gates in Pass 77. Production `OwnershipCfgGraph` remains the general reference; the production implementation and stage-0 seed still use C++.

## Pass 74 (18 October 2026): normalized tagged-take ownership/control-flow edge plan

- Added `BodyGuardTakeFlowPlan` to the Lanner-written body checker. The plan separately records matched-edge return/fall-through facts, payload-transfer guarantees, edge-specific cleanup requirements, and mismatch-edge source preservation. The support gate validates each category's fact combination, and the ownership-state join uses the normalized fall-through fact.
- Kept the feature bounded: non-payload mixed returns and nested mixed-exit trees remain `PARTIAL`; this is not a general CFG solver and does not change the production C++ backend.
- Corrected an obsolete Pass 71 test expectation: its former `PARTIAL` fixture is the exact extracted-payload return/fall-through shape that Pass 73 subsequently supported. Added a focused regression matrix and a Pass 74 feature inventory/validator.
- Pass 74 targeted CTest passes 3/3; the broad function-body gate passes 132 reported cases; Pass 71/73 checker regressions and Pass 71/73 native CLI gates pass. Recursive native bootstrap passes all 10 stages at fixed-point SHA-256 `b224e916a5d88a41642db677384c039d8e73fe14a3a926c4be7c7f115b701226`; native corpus passes 66/66 plus `modules_main`. The full project-wide CTest suite and whole-tree frontend differential audit were not run in this pass. See `LannerLang-Pass-74-Report.md` for exact scope and caveats.

## Pass 73 (18 October 2026): conditional payload return with implicit fall-through

- Added a bounded checker/backend path for a consuming tagged `take` guard whose inline no-else `if` returns the exact extracted payload on the true edge and falls through when false. The false edge explicitly drops the matched owning `Result`; the mismatch path retains its existing cleanup.
- Kept non-payload mixed returns, general mixed-exit trees, loops, nested guards and general CFG ownership joins unsupported or `PARTIAL`. Fixed the native guard detector to use keyword kind `5` for `return` rather than kind `6` (`break`).
- Added positive and partial fixtures, a six-case body-check gate, a seven-phase native CLI gate, a 25-feature inventory, and three CTest registrations. Pass 73 CTest passes 3/3; the new native runtime and artifact checks agree with production. Pass 68 and Pass 69 native CLI matrices pass, and Pass 70 passes on individual rerun. Pass 71/72 runtime compatibility is covered by the Pass 73 CLI gate.
- The four-mode whole-tree frontend audit compares 705 `.lan` files per mode with zero mismatches. Native selfhost corpus: 66/66 plus `modules_main`. Stage-2/stage-3 compiler LLVM fixed point: `b224e916a5d88a41642db677384c039d8e73fe14a3a926c4be7c7f115b701226`. Stage-2 and an `-O0` stage-3 executable pass the no-C++ linkage audit.
- The standard full bootstrap wrapper and whole project CTest suite were not completed as uninterrupted release gates. The fixed-point sequence was generated manually with optimized stages, and a redundant stage-3 `-O1` executable compile timed out while `-O0` succeeded. Production and stage-0 still use C++; complete parity and 100% bootstrapping are not complete. See `LannerLang-Pass-73-Report.md`, `LannerLang-Pass-73-Remaining-Work.txt`, and the Pass 73 feature inventory.

## Pass 71 (17 October 2026): terminal branch returns in consuming tagged guards

- Extended the Lanner-written body checker to accept one production-supported consuming Result `take` guard form: a single top-level `if/else` body with exactly one direct `return` in each arm. The checker reuses recursive condition/body validation and the `bodyStmtAlwaysReturns` proof; mixed return/fall-through remains explicitly `PARTIAL`.
- Extended native LLVM lowering for the same narrow shape. Both branch bodies are emitted as independent terminating paths with path-local binding ledgers, allowing one branch to return the extracted owning payload and the other to return a fallback without poisoning its cleanup state. The nonmatching tagged owner remains live until ordinary cleanup.
- Added fixtures for payload-return versus fallback-return, an owning nonmatching Result payload, and mixed return/fall-through rejection. The Pass 71 CLI gate compares production/native semantic results, runtime output/status, mismatch cleanup, and non-empty LLVM/object/assembly artifacts. The Pass 70, Pass 69, and Pass 68 native CLI matrices also pass when run individually against the updated stage-2 compiler.
- Pass 71 standalone body-check and inventory gates pass; the three Pass 71 registered CTest targets pass 3/3. The fresh whole-tree lexer/parser/comptime/declaration differential audits each compare 701 `.lan` files with zero mismatches. Recursive native bootstrap completes all ten verification steps and stage-2/stage-3 LLVM is byte-identical at SHA-256 `4f6aeb3f319e2cc468682452a81e057f8bc1f0ffce58b804a0f00a3eb65504b4`; the stage behavior probe remains `2fa4ae117f02b694ebd20d335ed7d9de4db51e97ffe1f26b1b164d67e4ad37fe`.
- The generated stage-3 executable passes the no-C++-linkage audit and native selfhost corpus (66/66 plus `modules_main`). A combined compatibility CTest invocation exceeded the command's execution window at the Pass 68 CLI selection; the Pass 68/69/70 CLI scripts pass when rerun individually, and their body-check/inventory CTests pass.
- These results prove the existing native subset and the explicitly tested guard shape, not complete production/native parity. The production compiler and default production build still use C++, mixed-exit and general nested control flow remain unsupported, and the 100% bootstrapping goal is not complete. See `LannerLang-Pass-71-Report.md`, `LannerLang-Pass-71-Remaining-Work.txt`, and `docs/production-native-feature-inventory-pass71.md`.

## Pass 69 (17 October 2026): field-sensitive owner state and guarded field replacement

- Added conservative direct-field `Live` / `Moved` / `MaybeMoved` facts for eligible shallow owner-only structs in the Lanner-written body checker. Whole-owner moves and validated whole-owner reinitialization propagate to tracked fields; supported direct field stores update only the selected field; branch and loop joins fail closed when facts are missing or disagree.
- Kept production's rule against implicit moves from non-copy fields/indexes. Pass 69 tracks supported production operations; it does not enable source-level partial moves.
- Added a specialized native LLVM path for a flat Result `take` guard to transfer its exact payload into one direct existing owner field. Nested/indexed targets and ordinary borrowed-reference sources remain outside the supported path.
- Added valid replacement, partial-move rejection, moved-owner field-read rejection, standalone/native CLI gates, CTest registrations, and a 21-feature production/native inventory.
- Pass 69 targeted CTest passes 3/3; the Pass 68 native CLI regression passes 7/7. Lexer/parser/comptime/declaration dump audits each compare 695 `.lan` files with zero mismatches. Recursive native bootstrap passes all ten steps; stage-2/stage-3 LLVM fixed-point SHA-256 is `500fc0f46f7f7cdaf699a27db466ec54bb18938c755b24182d28f053b2eecc58`. The stage-3 native subset passes the no-C++ linkage audit and 66/66 corpus programs plus `modules_main`.
- These checks do not establish complete language/backend parity or 100% bootstrapping. The default production compiler and stage-0 seed still use C++; source-level partial field moves remain disabled, and the full project CTest suite was not run as a single release gate. See `LannerLang-Pass-69-Report.txt`, `LannerLang-Pass-69-Remaining-Work.txt`, and `docs/production-native-feature-inventory-pass69.md`.

## Pass 67 (17 October 2026): explicit Live/Moved/MaybeMoved ownership lattice

- Replaced the Lanner-written body's boolean local move flag with `Live`, `Moved`, and `MaybeMoved` states. Branch joins preserve definite Moved when all reachable predecessors move; mixed states join to MaybeMoved. Reads now distinguish definite from possible moves.
- Updated loop ownership propagation and monotonicity checks to use the state lattice; a non-monotone transfer or finite-bound non-convergence still fails closed. A validated whole-binding reinitialization restores Live only after the RHS passes inference, compatibility, origin tracking, and move checks.
- Added branch and loop fixtures for maybe-moved read rejection, equal Moved joins, and reinitialization restoring Live. Added standalone and native CLI matrices and CTest registrations; the Pass 67 CTest selection passes 3/3.
- The native CLI matrix verifies production/native decisions, matching runtime output, PARTIAL blocking and LLVM/object/assembly availability. The stage-3 native executable passes the no-C++ linkage audit and the native corpus passes 66/66 plus `modules_main`.
- Fresh lexer/parser/comptime/declaration dump audits each compare 686 `.lan` files with zero mismatches. Recursive native bootstrap passes all ten verification steps across stage generation and resumed frontend/import-loader checks; stage-2/stage-3 LLVM fixed-point SHA-256: `fefc77e01c74a28ad01745cbc17b3f13889c6b4fea1ea6ab6f6c1878cc8768f8`.
- These results verify the native subset, not full production semantics. Whole-binding move state does not yet cover field-sensitive ownership, borrow-bearing aggregate moves or general conditional consumption. The default production compiler remains C++; see the Pass 67 report and inventory.

## Pass 66 (17 October 2026): bounded conditional transfer of tagged owner payloads

- Extended the Lanner-written body checker to accept `take result is Ok/Err(payload) -> return payload` and `take optional is Some(payload) -> return payload` when the selected payload is a move-safe, non-copy value with no nested borrow provenance, the subject is a local identifier, and the matched branch terminates by returning the payload.
- Extended expected-type `Ok(...)` / `Err(...)` construction to accept move-safe, non-copy owner payloads. Moving a local payload into a Result marks the source moved; the regression suite verifies that a subsequent read is rejected.
- Preserved fail-closed behavior for take guards that fall through, scalar take guards, non-taking non-copy payloads, borrow-bearing View/EditView payloads, and complex owner graphs. Those cases remain PARTIAL or are rejected where production rejects them.
- Added three runtime fixtures for Ok/Err/Some array payload extraction, a use-after-move rejection fixture, a six-phase Pass 66 semantic/runtime/artifact gate, a separate feature-inventory validator, and CTest registration.
- Fresh Pass 66 recursive native bootstrap completed all ten verification steps: stage 2 and stage 3 compiler LLVM are byte-identical at SHA-256 `fefc77e01c74a28ad01745cbc17b3f13889c6b4fea1ea6ab6f6c1878cc8768f8`; native stage behavior, getenv safety, and import-loader checks pass. Stage 3 passes the no-C++-linkage audit for the generated native subset.
- Fresh lexer, parser, comptime, and declaration differential audits each compare 681 `.lan` files with zero mismatches. The native selfhost corpus passes 66/66 plus `modules_main`.
- These results do not establish general conditional-move or maybe-moved analysis, full function-body parity, full backend/ABI/toolchain parity, or removal of C++ from the default production build.

## Pass 65 (17 October 2026): bounded scalar tagged-payload guards

- Added Lanner body-check support for non-`take` `Ok`, `Err`, and `Some` guards whose bound payload has a scalar copy type. The payload local exists only in the branch-local guard environment.
- Added bounded scalar `Ok(...)` / `Err(...)` Result construction typing when the expected Result payload type is known and scalar-copy. Non-scalar result payload constructors remain explicitly PARTIAL.
- Added production/native parity fixtures for Result Ok/Err payloads, Optional Some payloads, invalid match subjects, and non-copy payloads that remain PARTIAL.
- Added a Pass 65 inventory/validator and CTest targets. Made the whole-tree frontend differential script resumable by mode using `LANNER_SELFHOST_FRONTEND_MODES=decls` or another space-separated subset of `lexer parser comptime decls` (`all` remains the default).
- Pass 65 does not claim full ownership transfer for tagged guards, any `take` payload behavior, complete language-semantic parity despite the four matching dump modes, or a fresh recursive bootstrap fixed point.

## Pass 64 (17 October 2026): production/native inventory and bounded boolean guard returns

- Added `docs/production-native-feature-inventory-pass64.json`, a versioned machine-readable inventory of 17 feature areas, statuses, production/native implementation paths, evidence gates, verification scope and explicit limitations. Added a schema/path validator and generated Markdown summary.
- Implemented a bounded `NK_Guard` body-check slice for boolean arrow guards whose body is a single `return`. Guard body checking occurs in a cloned environment so moves on the returning branch cannot incorrectly affect the bypass path.
- Extended returned-View origin summaries to join a supported guarded return with the bypass path. Divergent origins continue to be handled by the existing conflict rule.
- Added valid guarded-owner and borrowed-return fixtures, an invalid non-boolean condition fixture, and a `take`/tagged-payload case that must remain PARTIAL rather than silently checked.
- Registered the new checker and inventory schema gates in CTest. Updated the broad function-body verifier to distinguish an explicitly PARTIAL native body from a semantic rejection; this exposed the known unsafe function-pointer call gap without disguising it as full parity. At Pass 64, tagged `Ok`/`Err`/`Some` payload bindings and `take` guards remained unsupported; Pass 65 adds only the scalar-copy non-taking subset, while non-copy payloads and `take` remain PARTIAL.
- Full production/native compiler parity and full C++ removal remain incomplete; see `docs/production-native-feature-inventory-pass64.md`.

## Pass 63 (17 October 2026): bootstrap recovery, baseline parity, and typed View slice stores

- Rebuilt the Pass 62 source from a fresh CMake configuration with GCC 14.2 and re-ran the recursive production-stage-0 -> native stage-1 -> stage-2 -> stage-3 bootstrap. Stage-2 and stage-3 compiler LLVM are byte-identical at SHA-256 `fefc77e01c74a28ad01745cbc17b3f13889c6b4fea1ea6ab6f6c1878cc8768f8`; the native stage behavior, frontend, and import-loader verification passed.
- Fixed native LLVM contextual lowering for assignment to an existing `View`/`EditView` binding with a slice expression RHS. Added `examples/native_selfhost/view_reinit_slice_assignment_pass63.lan` and expected exit status 0; the regression passes through the generated native corpus.
- Corrected the old Pass 60 native CLI verification script, which had duplicated the Pass 61 matrix. The restored Pass 60 contract now has its own three supported fixtures and nested-loop PARTIAL fixture. Pass 60, 61 and 62 standalone body-check gates and native CLI parity matrices each passed all five phases.
- The Lanner-written lexer, parser, comptime, and declaration dump modes each compared 666 `.lan` files with zero mismatches. The native selfhost corpus passed 66/66 and `modules_main` passed. The generated stage-3 executable passed the no-C++ linkage/symbol audit.
- These checks establish bootstrap stability and parity for the tested surfaces, not complete production parity. The clean source build still starts from the production C++ compiler, the default production target still contains C++, and the full 189-test CTest suite was not run as a single complete suite. See `LannerLang-Pass-63-Report.txt` and `LannerLang-Pass-63-Remaining-Work.txt`.

## Pass 62 (17 October 2026): invariant-preserving loop-local View reinitialization

- Added a conservative loop-carried alias invariant for an already-initialized local View. In a top-level `while`/`for` loop, each supported whole-binding reinitialization must resolve to the same borrowed-formal origin recorded at loop entry. All paths are checked structurally, including supported `if`/`else` branches; parameter rebinding, declaration/shadowing ambiguity, nested loops, guards, and unresolved sources remain unsupported.
- Threaded the loop-entry boundary through return-origin summarization so `return alias` inside a verified loop resolves against the pre-loop binding, while same-origin writes are proven not to change that origin. The fixed-point cap still fails closed; this pass does not claim general alias-state dataflow.
- Added fixtures for same-origin `while` reinitialization, branch-joined `for` reinitialization, divergent owner rebinding, and unrelated scalar mutation. Added standalone and native CLI gates and CTest registrations. The standalone gate passes all five phases, including forced non-convergence failure checks for both `while` and `for`; runtime values include 66 and 67, and LLVM/object/assembly generation passes for a supported reinitialization case.
- A fresh production `lanner` target build at `-O0 -g0` passed. The standalone body-check worker was emitted from the updated Lanner source, linked with Clang and the C runtime, and verified. The native stage-2 CLI matrix and new clean-seed bootstrap/fixed-point checks were not run because this source archive contains no built stage-2 compiler. Complete frontend parity, end-to-end bootstrapping, and a C++-free production compiler are not claimed. See `LannerLang-Pass-62-Report.txt` and `LannerLang-Pass-62-Remaining-Work.txt`.

## Pass 61 (17 October 2026): explicit loop exits in borrow return-origin summaries

- Extended `BodyReturnSummary` with `hasBreak` and `hasContinue`. Branch merges preserve both facts,
  sequential composition keeps unreachable code out of the summary, and a supported enclosing loop
  consumes its own exits. Stable while/for bodies can now include nested branch `break`/`continue`
  paths when no writes/rebindings, nested loops, guards, or other unsupported statements are present.
- Added same-origin break and continue fixtures plus divergent-origin and nested-loop PARTIAL fixtures.
  The standalone Lanner-written checker gate passes 5/5 phases; the updated Pass 60 loop gate also
  passes 5/5. Production runtime outputs include 61/62 for the new cases, with LLVM/object/assembly
  generation verified for the break fixture.
- CMake configures and registers the new Pass 61 gates. A fresh production C++ target rebuild was
  interrupted before linking, and the production/native CLI matrix was not run because no native stage-2
  compiler was available. No new clean-seed bootstrap/fixed-point result, full frontend parity, or
  C++-free production compiler is claimed. See `LannerLang-Pass-61-Report.txt` and
  `LannerLang-Pass-61-Remaining-Work.txt`.

## Pass 60 (17 October 2026): bounded loop return-origin fixed points

- Added a bounded fixed-point join for borrowed return origins through a conservative `while`/`for` subset. It combines loop-body returns with post-loop tail returns when all reachable return origins agree on the same borrowed formal. Supported loop bodies cannot rebind locals/formals, contain nested loops, or use `break`, `continue`, or guards.
- Nested `if`/`else` branches inside those loops are summarized, and divergent formal origins still produce a semantic rejection. Loop shapes outside the proven transfer subset remain explicitly PARTIAL at caller sites rather than being accepted as fully checked.
- Added while, nested-branch-in-while, range-for, divergent-origin, and break-flow fixtures. Added `verify_bodycheck_loop_return_origin_pass60.sh` for a standalone Lanner-written body-checker worker and `verify_native_cli_loop_return_origin_pass60.sh` / CTest for the full native CLI matrix.
- The standalone body-checker gate passed 5/5 phases: supported-loop completeness, divergent-origin rejection, PARTIAL for break flow, production runtime results 44/45/46, and production LLVM/object/assembly generation. CMake configures and the production compiler builds at `-O0`.
- The native stage-1 compiler generation exceeded the execution limit before stage 1 was produced, so the native Pass 60 CLI matrix and a new stage-2/stage-3 fixed-point result are **not claimed as passed**. Standalone worker validation used the production compiler to emit the worker LLVM and Clang plus the C runtime to link it. Full frontend parity, clean-seed bootstrap, and C++ removal remain open. See `LannerLang-Pass-60-Report.txt` and `LannerLang-Pass-60-Remaining-Work.txt`.

## Pass 59 (17 October 2026): control-flow return-origin summaries

- Added a bounded `BodyReturnSummary` dataflow for `if`/`else`, `elif`, and a conditional return followed by a shared tail return. Multiple returning paths may produce a caller-substitutable origin only when all reachable returns agree on one borrowed formal.
- Divergent borrowed-formal origins are rejected consistently with production. The backend return-origin contract test now records that invalid branch-return source as a frontend rejection.
- Loop-derived summaries and branch-local aliases remain unsupported at call sites and emit machine-readable PARTIAL status rather than guessing an owner. Alias resolution is restricted to top-level returns so nested branches cannot use unrelated or later assignments.
- Added five-phase `verify_native_cli_return_origin_joins_pass59.sh` / CTest coverage for production/native decisions, completeness, runtime parity, codegen/run preflight, and LLVM/object/assembly artifacts. The matrix passed; selected core/backend and native/parity CTest groups passed 6/6 and 4/4.
- This pass did not rerun the full ten-stage clean-seed bootstrap and does not claim complete frontend parity or C++ removal. See `LannerLang-Pass-59-Report.txt` and `LannerLang-Pass-59-Remaining-Work.txt`.

## Pass 58 (17 October 2026): native ownership parity and explicit checker completeness

- Extended the Lanner-written body checker to model borrow origins through supported nested struct
  View literals, parameter-tied returned Views, local return aliases, call chains, and View
  reinitialization. Added six ownership fixtures and expanded the production/native parity gate to
  ten decisions. Fixed production aggregate-borrow registration so nested Views keep their local
  owner actively borrowed.
- Added a stable completeness contract to `checkSource`: rejection `0`, complete `1`, partial `2`.
  `LANNER_SELFHOST_REPORT_COMPLETENESS=1` emits `LANNER_CHECK_STATUS` and checked/skipped/inference/
  extern counts. The native driver documents the `--check-bodies` exit codes and blocks codegen/run
  when a hosted body was skipped instead of implying complete validation.
- Added `verify_native_cli_ownership_parity_pass58.sh` and CTest
  `selfhost_native_cli_ownership_parity_pass58`, covering import combinations, missing imports,
  diagnostic/acceptance parity, LLVM/object/assembly output, runtime behavior, and fail-before-artifact
  behavior. The Pass 58 matrix and selected CTest group pass; selected CTest is 10/10.
- Stage-2/stage-3 compiler LLVM was independently verified byte-identical (SHA-256
  `72a428fdc1aa4286346913407c7bfc7b1ef37e7b172705dc428b90163b5989e3`). Bootstrap caveat: a full
  verifier run timed out during stage-2 generation; the stages were then built manually and reached
  the fixed point. A frontend-only verification passed once, while a later rerun timed out at its
  frontend import-loader probe. This pass does not claim a clean final uninterrupted full bootstrap.
- The body checker remains a bounded subset: branch/loop return-origin summaries and general transfer
  of pre-built borrow-bearing aggregates are not implemented. Full frontend parity, full-project
  CTest, reproducible end-to-end self-hosting, and removal of C++ production dependencies remain open.
  See `LannerLang-Pass-58-Report.txt` and `LannerLang-Pass-58-Remaining-Work.txt`.

## Pass 57 (16 October 2026): native CLI ownership/borrow check integration

- Refactored `bodycheck_dump.lan` around `checkSource` so the Lanner-written declaration/static/body/borrow checker can be invoked from the native core using `LANNER_SELFHOST_BODYCHECK`. The helper path is optional for early seed stages, but the official native driver requires it for semantic/code-generation modes.
- Updated `tools/lanner-native-driver.sh` to expand imports before integrated checking and to reject invalid source before LLVM, object, assembly, executable, or run output is produced. Source/checker command paths are shell-quoted, including whitespace and apostrophes.
- Added `verify_native_cli_ownership_parity_pass57.sh` and CTest `selfhost_native_cli_ownership_parity_pass57`, covering valid temporary-view cases, persistent-view mutation, moved-owner reuse after break, import expansion, stable `--check` output, and fail-before-artifact checks for `--emit-llvm`, `--emit-object`, `--emit-asm`, and `--run`.
- Added `verify_bodycheck_fixed_point_failure_pass57.sh` and CTest `selfhost_bodycheck_fixed_point_failure_pass57`. A test-only env switch executes actual `while` and `for` non-convergence branches and asserts fail-closed diagnostics; it can only cause rejection.
- The clean-seed ten-stage native LLVM bootstrap passed. Stage-2/stage-3 compiler LLVM is byte-identical (SHA-256 `cd44b270b6f1ad2bda045883608bb296b59d033684c64b76faf211a31662420b`). Selected CTest targets, borrow-CFG, object/assembly and the two new Pass 57 gates pass when run as recorded.
- The integrated helper remains a bounded semantic subset and may skip unsupported constructs; this is not full production checker parity. Raw-core bootstrap fallback remains available before the helper exists. Source-level partial moves remain disabled, full project-wide CTest is not claimed, and complete production self-hosting/C++ removal remain open. See `LannerLang-Pass-57-Report.txt` and `LannerLang-Pass-57-Remaining-Work.txt`.

## Pass 54 (16 October 2026): condition ownership and bounded loop fixed points

- Fixed a production CFG omission where while-body backedges reached the post-condition decision node instead of re-entering a split condition expression. Ownership/borrow events in consuming and short-circuit conditions now execute on every iteration.
- Replaced the self-hosted body's limited one/two-pass recheck with a bounded moved-state fixed-point iteration for `while` and `for`. The checker rejects non-monotone updates or failure to converge within the finite-state bound.
- Added six pass54 condition ownership fixtures, production/self-hosted parity checks, ASan/LSan runs at Clang `-O0`/`-O3`, a CTest target, and native bootstrap body-checker probes.
- The new gate passes 6/6 acceptance/rejection comparisons; three valid programs pass ASan/LSan at both optimization levels. The selected core/parity CTest set passes 5/5.
- The full ten-stage native LLVM bootstrap passes, including the stage-2/stage-3 exact LLVM fixed point and frontend/import-loader parity. Full project-wide CTest and complete production self-hosting remain unclaimed; source-level partial moves remain disabled.

## Pass 52 (16 October 2026): failed-RHS and loop-backedge checker parity

- Added a self-hosted abstract backedge check for `while` and `for` bodies. The checker revalidates the body using moved-state facts flowing through a continuing path, catching an owning-array use that the production CFG already rejected on the next iteration.
- Added `BodyEnv.backedgeOnly` and branch filtering so moves from break-only/return-only paths do not poison the next-iteration state. Added exact state copying for the backedge input so reinitialization can restore `Live`.
- Expanded the production/self-hosted parity gate with owning-array while/range-for reinitialization, break-only exits, a mixed continue/reinitialize/break join, an early-return branch, a moved RHS, incompatible RHS type, and moved-owner loop-backedge negatives.
- The gate verifies that RHS inference, RHS compatibility, and move checks precede the self-hosted destination's `Live` reset. Positive programs pass ASan/LSan at Clang `-O0` and `-O3`.
- The expanded parity CTest and selected typechecker, ownership CFG, integration, and memory-model tests pass 5/5. Function-body, flow-join (13/13), ownership-reinitialization, control-flow-stress, per-place and production partial-move gate verifiers pass when run individually.
- This is one abstract backedge recheck, not full CFG fixed-point parity. Source-level partial moves remain disabled; full project CTest, reproducible clean-seed bootstrap, complete frontend parity, and remaining C++ production dependencies remain open.

## Pass 51 (16 October 2026): whole-binding reinitialization checker parity

- Reconciled the self-hosted body checker with `Memory_Model.md`: a whole-binding assignment can restore a `Moved` or `MaybeMoved` local to `Live`, but only after the right-hand side has been validated. Reads of the old moved value remain rejected.
- Reclassified `bad_move_assign_to_moved.lan` as `valid_move_assign_reinitialize.lan`; the previous “bad” label and checker divergence were inconsistent with the language's documented reinitialization rule. Added a branch-join fixture that reinitializes after `MaybeMoved`, and a negative self-assignment-from-moved fixture.
- Reworked `verify_selfhost_move_tracking.sh` into a positive/negative production-versus-self-hosted parity gate and registered it as `selfhost_ownership_reinitialization_parity_pass51`. Both checkers must accept whole-binding reinitialization and reject reads from moved values; native reinitialization runs pass ASan/LSan under Clang `-O0` and `-O3`.
- Source-level partial moves remain disabled in production. This pass resolves one targeted whole-binding ownership divergence only; field-level partial-move parity, complete frontend parity, reproducible bootstrap and remaining C++ production dependencies are still open.

## Pass 50 (16 October 2026): exact aggregate destruction accounting

- Added two whole-subaggregate fixtures for early-return and consume/reinitialize return paths, plus a terminal-trap fixture.
- Added `tests/runtime/ownership_arena_drop_counter.c` and `verify_partial_move_destruction_counts_pass50.sh`. The verifier inserts a test-only hook after each emitted `__lanner_arena_destroy` call; production runtime/backend semantics are unchanged.
- Exact counts passed: early return 3, reinitialize path 5, pre-trap 2, live subtree replacement 5 under both compilers, both branch-join outcomes 10 total, and loop continue/backedge/break 7 total. Normal paths pass ASan/LSan at Clang `-O0` and `-O3`; the trap path reaches the expected signal after exactly two Arena destruction events.
- Registered CTest `ownership_partial_move_exact_destruction_pass50`. Source-level partial moves remain disabled in production. Positive production/self-hosted ownership parity, complete frontend parity, reproducible self-hosting, full project CTest, and remaining C++ production dependencies remain open. See `PASS_50_REPORT.txt` and `WHAT_IS_LEFT_CURRENT_PASS_50.txt`.

## Pass 47 (16 October 2026): terminal traps and nested partial-move paths

- Added four positive test-only fixtures for a trap-containing branch with a normal reinitialization path, terminal trap after a field move, a three-level nested field move, and nested field moves combined with continue/backedge and break.
- Added `verify_partial_move_trap_nested_pass47.sh` and CTest `ownership_partial_move_trap_nested_pass47`. It checks production rejection, per-field drop flags, guarded cleanup, terminal `llvm.trap`/`unreachable` structure, and runtime behavior under Clang `-O0` and `-O3`.
- The trap-containing normal path and both nested-projection programs passed ASan/LSan with expected results 9, 17 and 17. The direct terminal-trap program reached the expected signal under ASan; leak detection is disabled for that process-terminating path. The moved field's runtime flag is verified cleared before the consuming call.
- A fresh Clang 17/Ninja build succeeded. Pass 44-47 partial-move tests passed 4/4; selected typechecker, ownership CFG, integration and memory-model tests passed 4/4. The production/self-hosted negative feature-gate test passed when run independently after a combined CTest invocation stalled at that target.
- Source-level partial moves remain disabled in production. Positive self-hosted checker parity, full frontend parity, full CTest, reproducible typed/recursive bootstrap and C++ production removal remain incomplete. See `PASS_47_REPORT.txt` and `WHAT_IS_LEFT_CURRENT_PASS_47.txt`.

## Pass 44 (16 October 2026): test-only end-to-end named-field move

- Added a separate, non-installed `lanner_partial_move_test` compiler whose frontend is built with a compile-time-only named-field move gate. The regular production `lanner` binary remains built without that macro and continues rejecting source-level partial moves.
- Added a positive source fixture that moves one owning struct field into a consuming function, reads an unaffected sibling, reinitializes the moved field, reads the replacement, and returns through owner cleanup.
- Added `verify_partial_move_test_only.sh` and CTest target `ownership_partial_move_one_place_runtime`. The test checks production rejection, per-field drop flags and guarded cleanup in LLVM, and actual program execution under ASan/LSan at Clang `-O0` and `-O3`.
- Clean Clang CMake/Ninja build succeeded for production/test compilers and focused test targets. The new runtime test plus typechecker, ownership CFG, integration, and memory-model tests passed 5/5; `ownership_cfg_test` passed 15/15. All eight existing partial-move rejection fixtures remain rejected by both normal checkers. Five existing field-drop fixtures remain ASan/LSan-clean at `-O0`/`-O3`.
- This verifies one straight-line positive partial move only. Branches, loops, early returns, `break`, `continue`, trap paths and nested moves still require successful positive sanitizer tests. Self-hosted semantic parity, full frontend parity, full CTest, reproducible typed/recursive bootstrap and C++ production removal remain incomplete.

## Pass 43 (16 October 2026): immediate per-place ownership snapshots

- Added a shared `OwnershipPlaceStateMap` and public read, observe, join, initialize, and move operations in the ownership CFG module. The fixed-point CFG solver and immediate typechecker now call the same per-place state operations instead of carrying separate place-map semantics.
- Expanded immediate ownership snapshots to preserve both root binding state and named-field projection states across structured branch snapshots and joins. Named-place reads use effective state for a projection and observed state for whole aggregates, so a field operation does not automatically consume the ownership state of unrelated siblings, while an aggregate read cannot silently ignore a moved descendant.
- Named-field reinitialization now checks that all ancestors remain initialized and restores only the replaced field subtree. Whole-binding initialization resets descendant place facts. Source-level partial moves remain rejected by both checkers.
- Fixed backend classification of `View<T>`/`EditView<T>` slice expressions: forming a borrowed view is not an owning indexed-element transfer and must not be sent through move/drop-flag lowering.
- Added a shared-operation regression; `ownership_cfg_test` passes 15/15. Selected CTest targets for typechecker, ownership CFG fixed point, integration, and memory model pass 4/4. Flow joins pass 13/13 cases; reinitialization, field drop flags, control-flow stress, short-circuit, per-place, partial-move gate, borrow places, nested origins, borrow CFG, borrow transfer, borrow transfer edges and cleanup control-flow verifiers pass when run individually. Native suites reported ASan/LSan success at Clang `-O0` and `-O3` for their covered valid ownership programs.
- A longer semantic-handoff verifier exceeded the execution window and is not reported as passing. `verify_selfhost_move_tracking.sh` still surfaces the known production-vs-self-hosted discrepancy: the production checker accepts one invalid assignment into a moved local that the self-hosted checker rejects. Full CTest, complete self-host ownership parity, typed/recursive bootstrap, and C++ production removal remain open.

**Safety gate:** there is still no claim that actual source-level partial-move programs passed sanitizer testing. The new per-place state integration is groundwork; keep user-facing partial moves disabled until a test-only path can run real partial-move programs through the complete branch/loop/reinitialization/return/break/continue/trap matrix under ASan/LSan at `-O0` and `-O3`, and until the self-hosted checker agrees semantically.

## Pass 42 (16 October 2026): place-to-runtime ownership transition bridge

- Generalized LLVM ownership transfer lowering to named-field places. A projected move clears only the corresponding field flag and recursively tracked descendants, while preserving the parent and disjoint siblings. Root moves still deactivate the root plus its field subtree; field replacement reactivates only the replaced subtree.
- Kept source-level partial moves disabled. Indexed/sliced owning moves and moves through references fail closed in lowering, because element flags and origin-aware referent flags do not exist yet.
- Added seven partial-move rejection fixtures spanning branch, loop plus reinitialization, early return, break, continue, nested projections, and trap paths. The new verifier builds the Lanner-written checker and confirms production/self-hosted rejection with the same core diagnostic across all seven, plus the original direct case.
- Added a native field-reinitialization fixture spanning branch alternatives, early return, loop continue/break, and a compiled trap branch. Five native field-drop fixtures pass AddressSanitizer/leak detection at Clang `-O0` and `-O3`.
- Expanded `ownership_cfg_test` to 14 cases, including nested-field reinitialization across a loop backedge and ownership isolation for a terminal trap path. Fixed an LLVM cleanup-label/SSA-name collision found while building `bodycheck_dump.lan`.
- Focused field-drop, partial-move gate, selfhost move-tracking, and ownership control-flow stress scripts pass when run individually. One combined CTest selection exceeded its execution window; full CTest is not claimed.
- Immediate production ownership state is still binding-level, and the Lanner-written checker has only matched the rejection gate for these cases. Do not enable source-level partial moves until per-place checker parity and ASan/LSan tests on actual partial-move programs pass. Full frontend parity, typed/recursive bootstrap, and C++ removal remain open.

## Pass 41 (15 October 2026): per-field runtime drop flags and deterministic field cleanup

- Added per-field `i1` drop flags to `LocalBinding` for each owning named struct field and recursively for nested named struct fields. Relative projection keys are stable paths such as `inner.leaf`.
- Cleanup of a struct checks each field flag, skips inactive fields, and clears an active flag before recursively destroying that field. Nested struct cleanup uses the matching nested field flags; embedded arrays and Optional/Result payloads remain whole-field cleanup units.
- Whole-binding moves deactivate root and field flags. Whole-value initialization/reinitialization activates the full projection subtree. Named-field assignment reactivates only its assigned path and descendants, not unrelated siblings.
- Added `tools/verify_backend_field_drop_flags.sh`, three positive native fixtures, and CTest `backend_field_drop_flags`. Four native programs passed AddressSanitizer/leak detection at Clang `-O0` and `-O3`; the existing partial-move negative fixture remains rejected.
- Optimized `verify_backend_cleanup_control_flow.sh` to compile the unchanged C runtime once and reuse its object for all sanitizer fixtures. The cleanup-control-flow and field-drop-flag targets pass, as do focused per-place and borrow-place ownership checks (4/4 selected CTests).
- Clang CMake/Ninja build passed for `lanner` and `ownership_cfg_test` with `CMAKE_CXX_FLAGS_RELEASE='-O0 -DNDEBUG'`. A GCC Release build exceeded the command window compiling large translation units; no compiler error was returned.
- Full CTest, frontend/diagnostic parity, typed/recursive bootstrap and C++ removal remain open. Source-level partial moves remain rejected; arrays/elements, Optional/Result payload internals and raw-pointer aliasing are not tracked at finer granularity.

## Pass 40 (15 October 2026): transfer-aware exit coverage and scoped-origin assignments

- Added adversarial transfer fixtures for conditional rebinds, successive rebinds, early-return versus fallthrough, `unsafe` scope plus `break`, and conflicting owner access before the destination view's last use.
- Fixed a lifetime escape: a View borrowed from a payload binding created by a consuming `take` guard could previously be assigned into a longer-lived outer binding. Assignment checks now compare local origin scope with the destination scope, including nested aggregate origins, and fail closed when a Local origin cannot be resolved.
- Added `tools/verify_ownership_borrow_transfer_edges.sh` and CTest target `ownership_borrow_transfer_edges_contract`. The verifier passed five native programs (exit statuses 22, 3, 19, 39, 24) and two expected rejections.
- Existing transfer, borrow-CFG, borrow-place, nested-origin, flow-join, per-place, reinitialization, extraction, short-circuit, control-flow stress, and supported self-hosted function-body/origin scripts passed individually.
- Full CTest and bootstrap are not claimed. A batched verifier command exceeded the execution window; focused scripts passed when isolated. Source partial moves remain disabled pending per-field drop flags/destruction; self-hosted transfer CFG parity, full diagnostics/frontend parity, typed/recursive bootstrap, and C++ removal remain open.

## Pass 39 (15 October 2026): path-sensitive borrow-token transfers

- Added `BorrowRecord::holderBindingId`, separating stable borrow-token identity from the binding that currently owns the token.
- Added a `Transfer` borrow-CFG event. The fixed-point solver changes the holder on the executing path; joins retain holder alternatives, and End events only release the matching token/holder pair.
- Scope-exit and last-use cleanup now reconstruct candidate loans from Begin/Transfer history and emit holder-specific End events. Cleanup from the source scope is a no-op on paths where the loan moved outward, but it still ends the token on paths where the source binding retained it.
- Added direct solver tests for old-holder cleanup, destination cleanup, and path-dependent holder joins. Added a native positive fixture (exit status 10) where an inner `EditView` moves to an outer binding across `break`, then the owner is written after the view's last use. A companion fixture rejects a conflicting write before last use.
- Added `ownership_borrow_transfer_contract` to CTest. The production compiler, `borrow_cfg_test`, and all configured test targets built. The direct borrow solver passed 10/10; borrow-CFG, borrow-place, per-place, short-circuit, control-flow stress, payload extraction, reinitialization, and self-hosted borrow-origin tests passed individually.
- A multi-test CTest selection timed out while entering sanitizer-heavy suites; later isolated reruns passed for short-circuit, control-flow stress, payload extraction, and reinitialization. ABI 2 CTest exceeded its execution window and is not claimed as passing. Full CTest and bootstrap remain unverified.
- This does not enable partial moves. Dynamic index/slice and raw-pointer aliasing remain conservative; self-hosted borrow-CFG parity, frontend/diagnostic parity and native bootstrap remain open. Production compiler/driver and LLVM backend still depend on C++.

## Pass 38 (15 October 2026): lexical borrow cleanup on abrupt exits

- Fixed a CFG cleanup gap where nested `break`/`continue` could bypass End events for borrows created in an enclosing `if` scope or `unsafe` block.
- `popCheckedScope()` now preserves lexical End events from borrow-begin history if a later last-use End is reachable only on ordinary fallthrough; active loans held by an outer binding are not ended by the inner scope.
- Added separate normal/break/continue cleanup nodes for `if` and `unsafe` scopes. Cleanup remains exact-token and safe to repeat when a loan already ended on the path.
- Added three integration regressions: nested `if` break, nested `if` continue, and `unsafe` block break. The Pass 37 compiler rejected all three; Pass 38 accepts and runs them with exit status 18.
- Fresh CMake/Ninja build passed and focused CTest passed 9/9. Borrow-place, nested-origin, flow-join, reinitialization, payload-extraction, short-circuit, control-flow stress, and supported self-hosted body/origin suites passed individually.
- Full CTest, complete parity and bootstrap remain open. The general backend-reference and SemanticModule handoff verifiers were not rerun in this pass. Dynamic index/slice and raw-pointer aliasing remain conservative; partial moves remain disabled pending per-field destruction; the production implementation remains C++-dependent.

## Pass 37 (15 October 2026): per-edge borrow CFG fixed-point analysis

- Added `BorrowCfgEvent` and `solveBorrowCfg` to propagate borrow-token records over the production compiler's AST-derived CFG with a worklist, successor joins and loop backedge convergence.
- Preserved branch-specific places and token identities at joins; ending one token no longer removes another token that happens to reference the same owner/place.
- Added borrow begin/end, shared access, exclusive access and move events to the graph, including source place paths and borrower-token IDs. Conditional guard starts, loop-iteration starts and scope-exit ends are attached to matching CFG nodes.
- Moved conflict diagnostics to the post-convergence validation pass to avoid path-order-dependent errors while predecessor states are still incomplete.
- Added seven direct solver tests and two integration fixtures: loop-local `EditView` release before a backedge is accepted; a loop-carried active borrow conflict is rejected. Added `borrow_cfg_fixed_point` and `ownership_borrow_cfg_contract` tests.
- Focused CTest passed 9/9 for typechecking/integration/memory model and ownership CFG/per-place/nested-origin/borrow-place contracts. The direct borrow CFG suite passed 7/7.
- Ownership joins, reinitialization, short-circuit, control-flow stress, payload extraction, self-hosted borrow-origin/function-body, backend return-origin/reference-return, ABI 2, seam, aggregate and globals/string verifiers passed individually. The general backend-reference and SemanticModule handoff verifier scripts exceeded their execution windows and are not claimed as passed.
- Full CTest, full frontend/diagnostic parity, typed bootstrap and recursive native bootstrap remain incomplete. The self-hosted checker retains a documented conservative aggregate-origin divergence, dynamic index/slice aliasing remains conservative, source-level partial moves remain disabled, and the production compiler/backend still depend on C++.

## Pass 36 (15 October 2026): per-place borrow-state joins

- Added stable `borrowerTokenId` metadata and `alternateBorrows` to preserve path-dependent borrow alternatives while distinguishing overlapping same-place tokens.
- Added borrow snapshots for structured branch checking. `if` branches are analyzed from the same incoming borrow state, with reachable fallthrough states unioned at the join; missing `else` adds the unchanged input. Guard and loop continuation use conservative state joins.
- Refined root-access checks so a mutable borrow of `pair.left` does not automatically block access to disjoint `pair.right`, while a direct whole-root or collection-root borrow still rejects potentially overlapping access.
- Added `tests/bootstrap/borrow_state/`, `tools/verify_ownership_borrow_places.sh`, CTest `ownership_borrow_places_contract`, and memory-model tests for ancestor/descendant overlap, sibling disjointness, index/slice conservatism, and borrow-token identity.
- Fresh `lanner`/test build passed. Focused CTest passed 5/5: ownership CFG, memory model, per-place ownership, nested origins, and borrow-place contract. Ownership-flow joins and ownership reinitialization verifiers passed. The payload-extraction verifier passed standalone (12 typecheck cases, 9 native runs, 6 sanitizer scenarios at both optimization levels) after an earlier combined invocation timed out.
- Limits: borrow joins are structured/conservative rather than a complete per-edge CFG solver; dynamic index/slice aliasing remains conservative; source partial moves remain disabled until field-level drop flags/destruction exist. Full CTest, complete frontend parity, typed/recursive bootstrap, and C++ removal remain outstanding.

## Pass 35 (15 October 2026): nested aggregate borrow-origin projections

- Added per-field-path nested origin metadata to `TypeNode`, including explicit completeness and direct-vs-opaque origin information; parser, typechecker and LLVM clone paths preserve it.
- Struct literals now attach borrowed-storage origins under named field paths. Nested struct maps are rebased beneath the outer field, while opaque/generic payloads remain conservatively attached to their containing subtree.
- Named field reads project only the selected subtree when metadata is complete, restoring a field View/reference's own origin and preventing unrelated sibling fields from causing false short-lived-origin escapes.
- Named-field assignments replace origin metadata beneath the assigned projection and rebuild the flat conservative summary when possible.
- Added two positive nested-origin programs and a negative local-origin escape fixture, plus `tools/verify_ownership_nested_origins.sh` and CTest target `ownership_nested_origin_projection`.
- Fresh build and focused ownership CTest passed; self-hosted borrow-origin/function-body checks and backend reference, return-origin, aggregate and ABI 2 verifiers passed individually. A combined backend command timed out before its standalone rerun passed; full CTest and complete semantic parity are not claimed.
- Remaining: general per-place borrow-state analysis, index/slice disjointness, per-field destruction/drop flags, self-hosted origin parity, full bootstrap and eventual C++ removal.

## Pass 34 (15 October 2026): named-field per-place ownership states

- Extended the ownership CFG's sparse state map from binding-only keys to stable binding identity plus a relative dot-separated named-field path. Untracked projections inherit their nearest ancestor state.
- Joins now preserve per-field `Moved`/`MaybeMoved` facts; reads of an aggregate are rejected when a descendant is unavailable. Reinitializing a field clears that field's subtree, but does not restore siblings or a moved parent.
- Named-field reads emit projection-aware CFG events and named-field assignments emit field-initialization events. Index/slice projections remain root-conservative.
- Changed diagnostics to validate after fixed-point convergence, so transient single-predecessor worklist states do not cause path-order-dependent errors.
- Expanded the direct solver suite to 12 tests and added `tools/verify_ownership_per_place.sh`, with `ownership_per_place_contract` registered in CTest. Two field-read/write native fixtures return 40 and 29; implicit extraction of a non-Copy field remains rejected.
- The per-place, CFG fixed-point, flow-join, reinitialization and control-flow stress CTest targets passed in focused runs; standalone control-flow/short-circuit verifiers and the supported self-hosted function-body corpus also passed. A combined selected CTest run and a later standalone reinitialization rerun hit execution limits; a full-suite pass is not claimed.
- Remaining: per-place borrow/origin analysis, index alias/disjointness, per-field drop flags/destruction before partial moves, full CTest/frontend parity/bootstrap, and C++ removal.

## Pass 32 (15 October 2026): short-circuit expression ownership flow

- Associated ownership read/move events with their originating AST expressions and extended the production CFG builder to split logical `&&` / `||` RHS evaluation from its short-circuit path.
- Literal left operands eliminate unreachable RHS ownership effects (`true || consume(owner)` and `false && consume(owner)` preserve the owner). The RHS remains type-checked; dynamic conditions conservatively join skipped and executed ownership states.
- Fixed sequential typechecker-state leakage from a conditionally evaluated RHS by merging the post-left and post-right ownership snapshots, with literal-left pruning for guaranteed skip/execute cases.
- Added `tests/bootstrap/ownership_short_circuit/` and `tools/verify_ownership_short_circuit.sh`: six typecheck cases, four native executions, and three AddressSanitizer/leak scenarios at `-O0` and `-O3`. Dedicated CTest `ownership_short_circuit_contract` passed 1/1.
- The compiler and `ownership_cfg_test` built. `ownership_cfg_fixed_point`, `ownership_flow_outcomes`, and `ownership_reinitialization_contract` passed. A combined CTest invocation exceeded the execution window while running the sanitizer-heavy prior payload-extraction target; no full-suite pass is claimed.
- Remaining limitations: binding-level rather than per-place ownership, no complete exceptional/trap-edge model, no full borrow-state solver, and no C++ removal. Full CTest, all-stage frontend parity and bootstrap remain outstanding.

## Pass 27 (15 October 2026): branch-sensitive static ownership joins

- Added `MaybeMoved` and stable-binding ownership snapshots to the production typechecker. `if` branches are checked from a common entry state; joins account for reachable states, missing `else` branches, and return-only paths.
- Added conservative ownership joins for while/range/collection loops and guard paths. A move-then-break edge is retained instead of silently lost; return-only loop bodies do not poison the zero-iteration continuation.
- Updated the Lanner-written restricted body checker to use independent branch snapshots and merged moved-state outcomes.
- Added `tools/verify_ownership_flow_joins.sh`, eight ownership-join cases, and the `ownership_control_flow_joins` CTest target. Focused CTest passed 4/4 with the self-host body, move tracking and Pass 26 cleanup suites.
- Full CTest, whole-repository frontend parity, typed self-host bootstrap and recursive native bootstrap were not completed. The ownership analysis remains conservative: separate break/continue edge states, MaybeMoved reinitialization, partial moves, general borrow-state joins, and full CFG dataflow remain open.

## Pass 25 (15 October 2026): proof-gated reference-return lowering

- Added a narrow LLVM reference-return ABI for references proven to come unchanged from one reference parameter. LLVM opaque `ptr` is used for the result and parameter. A returned reference can initialize a caller-local reference only for a supported direct borrow of a live local place.
- Added whole-module reference-return validation, including uncalled functions, against SemanticModule v4 body statuses, origin indices, return/parameter mode and base type, and `SEM_BORROW_ESCAPE_RETURN_PARAM` policy. Existing caller alias checks remain active.
- Added `tools/verify_backend_reference_returns.sh` and CTest target `backend_reference_returns`. Identity return plus caller-local mutation returns 41 at `-O0`/`-O3`; a branch-consistent return of parameter index 1 returns 51 at both optimization levels. Uncalled local escape, alias via returned reference, and unproven forwarded return stay rejected.
- Backend seam, ABI 2, scalar LLVM, semantic handoff v4, return-origin, globals/strings, aggregates and existing reference verifiers passed standalone; the new reference-return CTest passed 1/1. Full CTest, typed bootstrap, all-file frontend parity and recursive native bootstrap were not completed.
- Ownership/destruction cleanup, reference-bearing aggregates, raw pointers, full lifetime solving, production driver migration and C++ removal remain future work.

## Pass 24 (15 October 2026): body-proved reference return origins

- Bumped the parser-free semantic handoff from v3 to v4 and added a conservative return-origin proof for functions that return one of their reference parameters unchanged.
- The proof requires every scanned reference return to name the same reference parameter and match its borrow mode. Local aliases, mixed parameter origins, fresh borrows, projections, returned calls and unsupported statement forms stay unverified.
- The selected parameter summary uses `SEM_BORROW_ESCAPE_RETURN_PARAM`; other parameters remain no-escape. Snapshot validation recomputes and compares body status, return-origin index and escape policy.
- Added `tools/verify_backend_return_origins.sh` and positive/tamper/mixed-origin/local-alias fixtures. The direct identity case validates; tampered origins are rejected; unsupported variants remain unverified. Existing reference (109/33/41), aggregate, static/string, scalar and ABI regressions passed independently.
- Fresh CMake/Ninja `lanner` target build passed using a test-only Release `-O0 -DNDEBUG` override. Focused seam/handoff/return-origin CTest passed 3/3, and scalar/ABI CTest gates plus reference/aggregate/globals scripts passed. A broader sequential CTest invocation again stalled at the handoff target even though the handoff test passed separately; full CTest is not claimed. Typed bootstrap, full frontend parity and recursive bootstrap were not run.
- The AST LLVM backend still rejects consuming return-origin summaries; reference-return lowering, ownership/drop cleanup, driver migration and C++ removal remain future work.

## Pass 23 (14 October 2026): body-validated borrow no-escape contracts

- Bumped the frontend-independent semantic handoff to version 3. `SemanticBorrowSummary` now records a `bodyValidationStatus` that is computed from the current function body and validated call edges rather than being assumed from its declaration.
- Added a bounded no-escape body scanner for supported expressions/statements. It rejects borrowed values escaping through return/storage/unsupported contexts, validates reference forwarding against already-validated callee summaries, and performs conservative origin/mutability conflict checks.
- Added fixed-point status propagation over callee edges. Safe one-reference forwarding wrappers can be validated transitively; recursive forwarding cycles, extern/unsafe callees, and unsupported function bodies stay unverified and are rejected by backend call preflight.
- Adapter validation recomputes the body statuses against the current AST; the contract test proves a forged/downgraded status invalidates the snapshot.
- Native reference verification passes existing 109 and disjoint-reference 33 fixtures and adds verified forwarding (41) at `-O0`/`-O3`, plus fail-closed rejection for recursive unvalidated summary cycles. Semantic handoff v3 native execution returns 20 at both optimization levels.
- Verified standalone backend seam, ABI 2, scalar LLVM, globals/strings, aggregates, references, semantic handoff v3, static initializers, function-body, move-tracking, and borrow-origin suites. The new `backend_semantic_handoff_v3` CTest passed individually. The typed-frontend script hit the time limit during the stage-0-to-selfhost-compiler stage; full CTest, fresh all-file parity and recursive native bootstrap are not claimed.
- The custom backend remains opt-in; production compiler and full LLVM code generator still depend on C++.

## Pass 22 (14 October 2026): semantic borrow and lifetime contracts

- Upgraded the frontend-independent `SemanticModule` contract to version 2 with lexical module/function/branch/loop regions, symbol lifetime-region IDs, per-node borrow-origin facts and one borrow summary per reference parameter.
- Added shape validation for dense region records, parent/owner relationships, symbol region ownership, borrow-fact invariants and exact coverage of reference parameters. The frontend adapter validates these records against current AST scope structure, declaration ownership, reference origins and parameter position/type.
- Updated native-backend preflight to consume the semantic borrow summaries at call sites. It validates reference modes, rejects known overlapping origins if either borrow is exclusive, and rejects unknown-origin multi-reference calls involving exclusive borrows rather than guessing they are disjoint.
- Added corruption cases for wrong in-range lifetime regions, parameter positions and borrow-origin symbols, plus a native reference-parameter forwarding case. Semantic handoff executable returns 20; reference fixture returns 109; disjoint local-root mutable borrows return 33, each at Clang `-O0` and `-O3`.
- Verification: standalone semantic handoff, reference, scalar LLVM, globals/strings, aggregate, ABI/seam, static-initializer, body-checker, move, borrow-origin and typed-frontend suites passed. All seven focused backend CTest targets passed individually. A combined sequential CTest invocation timed out when entering semantic-handoff/reference tests despite isolated success. Whole-repository lexer/parser parity passed over 490 `.lan` files; the latest all-mode sweep timed out during comptime, so repository-wide comptime/declaration parity is not claimed. Full CTest and recursive native bootstrap were not run.
- The handoff is not a general interprocedural region/points-to solver; reference return, rebinding, raw pointers, managed owners and drop glue remain unsupported. The AST backend remains opt-in and LannerLang is not C++-free.

## Pass 21 (14 October 2026): non-escaping scalar references in the AST LLVM backend

- Added bounded `&T`/`&mut T` lowering for scalar/string-valued local places, reference parameters and local reference slots; referents can be read/written transparently, including scalar fields in flat structs and scalar elements of fixed arrays.
- Added local borrow-origin tracking and conservative alias checks. Same-origin mutable borrows and shared-plus-mutable borrows are rejected, while distinct-root mutable arguments remain supported.
- Added support for standalone void calls so mutation functions can be called as statements. Non-void discarded expressions remain rejected.
- Added `tools/verify_backend_references.sh` and `tests/bootstrap/backend_references/valid.lan`; native execution returns 109 at `-O0`/`-O3` and a disjoint mutable-reference call returns 33 at both optimization levels. Negative tests cover returns, shared writes, mutable-borrowing constants, aliases, local-origin conflicts, rebinding, raw pointers, and shorter-scope attempts.
- All seven focused backend CTest targets passed individually. Static initializer, body-checker, move/borrow, typed frontend and backend suites passed; all-file lexer/parser/comptime parity passed over 490 `.lan` files. Whole-repository declaration parity hit the command limit; the updated fixture passed all four focused frontend parity modes.
- Full CTest and recursive native bootstrap were not run. Borrow origin IDs are checker-local, incoming reference parameter origins are not represented in the semantic handoff, alias analysis conservatively treats subplaces under one root as potentially overlapping, and general drop glue remains unimplemented. The production toolchain still depends on C++; Lanner is not C++-free.

## Pass 18 (14 October 2026): versioned semantic handoff v1

- Added `selfhost/backend/semantic_model.lan`, a parser-free semantic data contract with dense snapshot-local type and symbol IDs, semantic node facts, an owned text pool, explicit completeness, and source-location records.
- Added `selfhost/backend/semantic_handoff.lan` as the current frontend adapter. It freezes ABI 2 types and Pass 17 bindings into the contract, and validates the handoff against AST structure, type annotations, parser text, and binding owners before LLVM generation.
- Updated AST LLVM lowering to use semantic symbol IDs for variable accesses and direct-call targets and semantic type IDs for code-generation type selection. Existing AST node IDs survive only as adapter/debug locators.
- Added `tests/bootstrap/semantic_handoff_contract_test.lan` and `tools/verify_backend_semantic_handoff.sh`, covering malformed IDs/links, cyclic sibling lists, invalid text ranges, detached declarations, incorrect in-range symbols, stale AST/type/binding snapshots, and native execution returning 20 at `-O0` and `-O3`.
- Verified backend CTest gates 4/4, custom scalar backend regressions, ABI 2, backend seam, static initializer, function-body, move tracking and borrow-origin suites, plus frontend lexer/parser/comptime/declaration parity over 487 `.lan` files with zero mismatches per mode.
- Full CTest and the recursive native bootstrap were not run. This is a bounded semantic contract, not complete typechecker parity: IDs are snapshot-local, source end locations are provisional, and the freshness envelope still has adapter-specific stamps. Lanner remains not C++-free.

## Pass 17 (14 October 2026): AST binding identities for the native backend

- Added `Parser.nodeBindingByNode`, aligned with AST nodes, and resolved each supported variable reference/write target to its declaration-node ID during custom-backend preflight.
- Added explicit `bindingId` to scalar backend bindings. Name lookup now happens during lexical resolution only; LLVM loads/stores use the ID mapping, preserving nested and sibling-scope shadowing without re-resolving names during emission.
- Added type-agreement checks between every supported identifier/assignment and the owning declaration's type, plus validation of range-loop binding identities. The backend refuses inconsistent mappings before emitting LLVM.
- Expanded `tools/verify_backend_scalar_llvm.sh` with nested parameter/local shadowing, sibling-branch locals, and writes to an outer binding. It returns expected status 28 at Clang `-O0` and `-O3`; previous statuses 63/45/59/98 and arithmetic trap tests remain green.
- Verified the backend CTest trio (3/3), seam/ABI/static-initializer/function-body/move/borrow scripts, and four frontend parity modes across 483 `.lan` files with zero mismatches each. The production `lanner` target was rebuilt successfully after an initial all-target build invocation was interrupted. Full CTest and recursive native bootstrap were not run.
- Binding IDs are parse-session AST node indices, not persistent canonical symbols; the full semantic handoff, broad aggregates/memory lowering, ownership cleanup, driver migration, and C++ removal remain future work. Lanner is not C++-free.

## Pass 16 (14 October 2026): checked division, remainder, and shifts

- Enabled signed/unsigned integer division and remainder in the opt-in AST-directed LLVM backend, with explicit runtime guards for divide/remainder by zero.
- Added the signed minimum divided or remaindered by `-1` guard for every supported signed integer width (i8/i16/i32/i64/i128). The dangerous `sdiv`/`srem` is emitted only in a successor block reached when the invalid condition is false.
- Enabled left/right shifts. Signed counts less than zero and all counts greater than or equal to the operand width branch to `llvm.trap`; unsigned counts at or above the width also trap. Signed right shift uses `ashr`; unsigned right shift uses `lshr`. Left-shift result bits retain the backend's defined modular behavior (no `nsw`/`nuw` flags).
- Added dedicated `arith.trap.N` and `arith.ok.N` control-flow blocks. Invalid runtime operands cannot reach the LLVM arithmetic operation, including after optimization.
- Expanded `tools/verify_backend_scalar_llvm.sh`: valid signed/unsigned division, remainder, left/right shifts and executable result 98 at Clang `-O0`/`-O3`; runtime trap cases for signed/unsigned zero divisors, signed minimum/-1, negative shift counts, and counts at or above width. Signed-min division is exercised at i8/i16/i32/i64/i128.
- Fresh Release CMake build passed. The backend CTest trio passed 3/3; the eight C++ unit tests passed 8/8. Standalone backend seam, ABI 2, static initializer, function-body, move-tracking and borrow-origin suites passed. Frontend lexer/parser/comptime/declaration parity passed over all 483 `.lan` files with zero mismatches in every mode.
- Full CTest and recursive native bootstrap were not run to completion in this pass. Existing documented move-analysis divergence and conservative borrow-origin false reject remain.
- The custom backend remains opt-in. Lanner is not C++-free; aggregates, globals/static data, strings, pointer/reference memory operations, ownership cleanup, broader target ABI, diagnostics parity, and driver/project-tool migration remain open.

## Pass 15 (14 October 2026): lexical scopes and integer range loops

- Added scope-aware scalar bindings to the opt-in AST-directed LLVM backend. Block-local declarations
  in `if`/`else`, `while`, and `for` bodies have lexical visibility and can shadow outer bindings; their
  metadata is deactivated at scope exit. The loop variable is immutable and does not escape the range.
- Changed entry-block allocation to walk each function's own AST statement tree, including nested
  scopes. This fixes cross-function slot collisions caused by per-function slot IDs being scanned as
  though they were module-global IDs.
- Added half-open `start..end` and inclusive `start..=end` integer range lowering. Bounds are evaluated
  once in source order; signed/unsigned comparisons match the bound type; `continue` targets the range
  latch and `break` targets its exit; nested ranges work.
- Inclusive ranges compare the induction variable with the saved endpoint before incrementing, avoiding
  wraparound at inclusive upper bounds. Regression coverage includes `i32` maximum and `u8` maximum.
- Expanded `tools/verify_backend_scalar_llvm.sh` with local shadowing/scope tests, range edge cases,
  bound-once checks, and negative tests for scope escape, loop-variable mutation, non-range iteration,
  mixed bound types, invalid exits, and still-unchecked operators. The new executable returns 59 at both
  Clang `-O0` and `-O3`; the existing scalar and CFG tests continue returning 63 and 45.
- Built the production C++ compiler from this source tree, passed the backend seam/ABI 2 gates and the
  static-initializer/function-body/move/borrow suites. Frontend lexer/parser/comptime/declaration parity
  passed over 483 `.lan` files with zero mismatches in each mode. All eight selected CTest gates passed
  across separate runs; the full CTest suite and recursive native bootstrap were not completed.
- This remains an opt-in restricted backend. The production compiler still relies on C++; checked
  division/remainder/shifts, aggregates, data/memory lowering, ownership cleanup, complete target ABI,
  diagnostics parity, and the driver/tooling migration remain outstanding.

## Pass 14 (14 October 2026): typed-AST control flow and explicit basic blocks

- Extended `selfhost/backend/llvm_scalar.lan` with direct AST lowering for `if`/`else`/`elif`, `while`, early `return`, `break`, and `continue`. Nested while loops keep a stack of loop condition/end labels, so `break` and `continue` target the innermost loop.
- Marked actual `elif`/`else if` chains in parser AST flags so the emitter can distinguish them from an ordinary `else:` block that starts with an `if`; the AST dump stayed byte-identical in the parser parity sweep.
- Defined the backend's initial mutable-value model as entry-block stack slots for parameters and top-level locals. Identifiers load from slots and assignments store to them, preserving values across branch merges and loop iterations without incomplete phi-node construction.
- Added recursive preflight flow analysis. It validates boolean branch/loop conditions, loop-exit placement, unreachable statements, and all-path returns for non-void functions before emitting any LLVM. Local declarations inside conditional/loop scopes and `for` ranges remain rejected until lexical binding IDs and range semantics are modeled.
- Expanded `tools/verify_backend_scalar_llvm.sh` with branch mutation, dual-return paths, while loops, nested loops, innermost break, continue, invalid break, and nested-declaration fail-closed cases. The generated CFG program returns **45** at both `-O0` and `-O3`; the original scalar test still returns **63**.
- Standalone gates passed: scalar/control-flow LLVM execution; backend seam isolation; ABI 2 contract; static initializer corpus (1 valid and 13 invalid); function-body corpus; move tracking; and borrow-origin/escape checks. The latter two retain their documented divergences against the production C++ checker.
- Verification limits: the Lanner dispatcher was compiled with an existing development `lanner` binary, not a fresh build of the source archive. The three focused CTest gates passed 3/3. Frontend lexer/parser/comptime parity passed across 483 `.lan` files with zero mismatches; the complete four-stage script timed out during declaration parity. Full CTest and recursive native bootstrap were not run for this pass.
- Lanner remains **not C++-free**. The new backend is opt-in and still lacks `for` ranges, scoped declarations, checked division/remainder/shifts, aggregates, strings, global/static storage, pointer/memory lowering, ownership cleanup, full target ABI behavior, and complete feature/diagnostics parity.

## Pass 13 (14 October 2026): first AST-directed LLVM backend slice

- Added `selfhost/backend/llvm_scalar.lan` and wired the opt-in custom backend entry point to it. It consumes parser nodes and the validated BACKEND_ABI 2 table; it does not reconstruct expressions by scanning source ranges.
- Added fail-closed whole-module preflight for non-extern, non-unsafe scalar functions, scalar parameters and returns, straight-line local declarations/reassignments, decimal integer/bool literals, supported unary operations, add/subtract/multiply, bitwise operations, comparisons, integer scalar casts, and direct user-function calls. The entry-point ABI is restricted to `main() i32`.
- Added scalar type and decimal-literal range checks. Nested-call arguments are evaluated in source order before the call instruction is emitted. Generated LLVM compiled with Clang and the executable returned **63** as expected.
- Added negative cases for unsupported control flow, non-decimal literals, division, remainder, left shift, and right shift. Every case fails during preflight before any LLVM `define` is emitted. Division/remainder and shifts remain disabled until divide-by-zero, signed division overflow, and shift-range obligations are explicitly lowered.
- Added `tools/verify_backend_scalar_llvm.sh` and the `backend_scalar_typed_ast_llvm` CTest gate. CMake configure succeeded, and `ctest -N` lists the scalar backend test along with the seam and ABI 2 tests.
- Passed in standalone runs: scalar LLVM execution/rejection gate, backend seam gate, ABI 2 contract verifier, static-initializer suite (1 valid and 13 invalid), function-body suite, move-tracking suite, and borrow-origin suite. Move tracking retains a documented production C++ checker divergence, and borrow-origin analysis retains a documented conservative aggregate false reject.
- Verification limits: a fresh CMake configure succeeded but a fresh source build was not run. The complete frontend declaration-parity sweep, full CTest suite, and recursive native bootstrap were not run for this pass. The Lanner-written dispatcher was compiled with an existing development compiler binary, not a compiler freshly built from this archive.
- This remains an opt-in scalar backend prototype. The normal compiler still uses C++ for the authoritative driver, semantics, and production LLVM code generation. Control-flow graphs, memory/aggregate lowering, drop glue, complete diagnostics parity, drivers, and project generators remain unfinished.

## Pass 12 (14 October 2026): validate the BACKEND_ABI 2 contract

- Added a recursive ABI 2 type-tree validator covering string-table bounds, `NK_Type` references, nested type lists, unknown flag bits, reference/raw-pointer flag consistency, fixed/dynamic array metadata, unsafe function types, linked-list bounds, and recursion/cycle limits.
- The table validator checks that node IDs/states are aligned with the parser's authoritative annotations, every resolved node points to a well-formed type tree, state 0/2 never exposes a type ID, counters match the node rows, and `complete` is exactly equivalent to zero unresolved expressions.
- Added `backendResolvedTypeId`, a consumer-safe accessor that returns a type ID only for state 1. The opt-in dispatcher validates the table before invoking a backend; invalid metadata is rejected before lowering.
- Added nested generic, optional, array, reference, raw-pointer, and unsafe function type shapes to the ABI fixture. Added `tests/bootstrap/backend_abi2_contract_test.lan`, which deliberately corrupts type IDs, nested type links, flags, state/id pairs, completeness metadata, and summary counters and confirms the validator rejects them.
- Extended `tools/verify_backend_abi2.sh` to check complete and partial tables and run the corruption tests. Updated the seam audit to allow the explicit test harness without permitting imports from the default compiler path.
- Verified: ABI 2 contract script; backend seam gate; static-initializer suite (1 valid and 13 invalid cases); function-body suite; move-tracking and borrow-origin gates; frontend lexer/parser/comptime/declaration parity across 482 `.lan` files with zero mismatches in every mode; backend ABI and seam CTest gates (2/2). A broader filtered CTest batch timed out while entering the function-body test, although its standalone verification script passed. Full CTest, native worker rebuilds, and recursive native bootstrap were not run in this focused pass.
- Lanner remains dependent on C++ for the production compiler, LLVM code generator, driver, and project generators. The custom backend is still not-ready; ABI validation is a gate for future code generation, not a C++ replacement.

## Pass 11 (14 October 2026): static-initializer types in BACKEND_ABI 2

- Routed static initializer inference through a type-recording wrapper, so each proven expression in a supported constant initializer publishes its resolved type into the existing node-indexed ABI 2 table.
- Added a strict publication predicate for literals, `null` with a raw-pointer expected type, validated function-address initializers, unary/binary operators, casts, arrays, and struct literals. A parent expression is not marked resolved unless its expression children are already resolved; legacy fallback results for unsupported identifiers/expressions are not exposed as authoritative types.
- Expanded ABI fixtures to cover scalar and nested static expressions, arrays, struct fields, casts, function addresses, pointers, `Atomic`, and comparisons. Kept a separate fixture proving that a body containing unsupported `Ok(...)` construction remains partial.
- Updated `tools/verify_backend_abi2.sh` to require complete static-expression typing while preserving an explicit unresolved-state regression.
- The production C++ `lanner` target built successfully. The ABI 2 verifier, backend seam, static-initializer corpus, complete current function-body fixture suite, move-tracking, and borrow-origin/escape gates passed. The full CTest suite, all-four-stage broad frontend sweep, and native recursive bootstrap were not rerun for this focused pass.
- Lanner is still not C++-free. This change improves semantic data supplied to future backend work; it does not replace the production LLVM code generator or typechecker.

## Pass 9 continuation (14 October 2026): bounded borrow origins and escape checks

- Added a first bounded origin model to `selfhost/frontend/bodycheck.lan`: direct reference/View aliases,
  slices, and address-of expressions can carry an origin; returned references/views must be tied to a
  reference/View parameter. Returns tied to local storage, owned-by-value parameters, or an unknown origin
  fail closed.
- Added recursive type scanning for borrow-bearing arrays, optionals, generic payloads, and struct fields.
  Storage, passing, returning, and moving of aggregates with untracked nested borrow origins are rejected
  until those origin paths are modeled. One locally scoped aggregate case is intentionally over-rejected
  relative to the C++ checker; a dedicated test records that conservative divergence.
- Added function-local comptime evaluation for the bounded body checker, with lexical block scope and
  shadowing. Fixed the three known native-checker false accepts `view_methods`, `view_empty`, and
  `comptime_bool`; all now match the current production checker’s rejection behavior.
- Added borrow-origin/escape fixtures and `tools/verify_selfhost_borrow_origins.sh`, registered the test
  with CTest, and extended native semantic-worker tests. Fixed a subtle regression where a reference to a
  scalar used in a scalar value context was incorrectly treated as an ownership transfer.
- Measured body coverage: **94.0% repo-wide** (1,380/1,468 functions in the census) and **218/218** for
  `selfhost/compiler.lan`, with zero skipped or rejected functions in that file.
- Verified production/native token, AST, comptime, and declaration parity across **476 `.lan` files** with
  zero mismatches per mode; function-body, static initializer, borrow-origin, move-tracking, backend-seam,
  and native semantic-worker gates pass. The native driver test records 60 expected `--check` accepts and
  five known production-parity rejections; its 65 runtime examples still pass independently.
- The recursive native LLVM verification reproduced byte-identical stage-2/stage-3 LLVM and passed its first
  eight stages, but the full `verify_selfhost_native_llvm.sh` command timed out in the later frontend-worker
  portion. Native stage-3 frontend workers were compiled separately, passed no-C++-linkage audits, and their
  four canonical-output modes matched production across all 476 files. Do not count the entire recursive
  verifier as passed.
- Lanner is **not yet C++-free**: typed backend output, complete borrow origin propagation, remaining body-checker
  coverage, the AST-based LLVM backend, exact diagnostics, driver/project-generator parity, and removal of the
  C++ reference/build seed remain unfinished.

## 4.0.0 migration cleanup (11 October 2026)

- Retired the optional legacy C++ HIR/SSA backend, its compile-time feature flag, associated lowerer/optimizer/IR-emitter source, HIR-only unit tests, HIR backend CLI, and generated-C++ stage bootstrap script.
- Promoted memory-model and diagnostic tests into the normal CTest suite so they remain useful after removing the HIR-only test group.
- Corrected the memory-projection rejection test to invoke the active LLVM backend, so failure exercises semantic validation rather than the removed backend option.
- This is removal of obsolete optional machinery, not a claim of complete C++ removal: authoritative production frontend, semantic analysis, LLVM code generation, and driver code remain C++ until the Lanner implementation reaches full parity.


## **4.0.0 — LannerLang release and production CLI verification**

### Release identity and packaging
- Promoted the project version to `4.0.0` consistently in `VERSION`, CMake project metadata, `lanner --version`, Python packaging, the VS Code extension, installers, and current-facing documentation.
- Standardized current release/source identity on `LannerLang` and `.lan`; current-facing metadata and filenames use that canonical identity.
- Added `tools/verify_release_cli.sh` as a repeatable production-driver gate.

### Production CLI verification
- Added a smoke gate for `--check`, `--emit-llvm`, `--emit-object`, `--emit-asm`, executable build, `--run`, and `-O0`/`-O3` behavior.
- The production C++ driver delegates LLVM compilation/optimization/linking to Clang; this is distinct from the Lanner-written native bootstrap emitter, whose CLI and semantic checker remain a subset.
- Preserved historical changelog entries and benchmark figures rather than rewriting old release history as if it occurred in 4.0.0.

### Native driver workflow extension (11 October 2026)
- Added a Lanner-native `Shell.run(string)` backend lowering to libc `system()`, with normalized exit status and native regression coverage for a child process exiting with status 7.
- Added `tools/lanner-native-driver.sh`, a toolchain-only launcher that uses the Lanner-generated native compiler core for LLVM and Clang for object emission, assembly, executable linking, optimization flags, basic target/sysroot/link options, and run/script modes. The launcher does not call the C++ compiler.
- Added `tools/verify_native_driver.sh` and a CTest gate; 7/7 end-to-end toolchain groups pass. Web/mobile/game project generation is explicitly rejected rather than delegated to C++.
- This advances the native toolchain lane but does not complete production feature parity or eliminate the C++ stage-0 seed from clean source builds. The bounded native frontend/backend remains separate from the full production semantic implementation.

### Bootstrap status
- Kept the verified recursive native LLVM fixed-point path and bounded semantic gates.
- Explicitly document that full typechecker/ownership parity and a fully Lanner-written production driver/backend are not yet complete. Version 4.0.0 is not presented as fully self-hosted.
- The initial 4.0.0 function-body semantic slice covered exclusive/inclusive integer range-loop typing, contextual integer literal bounds, read-only loop variables, loop-control placement, field reads, array/View/string indexing, fixed-array literal bounds, and enum-qualified values. The later semantic slice 3 entry below records the expanded current coverage and updated gate count.

### Bootstrap continuation (11 October 2026, semantic slice 4)
- Extended `selfhost/frontend/bodycheck.lan` to type-check bounded array, `View[T]`, and `EditView[T]` slices, including integer bound types, fixed-array source limits, and statically reversed ranges.
- Expanded the function-body differential gate to **45/45 fixtures** (11 valid, 34 invalid); the new valid slice cases also run through the native stage-1/stage-2 frontend.
- Made the native recursive-bootstrap CTest unconditional when legacy HIR is disabled, registered the native example corpus and CLI-surface tests, restored executable permissions on shell tools, and added `tools/verify_bootstrap_release.sh` as a single build/test entry point.
- Reiterated the boundary: production typechecking/ownership, code generation, driver/toolchain workflows, and platform generators still rely on C++; the project is not yet fully self-hosted.

### Bootstrap continuation (11 October 2026, semantic slice 3)
- Extended `selfhost/frontend/bodycheck.lan` with expected-type-aware struct and array literals, duplicate/unknown/missing-field rejection, fixed-array element/count validation, and assignments through nested field/index projections.
- Added collection iteration for arrays and `View[T]`, while rejecting non-iterable values; indexed mutation distinguishes mutable arrays/`EditView` from read-only `View`.
- Added conservative termination analysis for the supported subset: basic if/else all-path returns, non-void fallthrough rejection, and unreachable-statement rejection.
- Expanded the differential function-body gate to **39/39 fixtures** (9 valid, 30 invalid). These tests remain bounded accept/reject parity, not full flow-sensitive typechecking or ownership/borrow parity.
- Reverified lexer/parser/comptime/declaration parity across **370 `.lan` files in each of four modes**, typed frontend checks, and the recursive native LLVM stage-2/stage-3 fixed point. The production C++ backend, complete typechecker/ownership semantics, and driver are still required; 4.0.0 is not fully self-hosted.

### Bootstrap continuation (11 October 2026, semantic slice 2)
- Added field-access and index-expression inference to `selfhost/frontend/bodycheck.lan`, including nested expressions such as `items[1].field`, `View[T]`, string indexing, and enum-qualified variants.
- Added fixed-array literal bounds checks plus negative coverage for unknown fields, non-integer indices, non-indexable values, and out-of-bounds indices.
- Function-body differential gate: **22/22 fixtures passed** (3 valid, 19 invalid), comparing acceptance against the production C++ `--check` path. This remains subset acceptance parity, not complete diagnostics, flow, or ownership parity.
- Frontend parity: **353 `.lan` files, zero mismatches** for token, AST, comptime, and declaration dumps. Static initializer checks and typed frontend checks pass; native examples pass **65/65**; recursive native LLVM stage-2/stage-3 output remains byte-identical.
- The standalone 13-check native CLI rerun hit the environment command limit before completion, so its status is recorded as incomplete for this continuation.

## **3.0.0 — Performance and ergonomics release**

### Bootstrap continuation (11 October 2026)
- Added a native CLI-surface slice for `--check`, `--emit-llvm`, `-O0` through `-O3` syntax, `--backend=auto|llvm`, `--version`, and `-h`/`--help`.
- The native CLI rejects conflicting modes, missing input/output arguments, unknown flags, and unsupported HIR/target options rather than silently ignoring them.
- Added 13 native CLI regression checks covering option parsing, raw-LLVM parity across `-O` spellings, output routing, check-only behavior, same-path safety, diagnostics, and help/version.
- `--check` remains a bounded self-hosted semantic check, not full parity with the production C++ typechecker. The `-O` spellings are accepted, but the native emitter does not yet optimize LLVM or build a final executable; docs explicitly describe this limitation.
- The native self-host compiler now supports `-o <path>` for LLVM IR output, routing raw text, emitted bytes, and formatted integer fragments to the same destination. Output creation is deferred until emission begins, after source/import loading.
- Missing `-o` paths and output-open failures return status 2 with diagnostics on stderr; successful file output leaves stdout clean.
- Added output-file parity and CLI-failure checks to `tools/verify_selfhost_native_cli.sh`.
- The native stage-1 → stage-2 → stage-3 LLVM fixed point remains byte-identical after the output-stream change.

### Language
- Compound assignment operators: `+= -= *= /= %= &= |= ^= <<= >>=` on variables, fields and indexed elements.
- Range loops: `for i in a..b` and `for i in a..=b` with literal-bound type adoption, read-only loop variable, and overflow-safe inclusive ranges.
- `elif` as shorthand for `else if`.
- Digit separators in integer and float literals (`1_000_000`, `0xFF_FF`, `0b1010_0101`).

### Performance
- Dynamic-array growth outlined into one shared by-value `cold noinline` helper; the selfhost compiler's generated IR shrank from 88,098 to about 80,900 lines and its `-O2` build got faster.
- Internal linkage for whole-program hosted executables (`--keep-symbols` opts out; skipped for objects, web, freestanding and `--link` builds).
- Counted loops emit `add nuw`/`nsw` increments for exact trip counts.

- `xs.pop()` for dynamic arrays of copy elements; `push`/`reserve`/`pop` through struct fields (owned or `&mut`).
- Optional return type (omitted means `void`); a numeric literal on the left of a binary operator adopts the right operand's type.
- Soft keywords: `fn`, `packed`, `align`, `section`, `threadLocal` are usable as ordinary names.
- Namespaced imports: `import "file.lan" as alias`, accessed as `alias.name`; new `lanner FILE --expand-imports` prints the flattened source.

### Self-hosting
- New `selfhost/frontend/`: a complete Lexer, Parser **and comptime evaluator** written in Lanner with exact parity to the C++ ones (tokens, AST, positions, error messages), verified by `tools/verify_selfhost_frontend.sh` over every `.lan` file in the repository plus lexer/parse-error corpora.
- New `lanner FILE --dump-tokens`, `--dump-ast` and `--dump-comptime` reference dumps for differential testing.
- New builtin `parseF64(bytes, start, len)` (a compiler keeps token text in byte arrays).

### Fixes
- A `comptime` constant passed by value to a function a second time in the same function was rejected with "cannot move borrowed value"; comptime constants are always copyable.

### Tooling and tests
- New `--keep-symbols` flag.
- 10 new CTest cases (language features at `-O0`/`-O2`, must-fail diagnostics, outlined-grow IR shape).
- Version bumped to 3.0.0 in `VERSION`, CMake, `lanner --version`, installers, Python packaging, the VS Code extension and the documentation. Earlier changelog entries below are historical and keep their original version numbers.

## **1.0.0 — Native performance pass**

- Optimized dynamic-array `push` lowering to update scalar header fields instead of repeatedly rebuilding the full aggregate.
- Optimized dynamic-array indexing for local arrays/references to load data and length fields directly.
- Added conservative compile-time bounds-range analysis for fixed-array indices, including constant masks, modulo, and CPU bit-count helpers.
- Added LLVM branch-probability hints so successful bounds/capacity/allocation paths are treated as hot while traps stay cold.
- Added allocator alias/size facts (`noalias`, `allocsize`) to generated LLVM declarations.
- Added a `nuw` guarantee for the post-checked dynamic-array length increment.
- Added `--native` for host-specific CPU tuning (`-march=native`/`-mcpu=native`) and frame-pointer/PLT optimization where supported.
- Added a standalone engine-style performance example under `examples/perf_hot.lan`.

This pass targets generated native code while preserving the existing safety checks and portable default behavior.

Lanner was created and is developed by **Monank Gohil**, who began developing the language at age **15**.

## **1.0.0 — Initial packaged release**
### Dynamic-array ergonomics

- **Typed empty dynamic arrays via `[]T.new()`**
- **`[]T.with_capacity(n)`, `reserve(n)`, and `capacity()`**


### Toolchain installer update

- Fixed the pip bootstrapper to use the selected release asset's actual filename.
- Added optional `GITHUB_TOKEN` support for GitHub API rate-limit resilience.
- Added Linux and Windows installers that download official LLVM/Clang **23.1.2**.
- Pinned and verified the Linux and Windows archive SHA-256 checksums.
- Installs LLVM side by side under Lanner's own versioned directory.
- Configures the Lanner compiler wrapper through `LANNER_CLANG` without replacing system LLVM.


- Published the complete Lanner compiler and language source tree.
- Added bold, release-focused README presentation and direct binary download links.
- Added Linux x86_64 and Windows x86_64 compiler packages.
- Added package installation notes under `docs/release/`.
- Linux compiler build completed successfully; 98/99 automated tests passed in the release environment.
- The remaining i386 test assertion expects `Intel i386`, while the host `file` utility reports the equivalent `Intel 80386` architecture.

# Changelog

## 1.0.0 chess/NNUE readiness audit

- Added permanent chess-engine hosting coverage for `u64` bitboards, static attack tables, POPCNT/CTZ, recursive search control, and native `-O3` compilation.
- Added a representative 45,192 → 16 → 32 → 1 quantized NNUE inference fixture using binary weight loading, unsafe typed pointer access, sparse feature accumulation, clipped ReLU, and output evaluation.
- Added `docs/CHESS_NNUE_AUDIT.md` documenting the Version 1 engine/NNUE gate and the remaining typed-SIMD ergonomics caveat.

## 1.0.0 backend/cloud completion

- Added hosted TCP/UDP sockets with blocking/nonblocking controls, TCP_NODELAY, shutdown, error reporting, and local/peer port queries.
- Upgraded the Linux readiness poller to epoll with a portable WSAPoll/poll fallback.
- Added Mutex, RwLock, Condvar, and Semaphore synchronization primitives.
- Reworked Process.spawn to create real OS child-process handles; added pid and terminate operations while keeping output capture separate in Process.output.
- Added HTTP/1.1 GET and JSON POST client operations with bounded response parsing, Content-Length handling, chunked decoding, and connection-close fallback.
- Added JSON syntax validation/serialization and owned growable Buffer primitives.
- Added backend/cloud examples and cross-platform CTest coverage.

## 1.0.0 systems/low-level completion

- Added explicit unsafe raw pointers (`*T`, `*mut T`), raw-address creation, dereference, unchecked indexing, pointer arithmetic, pointer/integer casts, `ptrDiff()`, and target-sized `usize`/`isize`.
- Added manual/aligned/stack allocation plus volatile, unaligned, and byte-memory primitives.
- Added packed layouts, explicit static alignment/sections/thread-local storage, and external C global declarations.
- Added unsafe function-pointer types so unsafe call requirements survive function values and callbacks.
- Added `asmI32`/`asmPtr` alongside existing inline assembly, with explicit unsafe enforcement.
- Added target-aware `--target`, `--sysroot`, `--cpu`, `--features`, linker/linker-script controls, object/assembly output, explicit freestanding entry points, and no-runtime executable builds.
- Added freestanding x86-64, i386, and AArch64 cross-object coverage, C-global FFI, qsort callbacks, C aggregate pointer FFI, and low-level regression coverage.
- Made by-value aggregate parameters/returns in `extern` functions a checked error unless represented through raw pointers or an explicit C wrapper, preventing target-specific ABI mismatches from becoming silent miscompiles.
- The complete regression suite now passes 55/55 tests, including a genuinely runtime-free freestanding executable.
- Systems regression suite: **all tests passing**.

## 1.0.0 engine stack completion

- Added interactive `Stdin.readLine()` / `Stdin.hasInput()` support with string protocol helpers: `startsWith`, `equals`, `parseU64At`, and checked string indexing.
- Added real compile-time-initialized `static` / `static mut` global storage for lookup tables and engine state.
- Added explicit `extern` C ABI declarations and repeatable `--link` arguments for external objects/libraries.
- Added engine CPU primitives for feature probing, `rdtsc`, popcount/ctz/clz/bswap, BMI2 PEXT/PDEP, prefetch, and fixed-width v128/v256/v512 vector loads/stores/operations.
- Added native OS threads with `Thread.spawn/join/detach`, hardware-concurrency queries, yielding, and `Atomic[T]` load/store/fetch/CAS operations.
- Added a monotonic engine clock with nanosecond deadlines, expiration, remaining-budget, and sleep APIs.
- Added the cross-platform runtime source, engine-stack examples, and regression coverage.
- Production CTest: **43/43 passing**.

## 0.6.0-dev bootstrap step 21

- Hardened LLVM toolchain portability after the scalar benchmark: the native driver now discovers the selected Clang/LLVM major version, supports `LANNER_CLANG` and `LLVM_CC`, rejects pre-LLVM-15 toolchains with an explicit opaque-pointer diagnostic, and adds a reusable LLVM compatibility smoke-test. Floating-point literals remain emitted in LLVM's exact 16-digit hexadecimal IEEE-754 form so non-exact decimal source literals are preserved across the supported modern LLVM range.
- Completed the current implemented-language parity pass across production and native self-hosted LLVM paths.
- Promoted local `comptime` declarations to production semantic/codegen support and added comptime-sized fixed-array coverage.
- Extended typed-HIR constant folding to `f32`/`f64`, including arithmetic, ordered comparisons, unary operations, and safe scalar casts.
- Added native self-host regression coverage for comptime-sized arrays and forward/mutual recursion.
- Confirmed the C++ bootstrap emitter's two-pass nominal/prototype/body layout removes the former function textual-order restriction.
- Native self-host regression coverage is now **60/60 passing**.
- Production CTest is now **50/50 passing**; recursive stage-1 -> stage-2 -> stage-3 bootstrap remains byte-identical.

## 0.6.0-dev bootstrap step 20

- Added the official Lanner logo as a transparent high-resolution editor asset.
- Expanded the self-hosted native LLVM path with typed `f32`/`f64` function signatures, arithmetic, comparisons, locals, arrays, `.push()`, `for` iteration, and float printing.
- Added native `for` lowering for dynamic/fixed arrays and `View`/`EditView`, including typed scalar loop bindings and correct `break`/`continue` targets.
- Added native compile-time value handling for `comptime` declarations, including integer expression evaluation and runtime use of comptime bool/float/string values; local comptime-sized fixed arrays are supported as a native extension.
- Fixed native `print(bool)` LLVM emission to use an SSA `select` instruction instead of an obsolete constant-expression `select` embedded inside a call argument.
- Added regression coverage for `else if`, binary/hex integer literals, unary/bitwise operators, floats, `for`, `print`, and comptime behavior.
- Native self-host regression coverage is now **58/58 passing**.
- Added `tools/lanner-vscode/`, a VS Code extension contribution for the `lanner` language and `.lan` files.
- Added a `Lanner File Icons` theme that maps `.lan` files and the `lanner` language ID directly to the Lanner logo.
- Added the Lanner logo to the language contribution so compatible file icon themes can use it as the language default icon.
- Added editor-branding documentation and the canonical logo asset under `docs/assets/`.

## 0.6.0-dev bootstrap step 19

- Promoted the typed AST/module -> typed-HIR -> native LLVM pipeline to the unconditional production path of `selfhost/compiler.lan`.
- Native self-hosting no longer requires `LANNER_SELFHOST_NATIVE_LLVM`; a fresh Lanner-written compiler invocation emits native LLVM by default.
- Expanded typed declaration registries so native LLVM consumes typed function parameters and struct fields directly instead of reparsing declaration lists from source text.
- Completed the production boundary for the self-hosted compiler: the old semantic/C++/HIR bridge remains only behind explicit `LANNER_SELFHOST_REFERENCE=1` for differential/reference validation.
- Added the typed-front-end verifier and kept aggregate type/provenance rejection coverage in the authoritative native bootstrap.
- Native fixed-point validation: stage-2/stage-3 LLVM is byte-identical.
- Production CTest: **29/29**.
- Native typed frontend verification: **PASS**.

## 0.6.0-dev bootstrap step 18

- Extended the typed-HIR optimizer with provably safe fixed-array bounds-check elimination for compile-time-known indices.
- Added same-basic-block local load forwarding from a preceding `StoreLocal`, with whole-function use analysis so values used across CFG edges are never invalidated by the optimization.
- Added conservative memory barriers around calls, indirect stores, dynamic-array mutation, and destruction so load forwarding never assumes away possible aliasing side effects.
- Added optimizer regressions covering redundant loads, fixed-array bounds checks, and call invalidation.
- Promoted the native LLVM bootstrap to the authoritative recursive path: stage 0 builds stage 1 with `--backend=llvm`, stage 1 builds stage 2, and stage 2 builds stage 3.
- Added native stage-1/stage-2/stage-3 artifact and behavior comparisons to the native bootstrap harness.
- Kept the legacy C++/HIR bootstrap as an explicitly isolated compatibility/reference path with its own `build-legacy` configuration.
- Validation: production CTest **29/29**, legacy CTest **49/49**, optimizer regression **PASS**, native self-host **45/45**, native recursive fixed point **PASS** with identical stage-2/stage-3 LLVM, and missing-file readFile failure **PASS**.

## 0.6.0-dev bootstrap step 17

- Added recursive aggregate storage-provenance metadata to the semantic type system and typed HIR, covering nested `View`/`EditView` and arena-backed ownership dependencies.
- Added escape checks for aggregates returned, assigned, or inserted into owning collections so embedded short-lived borrows/regions cannot silently escape.
- Preserved scalar field/index extraction from aggregates without propagating irrelevant borrow provenance.
- Distinguished local arenas from caller-owned arena parameters, allowing safe region-carrying returns when the region itself comes from the caller.
- Added HIR and memory-model regressions for nested View escape, nested arena escape, scalar projection, and parameter-owned Arena returns.
- Verified the bootstrap fixed point and native self-host path remain lanner after the provenance migration.

## 0.6.0-dev bootstrap step 16

- Reworked native LLVM ownership cleanup around typed recursive drop glue for structs, dynamic/fixed arrays, Optional, Result, and arenas.
- Added deep ownership classification for nested aggregates and propagated ownership moves through calls, returns, constructors, assignments, Result/Optional guards, and owning-element `push()`.
- Hoisted owning locals now begin in an inert zero-initialized state, so function-level cleanup is safe even when initialization occurs only on a branch.
- Hardened cleanup dispatch to fail closed for non-owning or unknown type codes instead of emitting an unrelated destructor.
- Fixed native arena creation/allocation and arena-aware dynamic-array growth while preserving lanner addresses.
- Added native regressions for nested destruction, nested assignment replacement, owning `push()`, arena allocation, and Result ownership.
- Native selfhost suite: **45/45 passing**. AddressSanitizer ownership stress cases are clean.
- Verified recursive native stage-1 -> stage-2 -> stage-3 compilation with **byte-identical stage-2/stage-3 LLVM and object artifacts**.
- Increased the bootstrap CTest timeout to 180 seconds to accommodate the larger self-hosted compiler while preserving the same fixed-point comparison.

## 0.6.0-dev bootstrap step 15

- Added native LLVM enum type resolution and enum-variant value lowering, including enums used as `Result` payloads and typed locals.
- Removed the stale native function-signature rejection of top-level enum declarations.
- Extended native scalar storage/load/store and local-hoisting paths to carry enum values as zero-cost `i64` representations.
- Hardened native `readFile()` failure handling with checked open/seek/tell/rewind/allocation/read paths, cleanup, overflow protection, and an explicit LLVM trap on failure.
- Added native selfhost regression coverage for enum `Result` payloads, successful `readFile()`, and missing-file failure behavior.
- Native selfhost regression coverage is now **38/38 passing**; final CTest validation is **49/49 passing across the final test groups**, including byte-identical stage-2/stage-3 bootstrap output.


## 0.6.0-dev bootstrap step 14

- Added native LLVM lowering for `View[T]` and `EditView[T]` as pointer-plus-length aggregates.
- Added slicing from fixed and dynamic arrays, including full/open-ended slices and view reslicing.
- Added native View/EditView indexing, deterministic bounds traps, `EditView` mutation, `.len()`, and `.isEmpty()`.
- Added View/EditView function parameter and return support with regression coverage for fixed/dynamic backing arrays and mutation.
- Fixed slice parsing so struct literals are not misclassified as slices.
- Kept aggregate registry metadata recursion-safe and removed temporary debug instrumentation from the native block emitter.
- Expanded native selfhost regression coverage to 36/36 programs; full CTest remains 47/47 passing.
- Verified recursive native stage-2 -> stage-3 LLVM remains byte-identical.


## 0.6.0-dev bootstrap step 13

- Added first-class native LLVM Optional aggregates with `none`, contextual `T -> T?` lifting, parameter/return support, and fixed/dynamic aggregate payloads.
- Added first-class native LLVM Result aggregates with `Ok(...)`/`Err(...)`, parameter/return support, and `is Ok(...)` / `is Err(...)` guard bindings.
- Fixed recursive native aggregate lowering by reusing matching Optional/Result values before payload lifting and by copying registry metadata before recursive emission.
- Fixed Result guard control flow so a terminating matched branch does not incorrectly terminate the non-matching continuation block.
- Corrected native `readFile` array metadata to match `[]u8`.
- Expanded native selfhost regression coverage to 28/28 programs; full CTest remains 47/47 passing.
- Verified recursive native stage-2 -> stage-3 compilation produces byte-identical LLVM artifacts.

## 0.6.0-dev bootstrap step 5

- Hardened the self-hosted semantic keyword matcher so `returnX`, `breakfast`, and `continueX` are not misclassified as control-flow keywords; this allows `compiler.lan` to self-parse through its own semantic gate.
- Lowered enum members inside real C++ `enum class` definitions instead of emitting them as unrelated local assignments; the bootstrap Result/enum stress program now compiles and preserves enum references such as `ErrorCode.Empty`.
- Made the CTest self-hosting checks inherit `LANNER_BUILD_DIR` from the active build tree, so the bootstrap scripts work from non-default build directories too.
- Corrected the C++ bootstrap struct-field `.len()` adaptation to use `size_t`, matching `usize` fields such as `LLVMFunctionSig.paramStart`.
- Verified the complete legacy compatibility suite at 47/47, the stage-1 -> stage-2 -> stage-3 bootstrap with byte-identical compiler artifacts, and the native LLVM replacement probe.

## 0.6.0-dev memory-safety + output milestone

- Fixed the move/borrow hole where an owning move could proceed while a reference to the source remained live; borrowed owners are now rejected at every implicit ownership-transfer site.
- Preserved exclusive `EditView` provenance across function-return boundaries, so a returned view keeps the original owner exclusively borrowed.
- Enforced `EditView` exclusivity for ordinary owner reads as well as mutations, while preserving normal `&mut` reference behavior.
- Fixed HIR constant-folded signed widening so printing negative narrow integers matches the direct LLVM backend.
- Added the built-in `print(...)` statement for strings, booleans, all built-in integer types, and `f32`/`f64`, with newline output on both LLVM backends and in the self-hosted C++ bootstrap path.
- Updated `examples/hello.lan` to the canonical `print("Hello, LANNER!")` first-program example and added memory/optimizer regression coverage.
- Full legacy-HIR compatibility suite passes 47/47 tests, including stage-2/stage-3 bootstrap and native LLVM replacement checks.

## 0.5.0-dev

- Added the first real Lanner-in-Lanner compiler pipeline: Lanner-written semantic validation, compact typed HIR lowering, safe unreachable-tail optimization, and a C++17 bootstrap backend.
- Added reproducible stage-1 -> stage-2 -> stage-3 bootstrap comparison, including byte-identical compiler artifacts and generated probe artifacts.
- Added stage-0 behavioral comparison and a deliberate borrow-escape semantic rejection regression.
- Hardened the self-hosted bootstrap HIR record layout to carry six fields: opcode, source span, indentation, liveness, and semantic type-class metadata.
- Started the native backend replacement track with a Lanner-written LLVM emitter for scalar integer/bool functions, direct calls, explicit casts, assignment, `if`, and `while`.
- Reworked native expression results to scalar IDs with per-function SSA numbering, eliminating large aggregate-return dependence in the bootstrap path.
- Added deterministic native LLVM replacement regression coverage that stage-1 emits, Clang validates, and executes successfully.

- Expanded typed HIR/SSA to native structs and fixed arrays with aggregate field/index operations and bounds traps.
- Added HIR lowering for `Option`, `Result`, `Ok`/`Err`, `is Ok/Err`, and Result guards for supported value payloads.
- Added contextual `T -> T?` optional lifting across assignments and calls, including fixed and dynamic aggregate payloads.
- Tightened ownership transfer on returns and made non-copy Result guard bindings borrow rather than duplicate ownership.
- Added nested optional aggregate regression coverage for fixed and dynamic arrays.
- Expanded compiler validation during the intermediate aggregate phase to 32/32 tests, including strict warnings and ASan/UBSan leak checking.
- Completed the ownership-heavy HIR memory layer for dynamic arrays, arena-backed allocation, views/references, nested owning aggregates, and deterministic reverse-order destruction.
- Mirrored recursive ownership cleanup in the direct LLVM backend and added transfer rules for aggregate literals, `push`, field/index assignment, and moved temporaries.
- Rejected implicit moves out of non-copy field/index projections to prevent aliasing-driven double destruction.
- Added dedicated memory regression programs for both backends and raised the full suite to 41/41 tests.
- Whole-project `-Werror` and ASan/UBSan builds now pass the complete suite.

## 0.4-dev

- Added the native compiler driver: source -> type checking -> LLVM IR -> Clang -> executable.
- Added `lanner file.lan` executable builds and `lanner file.lan --run`.
- Added `-O0` through `-O3` driver options.
- Added `-o` output selection and LLVM IR file output.
- Added `--version` and updated project version metadata.
- Added CLI integration tests for checking, LLVM emission, executable builds, and launching.
- Improved driver handling for output directories and shell-safe filesystem paths.
- Kept readable source diagnostics with repair hints as the compiler boundary.



## 0.4.1-dev

- Added production backend selection with `--backend=auto|hir|llvm`.
- `auto` now prefers typed HIR/SSA for supported scalar/control-flow programs and falls back only for deliberate HIR capability gaps.
- Added HIR short-circuit lowering for `&&` and `||` through CFG blocks.
- Preserved exact source line/column metadata when cloning semantic types for backend diagnostics.
- Added aggregate auto-backend regression coverage.

### Self-hosting bootstrap

- Added a real Lanner-written arena-backed AST frontend at `selfhost/compiler.lan`.
- Added configurable bootstrap input through `getEnv("LANNER_SELFHOST_INPUT")` with a deterministic default.
- Added a representative self-hosting stress program covering enums, nested owning arrays, `Result`, `Ok`, `Err`, and guards.
- Added the stage-0 -> stage-1 bootstrap harness at `tools/bootstrap_selfhost.sh`.
- Added CTest coverage for default frontend execution, stress parsing, and parsing the compiler's own source.
- Fixed direct LLVM `getEnv` emission and corrected nullable empty-string IR spelling.
- Fixed Lanner parser slice recognition and `else if` parsing in the self-hosted frontend.

## 0.5.0-dev replacement phase: production backend split

- Native/direct LLVM is now the production `auto` backend; it no longer silently falls back to HIR.
- Legacy HIR is compile-time gated behind `LANNER_ENABLE_LEGACY_HIR=ON` and is excluded from the default production `lanner` build.
- HIR sources are linked only for the explicitly enabled legacy/bootstrap configuration.
- Direct LLVM builtin dispatch now includes `writeRaw`, `writeIntRaw`, and `writeByteRaw`, restoring parity needed by the Lanner-written compiler.
- Self-host bootstrap verification remains on the legacy HIR configuration until the Lanner-written native LLVM emitter reaches aggregate/runtime feature parity. This is intentional: the old path is now bootstrap infrastructure, not the production backend.

## Step 12: native fixed-array parity boundary

The native LLVM self-host backend now supports fixed arrays (`[N]T`) as first-class
aggregate values, including literal construction, local bindings, function
parameters and returns, indexed reads/writes, mutable fixed-array references,
and fixed-array fields inside structs. Fixed-array references use native LLVM
pointer lowering alongside the existing dynamic-array/struct reference model.

Validation: native selfhost probes 21/21, full CTest 47/47, and native LLVM
replacement verification pass.

## Unreleased numeric hardening

- Fixed LLVM 17 f32 constant emission in the direct LLVM backend.
- Fixed typed f32 negative literals and typed negative i64 literals by propagating numeric context through unary operators.
- Added regression tests and a focused basic-compute bugfix report.

### Step 2 memory benchmark repairs
- Fixed assignment through scalar `&mut T` bindings so `v = value` targets the pointee rather than rebinding the reference slot.
- Added `string.len()` lowering to the direct LLVM and legacy HIR backends.
- Added LLVM/HIR regression tests for both cases.

## Step 4: ML / AI

- Added native f32/f64 multidimensional tensor handles (rank 1..8).
- Added tensor shape/stride queries, element access, reshape/transpose/slice, elementwise arithmetic, scaling, activations, softmax, reductions, dot, matrix multiplication, and CPU NCHW convolution.
- Added explicit reverse-mode autodiff tapes for core tensor operations.
- Added CUDA/ROCm/Metal/BLAS availability detection.
- Added real CBLAS FFI regression coverage using `--link -lblas`.
- Added ML examples and documentation.

## Lanner 1.0.0 Mobile

Added native Android/iOS compilation targets, project generators, platform bridges, Mobile APIs, native UI shells, and mobile regression coverage.


## Lanner 1.0.0 Game Development

- Added native `Game` and `Graphics` APIs for SDL2 windows, events, input, 2D rendering, textures, audio and frame timing.
- Added dynamic native graphics-procedure loading for Vulkan, OpenGL and platform graphics APIs, with explicit unsafe boundaries for low-level calls.
- Added cross-platform `--game-project` generation with CMake, embedded Lanner runtime source and asset layout.
- Added a complete native game-loop regression using SDL dummy video/audio drivers.


### Native-seeded bootstrap without C++ (11 October 2026)

- Added `tools/bootstrap_native_seed.sh` to rebuild the Lanner-native compiler from a previously generated Lanner-native stage-0 seed without invoking C++, CMake, or the production C++ compiler.
- Enforced byte-identical stage-2/stage-3 LLVM, audited the stage-3 binary for detected C++ runtime dependencies, and verified the native toolchain lane.
- Verified all 65 native self-host examples with the generated stage-3 compiler as the driver.
- This is a real bootstrap improvement for the native language subset; production C++ sources and full 4.0.0 feature-parity work remain.


### 2026-10-14: BACKEND_ABI 2 typed node table (Pass 10)

- Added a stable source-node-indexed expression type table to the opt-in backend seam.
- Added explicit resolved, unresolved, and non-value states instead of silently guessing missing types.
- Type annotations from a function are rolled back if that function is skipped by the bounded body checker.
- Added a deterministic typed-AST dump, positive/partial fixtures, counter-consistency checks, and CTest gates.
- Kept the feature isolated from the default compiler path. Type coverage and diagnostics are not yet complete.

### 2026-10-14: AST backend scalar statics and string data (Pass 19)

- Extended the opt-in AST-directed LLVM backend through SemanticModule v1 with supported immutable and
  mutable scalar statics plus immutable string statics.
- Added NUL-terminated string-literal storage using explicit hexadecimal byte escaping, plus string local,
  parameter, return, and direct-call paths within the supported scalar subset.
- Added semantic-ID-based static reads/writes and Lanner body-checking support for type-checked assignments
  to mutable scalar-copy statics.
- Added `verify_backend_globals_strings.sh`, CTest registration, positive native execution at Clang `-O0`
  and `-O3`, and fail-closed checks for unsupported/unsafe static forms.
- Verified frontend parity across 488 `.lan` files in lexer/parser/comptime/declaration modes with zero
  mismatches per mode. See `WHAT_IS_LEFT_PASS_19.txt` for full test results and caveats.
- This does not remove the production C++ compiler, enable the custom backend by default, or complete the
  full C++-free feature-parity/bootstrap goal.


### 2026-10-14: AST backend fixed arrays and flat structs (Pass 20)

- Extended the opt-in LLVM backend through SemanticModule v1 with fixed-size local arrays of scalar/string
  elements and flat structs with scalar/string fields.
- Added `insertvalue` aggregate construction, field/index GEP loads/stores, checked runtime array bounds,
  by-value internal aggregate parameters/returns, and `extractvalue` for fields of aggregate rvalues.
- Added `tools/verify_backend_aggregates.sh`, CTest registration, runtime bounds-trap checks, and fail-closed
  tests for dynamic/nested arrays, nested aggregates, immutable aggregate writes, and malformed struct literals.
- Verified the native fixture at Clang `-O0` and `-O3` (expected process status 32). Six focused backend CTest
  targets passed in individual or small-group invocations. The full declaration parity sweep, full CTest, and
  recursive native bootstrap were not completed for this pass; see `WHAT_IS_LEFT_PASS_20.txt`.
- This does not enable the custom backend by default or remove C++ from the production compiler/toolchain.


### 2026-10-15: Pass 26 path-sensitive deterministic cleanup

- Added runtime drop flags for supported non-copy local owners and owning by-value parameters in the production LLVM backend.
- Ownership transfers clear the source flag; replacement and exit cleanup test and clear flags before recursive destruction, so code generation for one branch cannot suppress cleanup on sibling paths.
- Added AddressSanitizer/LeakSanitizer-backed regressions for sibling early returns, loop `continue`/`break`, direct early return, normal and branch-scope fallthrough, owner replacement, and owner moves at Clang `-O0` and `-O3`.
- Registered `backend_cleanup_control_flow` with CTest and documented the implemented cleanup contract and boundaries.
- Focused CTest group passed 3/3, and the listed backend verification scripts passed individually. Full CTest, complete frontend parity, typed bootstrap and recursive native bootstrap remain unverified.


## Pass 28 (15 October 2026): explicit ownership-flow outcomes

- Replaced implicit “always returns/terminates” deductions in the production statement checker with distinct `fallthrough`, `return`, `break`, and `continue` outcome states. Nested branches preserve each outcome independently.
- Loop bodies now propagate return exits, consume break exits into post-loop state, and join fallthrough/continue states back into a conservative loop-header state. A changed owner referenced from the loop body is rejected if it could be used on a subsequent iteration.
- Avoided copying ownership snapshots for ordinary straight-line statements; snapshots are captured at structured-control-flow boundaries.
- Expanded ownership regressions to 12 cases, including moves on continue backedges and the valid move-then-break-without-backedge case. Renamed the CTest target to `ownership_flow_outcomes`.
- Ownership-flow verifier passed 12/12. One focused CTest run passed 6/6; a later combined rerun intermittently stalled at cleanup, while the standalone cleanup verifier passed all seven scenarios at both optimization levels. Self-hosted body/move/borrow checks and backend seam, ABI 2, SemanticModule v4, return-origin, reference-return, scalar LLVM, globals/strings, aggregate and reference scripts passed individually.
- The full 151-test CTest run passed 30 tests, then timed out at `cli_selfhost_frontend_lexer_parity`; it preceded the ordinary-statement snapshot optimization. A full rerun after that optimization was not completed, so full CTest, full frontend parity, typed bootstrap and recursive native bootstrap are not claimed.
- The analysis remains conservative: it is not a general CFG fixed-point solver, does not enable reinitialization of maybe-moved values or partial moves, and does not solve borrow joins or arbitrary aggregate destruction. The production compiler and full backend remain C++-dependent.

## Pass 30 (15 October 2026): explicit Optional/Result payload extraction

- Added the explicit consuming guard syntax `take value is Ok(payload) -> ...`, `take value is Err(payload) -> ...`, and `take optional is Some(payload) -> ...`. Non-consuming `is Ok/Err/Some(...)` guards continue to borrow non-copy payloads.
- Typechecking requires a named local source and rejects extraction while it is borrowed. Direct reference/View/EditView payloads remain fail-closed. On a successful tag path, the containing value is marked moved and payload origins are conservatively propagated; fallthrough paths join to Live/MaybeMoved as appropriate.
- LLVM lowering emits a runtime tag check, extracts the active field only in the matching block, clears the source drop flag only along that path, and gives owning payloads their own cleanup flag. A mismatch retains the source owner unchanged.
- Added `tools/verify_ownership_payload_extract.sh` and the `ownership_payload_extraction_contract` CTest target with 12 typecheck cases, 9 native runs and 6 AddressSanitizer/leak scenarios at Clang `-O0` and `-O3`. Reinitialization after a MaybeMoved extraction, mismatch followed by the other tag, borrowed-owner rejection, and fail-closed View rejection are covered.
- Self-hosted lexer, parser and comptime frontend differential stages passed for 524 `.lan` files with zero mismatches. The declaration parity stage exceeded the overall verification window and was not completed. Focused ownership/reinitialization/extraction tests passed individually; the extraction CTest passed 1/1. Full CTest and bootstrap are not claimed.
- Extraction currently supports named local Optionals/Results with directly owned/copy payloads, not direct ref/view payloads or arbitrary sum types. The codebase remains C++-dependent and a general CFG ownership solver remains future work.

## Pass 31 (15 October 2026): statement CFG ownership fixed point

- Added reusable `src/sema/ownership_cfg.hpp` / `.cpp`: a forward worklist solver over binding-identity `Read`, `Move`, and `Initialize` events. Divergent or path-absent ownership states join to `MaybeMoved`; whole-binding reinitialization restores `Live` after its RHS has been checked.
- Integrated ownership traces into the production typechecker and built explicit statement CFG edges for if/else, consuming/non-consuming guards, while/for loops, returns, breaks, continues, and unsafe blocks. `for` iterable/range effects are kept in a preheader; loop variables initialize each body entry; a consuming `take` transfer occurs only on the matching edge.
- Removed the prior name-anywhere loop-backedge heuristic. New regression `valid_loop_reinitialize_before_move.lan` is accepted and runs with exit 0, while existing loop-carried use-after-move fixtures remain rejected.
- Added the `ownership_cfg_fixed_point` CTest target with four direct solver tests. Focused CTest group passed 10/10; ownership-flow verifier passed 13 cases.
- Ownership reinitialization passed 11 typecheck cases, 10 native runs and 8 AddressSanitizer/leak scenarios at Clang `-O0` and `-O3`. Payload extraction passed 12 typecheck cases, 9 native runs and 6 sanitizer scenarios at both optimization levels.
- Self-hosted body/move/borrow tests and backend seam, ABI 2, scalar LLVM, SemanticModule v4, return-origin, references, aggregates, globals/strings, and cleanup-control-flow scripts passed individually. The complete 154-test CTest suite, all-stage frontend declaration parity, typed self-host bootstrap and recursive native bootstrap remain unverified.
- Scope remains statement-level and binding-level: expression-level short-circuit effects, partial field/index moves, per-place borrow joins and reference/View payload extraction are not implemented. Lanner remains C++-dependent.


## Pass 33 (15 October 2026): control-flow stress and terminal traps

- Added nested short-circuit ownership fixtures inside loop conditions and guards, including `continue`/`break`, dynamically evaluated left operands, and expected-rejection cases for use-after-move on a possible consuming path.
- Fixed `trap()` flow handling in both `checkStmtFlow` and the ownership CFG. A direct trap has no fallthrough edge, matching LLVM lowering (`llvm.trap` + `unreachable`).
- Added a consuming `take` regression where the matching branch traps but the mismatched Result tag remains usable; this was rejected before the fix and now passes, including a native run returning 11.
- Added `tools/verify_ownership_control_flow_stress.sh` and CTest target `ownership_control_flow_stress`. The verifier passed eight typecheck cases, five native cases, and four AddressSanitizer/leak scenarios at Clang `-O0` and `-O3`; CTest passed 1/1.
- Ownership-flow join and reinitialization verifiers passed again. A grouped invocation of the prior short-circuit verifier timed out after its typecheck stage, so full compatibility and full CTest are not claimed.
- Per-place ownership, partial-field destruction, complete frontend parity, typed/recursive bootstrap, and C++ removal remain outstanding. Trap is terminal process behavior, not exception unwinding.

## Pass 48 (16 October 2026): whole nested aggregate ownership transitions

- Added a test-only end-to-end fixture that moves `owner.inner` as a whole owning
  subaggregate, checks its outer sibling remains valid, and reinitializes the moved
  subtree. Generated LLVM is checked for descendant drop-flag clears before the
  consuming call.
- Added a live nested subtree replacement fixture. Unlike partial-move fixtures,
  this normal assignment is expected to compile in both production and test-only
  compilers; both generated programs pass ASan/LSan at Clang `-O0` and `-O3`.
- Added a combined branch/early-return fixture exercising whole-subaggregate move
  and return on one branch versus move, reinitialization, and normal cleanup on the
  other.
- Registered `ownership_partial_move_whole_subaggregate_pass48` and a verifier that
  checks production rejection for true partial moves, both-compiler acceptance for
  ordinary replacement, field drop flags, guarded cleanup, expected runtime status,
  and native sanitizer/leak results.
- The focused Pass 48 verifier passed all three cases. The clean archive configure,
  build, CTest and the wider selected regressions are tracked separately in the
  Pass 48 engineering report; full CTest and complete bootstrap are not claimed.
- Source-level partial moves remain disabled in the installed compiler. Complete
  self-hosted positive semantic parity, frontend parity, reproducible typed/recursive
  bootstrap and C++ removal remain unfinished.

### 2026-10-16: Pass 53 nested-loop ownership parity and clean-seed bootstrap

- Added nested while/range-for, nested continue/break, and triple-nested reinitialization fixtures, plus negative cases that reuse an owner moved across inner/outer backedges.
- Added `verify_nested_loop_ownership_parity_pass53.sh` and CTest target `selfhost_nested_loop_ownership_parity_pass53`; production and self-hosted checkers agreed on all five fixtures, and positive programs passed ASan/LSan at Clang `-O0` and `-O3`.
- Added these cases to the native stage-1/stage-2 body-checker probes in `verify_selfhost_native_llvm.sh`.
- A clean-seed native stage-0 -> stage-1 -> stage-2 -> stage-3 bootstrap passed all ten stages. Stage-2 and stage-3 LLVM were byte-identical.
- The self-hosted body checker still uses a bounded loop recheck rather than the production CFG solver's general worklist fixed point. This pass improves differential coverage but does not claim full ownership parity or complete production self-hosting.


### 2026-10-16: Pass 55 complex condition ownership and native CLI parity

- Added condition fixtures for nested `&&`/`||` with consuming owner calls, multiple owning calls in a single loop condition, and repeated View use in a loop condition.
- Added generated ownership-state cases for branch-complete reinitialization, a branch that leaves a moved owner unreinitialized, and a condition-consume path that exits through `break`. Both production and self-hosted body checkers must agree, and rejection cases must be ownership-related.
- Added AddressSanitizer/LeakSanitizer runs at Clang `-O0` and `-O3` for all three accepted source fixtures. Generated branch/exit programs also run under ASan at `-O0`.
- Registered `selfhost_complex_condition_ownership_pass55` and `selfhost_native_cli_loop_condition_pass55` CTest targets.
- Extended the native CLI verification script and added a dedicated, fast test that runs a scalar short-circuit loop through the native stage-2 compiler and production CLI, comparing `--check` acceptance and executing generated LLVM at `-O0`/`-O3`.
- Production partial moves remain disabled. The full legacy native CLI surface script and project-wide CTest suite are not claimed as passing in this pass.

### 2026-10-16: Pass 56 temporary-borrow short-circuit and native CLI coverage

- Added path-sensitive `View` tests for two temporary borrows in a short-circuit loop condition, a conditionally skipped temporary borrow, and a `continue` path. A stored view that remains live across a conflicting owner mutation remains rejected.
- Added `verify_short_circuit_temporary_borrows_pass56.sh` to compare production and Lanner-written body-checker decisions and run four accepted programs under ASan/LSan at Clang `-O0` and `-O3`.
- Added `verify_ownership_state_space_pass56.sh` with generated nested-branch initialization-kill, early-return reachability, `continue` backedge, and missing-reinitialization cases. The bounded/non-monotone fixed-point guards are checked structurally; no runtime test currently forces the analysis-bound failure branch.
- Added `verify_native_cli_object_assembly_pass56.sh` and CTest registration. The native stage-2 and production CLI both accept four valid ownership/borrow fixtures, emit LLVM, generate non-empty object files and assembly, and run emitted executables at `-O0` and `-O3`.
- Extended native bootstrap frontend probes to include the Pass 56 fixtures. In this environment, the stage-0 through stage-3 compiler fixed point was reproduced, but the later self-hosted body-checker expansion phase exceeded the command execution window and is not claimed as passed.
- The native bootstrap CLI's `--check` is still a bounded subset: it currently accepts at least two ownership-negative fixtures rejected by the production checker. Full native CLI ownership parity remains open. Production source-level partial moves remain disabled.

## Pass 68 (17 October 2026): flat fall-through tagged `take` guards

- Added a bounded Lanner body-check slice for `take result is Ok/Err(payload) -> ...` and `take optional is Some(payload) -> ...` when the payload is move-safe, non-copy, and carries no untracked borrow provenance. Supported guard bodies are flat assignments or expression statements that fall through; structured control flow stays PARTIAL.
- Aligned ownership with the production typechecker: `take` consumes the named tagged source even when the guard body falls through. Later reads produce the same definite moved-value rejection; a validated whole-binding reinitialization restores Live.
- Added regression coverage for fall-through guards, whole-binding reinitialization, source use-after-take, structured-body PARTIAL, and attempted source rebinding from inside its own guard. Previous direct-return Ok/Err/Some extraction remains covered.
- Added standalone semantic/runtime/artifact and native stage-2 CLI matrices, CTest registrations, and an updated 20-area production/native feature inventory.
- Source-level named-field moves remain unsupported by the installed production compiler, so the experimental field-sensitive move implementation was not shipped. This pass explicitly preserves that semantic boundary.
- Full whole-language parity and production C++ removal remain incomplete; see the Pass 68 report and feature inventory.


## Pass 75 - Explicit ownership-bearing tagged-take edges (18 October 2026)

- Replaced Boolean-only tagged-take flow summaries with `BodyGuardTakeFlowEdge` records for matched return, matched continuation, and mismatch outcomes.
- Encoded per-edge reachability, exit kind, original-owner state, payload transfer, and cleanup action. The owner-state values align with the existing Live/Moved/MaybeMoved lattice.
- Routed plan well-formedness checks, the body-check support gate, and the continuation ownership path through the explicit edge facts. Unsupported edges remain fail-closed.
- Added a Pass 75 regression gate and 27-entry production/native feature inventory.
- Validation: production `lanner` target builds; Pass 74 and Pass 75 flow-plan/edge matrices and inventory validators pass separately. The fresh recursive native CLI/bootstrap run hit the 300-second execution limit during stage 0 to stage 1, so no new fixed-point claim is made. Production C++ remains authoritative.


## Pass 76 - Explicit tagged-take control-flow graph projection (18 October 2026)

- Added `BodyGuardTakeFlowGraph`, `BodyGuardFlowGraphNode`, and `BodyGuardTakeFlowGraphEdge` to the Lanner-written body checker. Node identities are deterministic within each plan (dispatch 0, return exit 1, post-guard join 2); outcome edge identities are 101, 102, and 103 for matched return, matched continuation, and mismatch.
- Added explicit edge `fromNode`/`toNode` topology, structural predecessor/successor counts, reachable-predecessor counts, owner transfer functions, and joins over reachable inbound edges. The graph validator confirms the return-only shape excludes unreachable return edges from joins, mismatch-only continuation remains Live, and matched continuation plus mismatch joins to MaybeMoved.
- Kept the graph projection bounded to the recognized consuming tagged-`take` plan. Existing source-variable consumption/reinitialization behavior is unchanged; the graph join validates edge semantics but does not replace the main body environment's established rule or the production CFG solver.
- Added `tools/verify_bodycheck_tagged_take_cfg_pass76.sh`, CTest registration, and a 28-entry production/native feature inventory. Pass 66-73 behavior matrix remains green through graph validation.
- Validation: production `lanner` target built; Pass 76 graph/regression script and inventory gate pass. Full project CTest, four-mode whole-tree frontend differential audit, and a new recursive stage-0-to-stage-3 fixed point have not been completed for this pass. Production C++ remains authoritative.

## Pass 80 (18 October 2026): cyclic ownership worklist solver verification

- Added a Lanner-native synthetic cyclic control-flow graph test for `bodyGuardASTFlowSolveOwnership`. It covers Live/Moved/MaybeMoved entry states, lattice join laws, backedge-driven requeue, convergence bounds, unreachable-predecessor exclusion, idempotent reruns and ordered initialization/read event replay.
- Added the opt-in `LANNER_SELFHOST_FLOW_TESTS=1` path to the body-check dump worker and registered solver/inventory CTests. The synthetic graph is solver-only; source-level loop/backedge acceptance remains outside the bounded tagged-`take` AST graph.
- The recursive native bootstrap reached a byte-identical stage-2/stage-3 fixed point (`b224e916a5d88a41642db677384c039d8e73fe14a3a926c4be7c7f115b701226`). Stage behavior probes, frontend worker parity, import expansion, four whole-tree frontend dump modes (705 files each, zero mismatches), native no-C++-linkage audits, and the 16-part native CLI gate passed.
- Corrected a missing quote in the Pass 55 final status line of `tools/verify_selfhost_native_cli.sh`, which had caused the native CLI script to fail shell parsing after the preceding checks.
- Pass 80 does not replace the production C++ ownership solver or cleanup ledgers. The full project-wide CTest suite was not run as one release gate, and production C++ removal remains unfinished.

## Pass 82 (18 October 2026): backend-facing candidate cleanup plan

- Added a distinct `BodyGuardBackendCleanupPlan` interface to translate validated tagged-take cleanup obligations into stable-ID candidate actions while preserving source cleanup IDs, graph locations, resource identity, expected state and explicit operation phase.
- Added strict fail-closed mapping and plan validation, including explicit matched-entry and native exit-ledger validation gates. Invalid resource/action pairs cannot produce a validated plan.
- Integrated candidate-plan preparation after the native-ledger checks. The production LLVM code generator and actual cleanup paths remain unchanged; production parity and emission flags remain false.
- Added generated-native synthetic interface tests, a composite Pass 82 verifier, focused CTest registrations and the Pass 82 production/native feature inventory.
- Verification: production `lanner` builds; generated checker and no-C++-linkage audit pass; the Pass 79 body-check matrix passes 12/12; existing production cleanup and aggregate-field drop tests pass under ASan/leak checks at Clang `-O0`/`-O3`; ownership/borrow suites pass; the focused Pass 82 CTest selection passes 2/2.
- No new recursive native bootstrap fixed point, full native CLI/artifact differential suite, whole-language parity or C++ removal is claimed. The candidate plan is audit-only. Payload and temporary lifetimes, recursive per-field drop actions, explicit borrow begin/end effects and general CFG cleanup convergence remain future work.


## Pass 91 - Typed source-body CFG coverage and BodyGuard identity metadata (19 October 2026)

- Added `SourceCFGBodyBuildResult` with completeness status, diagnostic reason, offending AST node/source span and visited/unsupported statement counts.
- Added conservative nested terminal-expression analysis for supported strictly evaluated forms; short-circuit terminal RHS paths report incomplete rather than guaranteed termination.
- Preserved source AST IDs in per-exit cleanup predictions and carried generic source-body CFG metadata into the BodyGuard graph and candidate cleanup plan.
- Added a separate general-body coverage gate requiring graph completeness and source-node identity mapping; bounded tagged-take-plan validity cannot imply general-body coverage.
- Added nested trap/conditional-trap fixtures, negative invalid-jump and coverage-gate checks, a Pass 91 source visitor verifier, feature inventory and three CTest registrations.
- Validation: fresh Release/O1 `lanner` build passed; the Pass 91 CTest selection passed 3/3; source CFG checker passed no-C++-linkage and ASan/leak checks; the Pass 89 resource-evidence suite passed separately on this tree.
- General ownership dataflow over all source CFG edges, recursive aggregate field ownership, type-directed temporary cleanup, same-source plan/runtime drop-count parity, full project CTest and fresh stage-1/2/3 bootstrap remain unverified. Production cleanup emission remains disabled.

## Pass 94 — Indexed ownership replay and native entry snapshots (19 October 2026)

- Preindexed incoming/outgoing CFG edge ranges and per-node event ranges to reduce repeated scans inside the ownership-candidate fixed point.
- Added `sourceCFGOwnershipReplayWithEntrySnapshot`, seeding by parser declaration-node identity and preserving native moved-state facts as candidates only.
- Added parallel `BodyEnv.declNodeIds` metadata and maintained it on declaration insertion and environment cloning; connected aligned IDs/states to the BodyGuard audit bridge.
- Added duplicate declaration identity rejection, snapshot matched/unmatched counts, and consistency checks on graph/plan summary propagation.
- Pass 94 focused CTests passed 3/3; generated checker and ASan/leak gates passed; bounded Pass 89 runtime-counter tests passed five synthetic prediction comparisons.
- The full `bodycheck.lan --check`, full project CTest, fresh Pass 94 C++ build and stage-1/2/3 bootstrap fixed point remain unverified. Production cleanup emission and production parity remain disabled.


## Pass 96 (20 October 2026): ordered borrow endings and exact-source BodyGuard exit parity

- Replayed node-local borrow transitions in semantic `(sequence, transitionId)` order and rejected negative event sequence values. Rebind, last-use and scope-exit borrow-ending transitions remain explicit; unsupported owner mutations fail closed.
- Added direct BodyGuard per-exit records carrying guard AST, graph exit and source AST identities, exit kind/role, predicted/observed payload counts and validation/comparison status. The direct prediction builder derives bounded `DROP`/`TRANSFER` obligations from BodyGuard terminal nodes instead of taking its counts from the generic SourceCFG projection.
- Added identity-keyed observed-count comparison with exact-match, partial-coverage, wrong-count and wrong-source interface tests. Partial observations cannot claim complete parity, and successful test evidence cannot enable production cleanup emission.
- Added an exact-source tagged-`Result` array fixture. Its BodyGuard prediction of one payload drop matches the observed destruction count of one at Clang `-O0` and `-O3` under AddressSanitizer. Registered Pass 96 CTest subset passes 4/4; the uncached parity verifier also passes after regenerating the selfhost checker.
- The 73-entry production/native feature inventory validates. This is bounded exact-source evidence, not complete cleanup or language parity. Full project CTest and recursive stage-0 -> stage-1 -> stage-2 -> stage-3 fixed-point bootstrap have not been completed for Pass 96; production cleanup remains authoritative and `productionParityVerified = false`, `emissionEnabled = false`.

## Pass 97 (20 October 2026): nested per-exit BodyGuard runtime parity

- Added a nested tagged-`Result` fixture with three distinct terminal exits inside the matched consuming body. The source selects each exit through environment-controlled conditions while remaining one exact source program.
- Added a verifier that exports BodyGuard's direct exit predictions, maps each prediction to the source-AST return line and unique `(guard AST, graph exit, source AST)` identity, then runs the same source-derived executable on each branch and compares the predicted payload drop count with the observed destructor hook.
- Added AddressSanitizer runs for each exit at Clang `-O0` and `-O3`, Pass 97 CTest registration, and a 74-entry production/native feature inventory. All comparisons remain test-only; production cleanup emission is still disabled.
- The nested exact-source check extends branch coverage only for the named fixture. Recursive aggregate destruction, general ownership parity, full project-wide CTest, and the complete stage-0/1/2/3 fixed-point bootstrap remain separate release gates.

## Pass 98 (20 October 2026): tagged payload transfer, mismatch and owner-field destruction evidence

- Added exact-source fixtures for a matched payload returned to the caller, an `Err` value passing through a nonmatching `Ok` consuming guard, and a tagged aggregate payload with an owned array field plus scalar sibling.
- Added a targeted ASan/LSan runtime matrix that instruments only the named source function. At both Clang `-O0` and `-O3`, the transfer function observes zero destructions, the nonmatching `Err` owner is destroyed once on its fallback path, and the owned array field is destroyed once when the scalar sibling is returned (6/6 runtime checks pass).
- Added the integrated BodyGuard prediction verifier. It requires per-exit source AST identity for transfer/drop records and explicitly rejects attributing the nonmatching fallback line to the matched-body exit. Fresh selfhosted checker LLVM generation exceeded the current five-minute tool window during this pass, so the integrated gate is registered but not claimed as passed.
- Registered a standalone fast runtime CTest, the integrated BodyGuard CTest, and the Pass 98 77-feature inventory checker. Kept `productionParityVerified = false` and `emissionEnabled = false`.
- Recursive aggregate cleanup parity, the full project CTest suite and a new stage-0/1/2/3 bootstrap fixed-point proof remain release gates.


## Pass 100 (20 October 2026): bounded recursive owned-field path model

Pass 100 adds a typed recursive field-path layout model for BodyGuard. Paths carry stable IDs, parent IDs, owner/field/type identities, depth, kind, multiplicity, and explicit known backing-array release counts. Traversal is bounded to depth 16 and 256 records. A fresh selfhosted checker export validates the `Root99 -> Branch99 -> Leaf99` layout as five paths at depth three with three known dynamic-array backing releases. Array-of-aggregate runtime multiplicity, borrowed-reference fields, and recursive type cycles are deliberately reported incomplete.

The fresh model verifier passes all five stages, including the generated checker's no-C++-linkage audit. The registered Pass 100 CTest selection passes 2/2 (recursive field model and inventory), and the production/native feature inventory validates with 79 records. These are type-layout results, not recursive exit-specific destruction parity: a known field-layout release count is not equated with BodyGuard's top-level payload-drop obligation. `recursiveFieldDropComplete = false`, `productionParityVerified = false`, and `emissionEnabled = false` remain unchanged. Full project CTest, optimized release build, and fresh stage-0/1/2/3 bootstrap fixed point remain unverified.

See `LannerLang-Pass-100-Report.md`, `LannerLang-Pass-100-Ownership-Note.md`, `LannerLang-Pass-100-Bootstrap-Audit.md`, `LannerLang-Pass-100-Remaining-Work.txt`, and `production-native-feature-inventory-pass100.md`.

## Pass 99 (20 October 2026): nested owner teardown and predictor metric boundaries

- Added three-level `Root99 -> Branch99 -> Leaf99` runtime coverage with three owned arrays and three independently selected return exits. All three backing allocations are released for each exit under AddressSanitizer at Clang `-O0` and `-O3` (6/6 runtime cases).
- Added flat three-owned-field source coverage. BodyGuard emits one AST-keyed top-level payload `DROP` obligation while runtime sees three allocator releases. The test records this as a measurement-unit boundary, not as parity.
- Fixed Pass 98 integrated checker harness portability by invoking the native no-C++-linkage audit through `bash`, and fixed matching of return expressions embedded on the same source line as `take ... -> return ...`.
- Revalidated Pass 97 source-exit parity and the Pass 98 BodyGuard/runtime transfer, nonmatching-variant and shallow owner-field cases. The focused regression selection passed 7/7 CTests.
- Added source-archive helper portability validation and expanded the production/native feature inventory to 78 records.
- Recursive field-path prediction remains unsupported, nested BodyGuard inference remains partial, and production cleanup remains fail-closed (`productionParityVerified = false`, `emissionEnabled = false`). Full-project CTest and stage-0/1/2/3 bootstrap fixed-point proof remain open.
