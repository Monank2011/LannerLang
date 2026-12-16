# Hardening report v12 (closing the v11 known gaps)

Rule: anything the oracle enforces, native enforces identically, and every oracle change ships
with its native counterpart. v12 addresses every item listed under v11's Known gaps; the
outcome of each is stated explicitly.

## Gap: loop-analysis memoization disabled / emitter miscompile
- Root cause found, and it was two separate things. The reported "structs with two or more
  dynamic-array fields are miscompiled" was a test artifact: a program returning 309 exits
  with 309 & 0xFF = 53 on BOTH sides (exit codes truncate to 8 bits); the native was correct
  all along. The real defect was the memo itself: it rebuilt environments by moving their
  array fields out of callee locals through `&mut` references (`dst.f = src.f`). Nothing
  invalidates a source moved through a reference, so the callee's scope-exit drop destroyed
  the same arrays a second time - heap corruption and false ownership facts.
- Fixed: `checkBodyStmtChainMemo` now moves whole environments by value in and out (a legal,
  emitter-tracked move), `bodyMemoEnvRestore` returns a fresh `BodyEnv`, and no field-by-field
  moves through references remain. The memo is enabled
  (`BODY_CHAIN_MEMO_MAX_ENTRIES = 16384`).
- Loop-nesting limit lifted from 9 to 12 on both sides with byte-identical rejection text
  (`Type error at 15:53: loop nesting is too deep (limit 12)` at depth 13). 12 is what the
  analysis tolerates today: each loop level explores a small state lattice (entry,
  fall-through, carry and backedge modes compound across levels), measured at about 5 s of
  checking at depth 12; deeper nests exceed the bounded-work budget. The budget remains the
  fail-closed backstop. Lifting to the statement bound (1024) needs the memo to collapse the
  mode lattice, which stays future work.

## Gap: statement-depth guard at parse time
- The native's 1024-statement rule now lives in the check phase (bodycheck.lan), exactly like
  the oracle's flow pass: same bound, same wording, same first-offender location. The
  parser-side guard was raised to 8192 as a pure stack-safety backstop (4x the check limit,
  well inside the driver's raised 64 MiB stack).
- Verified: the if-family boundary matches (both accept 1023, reject 1024 with identical
  text), and `--dump-ast` of a 1500-deep statement nest is now byte-identical on both sides
  (previously the native alone failed).

## Gap: Windows on-host execution
- Still open: this sandbox has no Windows host. The v11 link-time reserves remain (64 MiB
  stack for every Windows-target link), verified through PE headers of cross-linked binaries.

## Fixes found and landed while closing the above
- Oracle: pushing an owning struct into a dynamic array left the source local live, so its
  scope-exit destructor double-freed the transferred resources (SIGABRT). The push site now
  marks the value's place moved after emission, like a regular by-value call argument.
  Both sides now run the reproducer and exit identically (309 & 0xFF = 53).
- Native: `dst.f = src.g` (a projection store through a reference) was accepted and left the
  source live - the same double-destroy the oracle's pass 102 rejects at check time. The
  emitter's lvalue-store path now enforces the same rule, so both frontends reject it.
- Native: the aggregate-origin type walkers had depth-16 safety guards that false-rejected
  deep finite struct types ("cannot store an aggregate with untracked borrow origins" at
  30-deep nested structs). Type recursion is impossible (recursive struct types are rejected
  at declaration time), so the guards are raised to 4096. The fieldchain parity family now
  matches: oracle and native both accept 407 links and reject 408 with identical text.
- Error-text alignment: fixed-array push/pop/reserve now use the oracle's per-method
  wordings; const-assignment uses `Assignment at line N modifies const 'x'`; range-bound
  mismatches use `range bounds have different integer types (u64 and i32) at line N` with
  both types rendered exactly like `TypeChecker::typeToString`; struct-literal field type
  mismatches use `expected T, got U` on the initializer value. The v11 sampling diff is now
  clean (the single remaining difference is the raw-worker-input artifact noted below).

## Verification
- Trust root: selfhost/compiler.lan changed, so the seed was regenerated through the seeded
  stages; stage-2 and stage-3 IR are byte-identical and the new pin reproduces itself.
- Bootstrap gate: 114/115 native example runs pass. The devops_script `--script` run exits 20
  where the gate pins 42 - the C++ oracle exits 20 in this same sandbox, so the two sides
  agree (parity holds); the pinned 42 was validated in the original environment. This is an
  environment difference, not a compiler difference.
- Example sweep: 91 AGREE; the only disagreements are game_full and game_graphics, the
  documented bootstrap-scope exclusions (fail-closed refusal by design).
- Nesting families: chain 4095=4095, if 1023=1023, while 12=12, cast 4094=4094,
  fieldchain 407=407, all with byte-identical first-rejection text.
- Negative corpus: body-phase rejections byte-identical. One known artifact remains: feeding
  a module-importing source directly to the worker (without the driver's import expansion)
  reports the parse error instead of the oracle's post-expansion error; the driver path -
  which every shipped tool uses - expands imports first and agrees.

## Known gaps
- Loop nesting beyond 12 (see above): the memo does not yet collapse the pass-mode lattice;
  the shared limit stays at 12 with the bounded-work budget as backstop.
- On-host Windows execution remains unverified (no Windows host available here).
- The native body checker's workers need the driver's raised stack limit for very deep
  statement nests (a 1023-deep if-nest segfaults when a worker is invoked directly under an
  8 MiB stack; through the driver, which raises to 64 MiB, it checks cleanly). The oracle
  binary has the same exposure under a small stack.
