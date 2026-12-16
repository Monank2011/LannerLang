# Ownership comparison against rustc

`gen2.py SEED COUNT DIR` writes COUNT matched programs, `cNNN.lan` and `cNNN.rs`, built from the same random
choices: vectors and arrays, moves, views, `&mut`, struct moves, reinitialization.

`run_cmp.sh FIRST LAST` (expects `cases/` next to it, plus `lanner`, a clean oracle build and `rustc`) records
whether the Lanner checker, the oracle and rustc each accept each program, compares printed output where all
three accept, and runs accepted Lanner programs under AddressSanitizer and UndefinedBehaviorSanitizer.

Result for seed 99, 200 programs: 84 accepted by all three, 116 rejected by all three. No program was accepted
by Lanner and rejected by rustc, or the reverse. Among the 84, 72 printed identical output, and 12 hit an
out-of-range slice: rustc panics with a message, Lanner traps. Those 12 print the same stdout after the fix.
