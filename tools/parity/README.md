# Oracle/native nesting parity harness

`families.py` generates deeply nested Lanner sources per family: chains, parentheses, unary
and `!` chains, calls, `&&` chains, casts, compile-time chains, `if`/`while` nesting, and,
since v11, postfix **field chains** (`x.f.f.f...` through nested struct types), which only
the shape walker bounds.

`bsearch.py` binary-searches the largest size each side accepts with `--check`, and also
compares the first `ERROR ...` rejection line one level past the boundary (the shared
machine-readable contract on stdout).

Paths are read from the environment (`ORACLE`, `LANNER_NATIVE_CORE`,
`LANNER_NATIVE_FRONTEND_DIR`, `LANNER_CLANG`); defaults match a fresh checkout after
`bootstrap.sh`. Run from this directory, e.g.:

    ORACLE=../../build/lanner python3 bsearch.py chain while fieldchain

A family matches when the oracle and native maxima are equal AND the minimal-reject error
texts are byte-identical. Every family in the v11 tree matches.
