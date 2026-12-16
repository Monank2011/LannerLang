#!/usr/bin/env python3
"""Differential fuzzer: run every generated program through the C++ oracle and the
native driver at every optimization profile and compare.

A row agrees when both sides accept and print identical stdout with identical exit
codes, or both sides reject with the same exit code (the driver prints rejection
diagnostics to stderr by design; the oracle prints them to stdout).

Output: fuzz/results.tsv with columns name, oracle, native, status
  oracle/native columns hold the exit code, or ERR for a rejection (exit 1 with no
  program output), TIMEOUT for a timeout.
  status: AGREE | NATIVE_DIFF | ORACLE_DIFF | BOTH_WRONG (both crash with distinct
  signals or both produce no output and a nonzero exit for a program that must run).

Usage: python3 run_diff.py [SEED] [COUNT] [PROFILE]
Env:   ORACLE, LANNER_CLANG, ROOT, and dist-native/bin/lanner must be set/valid.
"""
import os
import shutil
import subprocess
import sys

ROOT = os.environ.get("ROOT", "/home/z/my-project/work/lanner/LannerLang-4.0.0")
ORACLE = os.environ.get("ORACLE", "/home/z/my-project/work/build/lanner-oracle")
NATIVE = os.path.join(ROOT, "dist-native/bin/lanner")
FUZZ = os.path.join(ROOT, "fuzz")


def run(cmd, cwd, timeout):
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout, stdin=subprocess.DEVNULL)
        return p.returncode, p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return "TIMEOUT", ""


def classify(name, oe, oo, ne, no):
    # The oracle prints its rejection contract line to stdout; the native driver
    # prints diagnostics to stderr. A rejection is an exit of 1 with no program
    # output (oracle output, when present, starts with ERROR/lanner:).
    o_reject = (oe == 1) and (not oo or oo.startswith("ERROR") or oo.startswith("lanner:"))
    n_reject = (ne == 1 and not no)
    if oe == "TIMEOUT" or ne == "TIMEOUT":
        return "TIMEOUT"
    if o_reject and n_reject:
        return "AGREE"
    if oe == ne and oo == no:
        return "AGREE"
    if oe != ne or oo != no:
        return "NATIVE_DIFF" if (not n_reject and o_reject) or (oe == ne and oo != no) else "ORACLE_DIFF"
    return "AGREE"


def main():
    seed = int(sys.argv[1]) if len(sys.argv) > 1 else 20261114
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 105
    profile = sys.argv[3] if len(sys.argv) > 3 else "fast"
    corpus = os.path.join(FUZZ, "corpus")
    subprocess.run([sys.executable, os.path.join(FUZZ, "gen.py"), str(seed), str(count), corpus], check=True)
    rows = []
    counts = {}
    for fn in sorted(os.listdir(corpus)):
        if not fn.endswith(".lan"):
            continue
        path = os.path.join(corpus, fn)
        import tempfile
        wd = tempfile.mkdtemp(prefix="fzdiff-")
        oe, oo = run([ORACLE, path, "--run"], wd, 60)
        ne, no = run([NATIVE, path, "--run", f"-{profile}"], wd, 120)
        ne_raw, no_raw = run([NATIVE, path, "--run", "-raw"], wd, 120)
        status = classify(fn, oe, oo, ne, no)
        # -raw and -fast must agree with each other as well (cast saturation)
        raw_same = (ne_raw == ne) and (no_raw == no)
        if status == "AGREE" and not raw_same:
            status = "NATIVE_DIFF"
        name = fn[:-4]
        rows.append(f"{name}\t{'ERR' if oe == 1 and not oo else oe}\t{'ERR' if ne == 1 and not no else ne}\t{status}")
        counts[status] = counts.get(status, 0) + 1
        shutil.rmtree(wd, ignore_errors=True)
    with open(os.path.join(FUZZ, "results.tsv"), "w") as f:
        f.write("\n".join(rows) + "\n")
    print("\n".join(rows))
    print("SUMMARY:", counts)


if __name__ == "__main__":
    main()
