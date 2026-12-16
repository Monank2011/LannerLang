#!/usr/bin/env python3
"""Random program generator for the Lanner oracle/native differential fuzzer.

Generates small deterministic programs exercising the historically divergent areas:
integer/float casts, literal-only expressions under every integer type, push/pop on
dynamic arrays, slices and View bindings, printing of every integer width (including
u64 >= 2^63), assignments between integer types (accepted and rejected), and function
returns. Every program's main explicitly returns an exit code.

Usage: python3 gen.py SEED COUNT OUTDIR
"""
import os
import random
import sys

INT_TYPES = ["i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64", "usize", "isize"]
SMALL_INTS = ["i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64"]
BINOPS = ["+", "-", "*", "&", "|", "^"]
LIT_ONLY_EXPRS = [
    "2 ^ 5", "(2 ^ 5)", "-2", "-(2)", "-(2 + 3)", "(2)", "2 + 5", "(2 + 5)",
    "-2 & 12", "-(2) & 12", "(2) & 12", "2 & 12", "1 << 3", "6 / 2", "5 % 3",
    "~5", "(1 + 2) * 3", "0x10 | 0x01", "-(0x0f & 0x07)",
]
CAST_VALUES = ["1e30", "-1e30", "0.0 / 0.0", "3.9", "-3.9", "1e300", "-1e300", "2.5e10", "0.5"]


def gen_program(rng, idx):
    lines = []
    kind = idx % 7
    if kind == 0:
        # literal-only initializer under a random integer type
        ty = rng.choice(SMALL_INTS)
        expr = rng.choice(LIT_ONLY_EXPRS)
        c = rng.choice(["", "c", "(c)"])
        if c:
            lines.append(f"main() i32:")
            lines.append(f"    c: {ty} = 12")
            lines.append(f"    r: {ty} = {expr} & {c}" if rng.random() < 0.5 else f"    r: {ty} = {c} & {expr}")
            lines.append("    print(r)")
        else:
            lines.append("main() i32:")
            lines.append(f"    r: {ty} = {expr}")
            lines.append("    print(r)")
        lines.append("    return 0")
    elif kind == 1:
        # float -> int saturating casts at every width
        ty = rng.choice(SMALL_INTS)
        v = rng.choice(CAST_VALUES)
        lines.append("main() i32:")
        lines.append(f"    a: f64 = {v}")
        lines.append(f"    x: {ty} = a as {ty}")
        lines.append("    print(x)")
        lines.append(f"    y: f64 = -({v})")
        lines.append(f"    z: {ty} = y as {ty}")
        lines.append("    print(z)")
        lines.append("    return 0")
    elif kind == 2:
        # push/pop with matching and mismatched element types
        ety = rng.choice(["i32", "u32", "i64", "u64", "i8", "u8"])
        vty = rng.choice(["i32", "u32", "i64", "u64", "i8", "u8"])
        val = rng.choice(["7", "300", "-5", "1000000"])
        lines.append("main() i32:")
        lines.append(f"    xs: []{ety} = []{ety}.new()")
        if rng.random() < 0.5:
            lines.append(f"    xs.push({val})")  # literal adopts the element type
        else:
            lines.append(f"    v: {vty} = {val}")
            lines.append("    xs.push(v)")  # typed variable: must match or be rejected
        lines.append("    print(xs.len() as i64)")
        lines.append("    return 0")
    elif kind == 3:
        # slices: literal bounds, variable bounds, unannotated bindings
        bty = rng.choice(["usize", "u64", "i64", "i32"])
        lines.append("main() i32:")
        lines.append("    xs: []i32 = [1, 2, 3, 4, 5]")
        if bty == "usize":
            lines.append("    lo: usize = 1")
            lines.append("    hi: usize = 3")
            lines.append("    v = xs[lo:hi]")
            lines.append("    print(v[0])")
        else:
            lines.append(f"    lo: {bty} = 1")
            lines.append(f"    hi: {bty} = 3")
            lines.append(f"    w: View[i32] = xs[lo:hi]")
            lines.append("    print(w[0])")
        lines.append("    u: View[i32] = xs[0:2]")
        lines.append("    print(u[1])")
        lines.append("    return 0")
    elif kind == 4:
        # printing every width, including u64 >= 2^63
        lines.append("main() i32:")
        lines.append("    a: u64 = 18446744073709547520")
        lines.append("    b: u64 = 9223372036854775808")
        lines.append("    print(a)")
        lines.append("    print(b)")
        lines.append("    c: u32 = 4000000000")
        lines.append("    print(c)")
        lines.append("    d: i64 = -9223372036854775808")
        lines.append("    print(d)")
        lines.append("    return 0")
    elif kind == 5:
        # typed assignments / returns: some valid, some cross-type (must be rejected)
        a, b = rng.sample(SMALL_INTS, 2)
        lines.append(f"fn f(v: {a}) {b}:")
        lines.append(f"    return v as {b}")
        lines.append("main() i32:")
        lines.append(f"    x: {a} = 5")
        if rng.random() < 0.5:
            lines.append(f"    y: {b} = x")  # cross-type assignment: rejected
        else:
            lines.append(f"    y: {b} = f(x)")
        lines.append("    print(y)")
        lines.append("    return 0")
    else:
        # pop on possibly-empty arrays and index traps
        empty = rng.random() < 0.4
        lines.append("main() i32:")
        lines.append("    xs: []i32 = []i32.new()")
        if not empty:
            lines.append("    xs.push(11)")
            lines.append("    xs.push(22)")
        lines.append("    a: i32 = xs.pop()")
        lines.append("    print(a)")
        lines.append("    return 0")
    return "\n".join(lines) + "\n"


def main():
    seed, count, outdir = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
    os.makedirs(outdir, exist_ok=True)
    rng = random.Random(seed)
    for i in range(count):
        with open(os.path.join(outdir, f"fz{i:03d}_{['lit','cast','push','slice','print','assign','pop'][i % 7]}.lan"), "w") as f:
            f.write(gen_program(rng, i))
    print(f"generated {count} programs in {outdir}")


if __name__ == "__main__":
    main()
