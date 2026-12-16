# Ownership fuzzing

`gen_own.py SEED COUNT DIR` writes COUNT programs that mix moves, views, borrows, struct moves and
reinitialization. Run each with the native checker and the oracle. Both must agree on accept or reject.
For accepted programs, build with AddressSanitizer and UndefinedBehaviorSanitizer and compare the
output with the oracle's. Checking the sanitizer pipeline is a separate step: a deliberately faulty
program must be caught before a clean result means anything.

The batch that found the reassignment hole (fixed in 4.0.0) was `gen_own.py 5 150`. Its accepted
set shrank by exactly the two programs with a view alive across `xs = ...`, and nothing new was accepted.
