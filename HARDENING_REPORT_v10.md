# Hardening report v10 (native parity with the oracle)

Rule: anything the oracle enforces, native enforces identically, and every oracle change ships with its native counterpart.

## Oracle changes
- `Scope::resolve` is iterative. A recursive walk overflowed the C++ stack on about 2000 nested blocks (SIGSEGV).
- Statement nesting in the flow pass is limited to 1024 levels (`statement nesting is too deep`). Each level costs several KB of recursion, so the limit sits below the stack budget.
- Loop nesting is limited to 8 levels per function body (`loop nesting is too deep (limit 8)`). Deeper nests make the borrow analysis cost grow exponentially.
- Float-literal comment corrected: overflow and underflow are both rejected.

## Native changes (same rules, same counting)
- Parser guards on the five expression entry points (limit 2048, five units per parenthesis level).
- AST height limit of 4095 on binary, unary, cast, call, index and arena nodes (oracle walker limit).
- Statement limit of 1024 and loop limit of 8, matching the oracle.
- Compile-time evaluator limit of 2048 (`comptime expression nesting is too deep`).
- Emitter cap raised to 4096 so codegen covers everything the checker accepts.
- Float literals: exponents without a decimal point are normalized for LLVM; out-of-range literals are lexer errors.
- Digit separators: stray separators and identifier characters after a number are lexer errors.
- Compound `/=` `%=` `<<=` `>>=` trap like their binary forms; shift counts are checked.
- Driver: raises the soft stack limit (to 64 MB where allowed) and reports nesting errors by name.
- Fixed earlier native gaps: multi-parameter function-pointer struct fields, `i128`/`u128`, `v128`/`v512`.

## Verification
- Nesting families (chain, paren, unary, not, call, and, mulparen, cast, ctchain, if, while): identical accept limits on both sides (tools/parity).
- Emission and execution at family boundaries match the oracle.
- Oracle fixtures (535 files): identical results before and after the oracle changes.
- Negative differential (140 files): 0 mismatches.
- Example sweep: 90 agree; the 3 `game_*` programs are exclusions listed in bootstrap-scope.txt.
- Bootstrap fixed point: stage-2 and stage-3 cores emit identical IR.

## Known gaps
- Native nested-loop checking is multiplicative: each loop level runs its body about five times (entry, fall-through, carry, and fixpoint passes), so cost grows about 5^depth. The 8-loop rule bounds this. The real fix is memoization of loop results on their entry state, or a single dataflow fixpoint as the oracle uses. Lifting the 8-loop limit depends on that work.
- Stack: deep emission needs about 4-8 MB of stack. The driver raises the limit on Linux and macOS. Windows needs a larger stack reserve at link time (not tested here).
- `dist-native/` still holds the previous binaries; rebuild through bootstrap.sh.
- Postfix field and index chains are counted by height only where they are created in the postfix loop; full walker parity for every node kind is not claimed.
- Oracle and native error locations differ in format; acceptance and exit codes are what is compared.
