#!/usr/bin/env python3
# Oracle/native nesting parity harness.
#
# Paths come from the environment (defaults match a fresh checkout after bootstrap.sh):
#   ORACLE       reference compiler binary (tools/build_reference_oracle.sh output)
#   DRV          native driver (tools/lanner-native-driver.sh)
#   plus LANNER_NATIVE_CORE / LANNER_NATIVE_FRONTEND_DIR / LANNER_RUNTIME_SOURCE / LANNER_CLANG
# for the driver, as in tools/sweep_against_oracle.sh.
#
# For every family it binary-searches the largest n each side accepts with --check, then
# compares BOTH the acceptance boundary and, one level past it, the first `ERROR ...` line
# (the machine-readable rejection contract both sides print on stdout). A family matches
# only when the maxima are equal and the minimal-reject texts are byte-identical.
import subprocess, sys, os, re
from families import FAMILIES

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ORA = os.environ.get("ORACLE", os.path.join(ROOT, "build", "lanner"))
DRV = os.path.join(ROOT, "tools", "lanner-native-driver.sh")
env = dict(os.environ,
           LANNER_CLANG=os.environ.get("LANNER_CLANG", "clang"),
           LANNER_NATIVE_CORE=os.environ.get("LANNER_NATIVE_CORE", os.path.join(ROOT, "build-native-seeded-bootstrap", "lanner-native-core")),
           LANNER_NATIVE_FRONTEND_DIR=os.environ.get("LANNER_NATIVE_FRONTEND_DIR", os.path.join(ROOT, "dist-native", "bin", "frontend")),
           LANNER_RUNTIME_SOURCE=os.path.join(ROOT, "src", "runtime", "lanner_runtime.c"))

def run(side, text, tag):
    path = "/tmp/par_%s_%s.lan" % (tag, side)
    open(path, "w").write(text)
    if side == "oracle":
        r = subprocess.run([ORA, path, "--check"], capture_output=True, text=True, timeout=300)
    else:
        r = subprocess.run(["bash", DRV, path, "--check"], capture_output=True, text=True, timeout=300, env=env)
    first_error = ""
    for line in (r.stdout or "").splitlines():
        if line.startswith("ERROR "):
            first_error = line
            break
    return r.returncode, first_error

def maxok(side, fam, hi):
    lo = 1
    rc, _ = run(side, FAMILIES[fam](1), fam + "_1")
    if rc != 0:
        return 0
    while lo < hi:
        mid = (lo + hi + 1) // 2
        rc, _ = run(side, FAMILIES[fam](mid), fam)
        if rc == 0: lo = mid
        else: hi = mid - 1
    return lo

fams = sys.argv[1:] or list(FAMILIES)
bad = 0
for f in fams:
    hi = 5000 if f in ("if", "while") else 9000
    o = maxok("oracle", f, hi)
    n = maxok("native", f, hi)
    line = "PARITY GAP"
    o_rc, o_err = run("oracle", FAMILIES[f](o + 1), f + "_rej")
    n_rc, n_err = run("native", FAMILIES[f](n + 1), f + "_rej")
    text_ok = (o_err == n_err)
    if o == n and text_ok:
        line = ""
    else:
        bad += 1
        if o == n and not text_ok:
            line = "   <-- TEXT GAP"
    print("%-10s oracle_max=%5d native_max=%5d%s" % (f, o, n, line), flush=True)
    if line and o == n:
        print("   oracle: %s" % o_err[:140])
        print("   native: %s" % n_err[:140])
print("families=%d gaps=%d" % (len(fams), bad))
sys.exit(1 if bad else 0)
