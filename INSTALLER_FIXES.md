# Lanner 4.0.0 — Installer Fixes and Release Verification

This is the fix report for the broken 4.0.0 installer chain. Every item below was
reproduced, fixed, and re-verified end to end on a clean Linux x86_64 machine using the
pinned LLVM/Clang 23.1.2 release archive (SHA-256 `b5ed9675…95b7`, confirmed against the
official download).

## What was broken

### 1. `tools/install.sh` — the in-package installer (critical)

- It looked for the compiler at `../bin/lanner` relative to itself, but the release layout
  (and the pip bootstrapper) put it at `bin/lanner` beside `install.sh`, so every install
  failed with `error: lanner binary not found next to this installer`.
- Even with the path corrected, it copied **only** the driver shell script as `lanner-bin`.
  The driver needs `lanner-native-core`, `bin/frontend/*`, and
  `share/lanner/runtime/lanner_runtime.c` beside it; every compile mode of such an
  "install" fails (exit 127 / link errors).
- It always downloaded the full ~2 GB LLVM archive, extracted all of it, had no offline or
  system-Clang path, no PATH management, no uninstaller, and a checksum failure that
  exited silently.

**Fix:** complete rewrite. Installs the whole native toolchain (bin, share, examples,
LICENSE, VERSION), reuses a system Clang 15+ when present, otherwise downloads the pinned
LLVM 23.1.2 with checksum verification and selective extraction (clang + resource headers
only), writes a `lanner` wrapper plus a generated `lanner-uninstall`, manages PATH
rustup-style, guards `--system` installs with a clear "rerun with sudo" message, and
smoke-compiles `hello.lan` at the end. Options: `--system`, `-y`, `--no-modify-path`,
`--no-llvm`, `--llvm-archive FILE`, `-h/--help`.

### 2. `tools/package-release.sh` — the package had no installer (critical)

The tarball contained only `bin/`, `share/`, `SHA256SUMS`, `examples/`, `LICENSE`,
`VERSION`. `lanner-install` (pip) runs `<package>/install.sh` after extraction — which did
not exist — and the documented `./install.sh` quick start was likewise impossible.

**Fix:** the package now ships `install.sh` (executable, package root) and a generated
`README.txt`, and its `SHA256SUMS` covers every file in the package.

### 3. Missing `CMakeLists.txt` — the source build was 100% broken (critical)

`tools/install-from-source-g++.sh`, README, CONTRIBUTING.md, docs/INSTALL.md and
docs/release/README.md all document `cmake -S . -B build`, but the source drop contained no
CMake file (the README badge even links to it). The documented source install failed at
the very first cmake invocation.

**Fix:** restored `CMakeLists.txt` (C++17; explicit source list; `LANNER_CLANG_EXECUTABLE`
and `LANNER_RUNTIME_SOURCE` cache options; MSVC `/STACK` and MinGW `--stack` link flags
matching the driver's 64 MiB stack note; install rules) and a portable CTest smoke suite at
`tests/smoke/lanner_smoke.cmake` (usage, 13-example `--check` corpus, `--emit-llvm`, a
negative case, and a full build+run of `hello.lan` when Clang 15+ is available).
`LANNER_BUILD_TESTS=ON` + `ctest --test-dir build` works as documented.

### 4. `tools/install-from-source-g++.sh` — installed an unusable compiler

It copied only the bare `lanner` binary: no hosted runtime (so runtime-backed programs
fail to link), no Clang discovery, no examples, no uninstaller.

**Fix:** also installs `share/lanner/runtime/lanner_runtime.c` and the examples, writes a
`lanner` wrapper (runtime path + system-Clang discovery), a `lanner-uninstall`, and
verifies the freshly built compiler before and after install. `LANNER_SOURCE_DIR` builds
from a local tree instead of cloning; `LANNER_NO_MODIFY_PATH=1` skips PATH editing.

### 5. Native driver required Clang for everything

`lanner --help` exited 127 with "Clang is required" on any machine without a Clang, even
though help/check/dump modes never touch Clang. The error text itself only claimed Clang
was needed for "object, assembly, executable, and run modes".

**Fix:** `tools/lanner-native-driver.sh` (and the shipped `dist-native/bin/lanner`)
require Clang only for `--emit-llvm`, `--emit-object`, `--emit-asm`, executable builds,
`--run`, and `--script` (the native core validates its emitted IR with Clang, so IR
emission genuinely needs it). All source-inspection modes work without a Clang install.

### 6. `packaging/python/lanner_installer.py` (pip bootstrapper)

- Windows ZIP extraction had none of the unsafe-path checks the Linux tar path had
  (zip-slip).
- `release["tag_name"].lstrip("v")` strips *all* leading `v` characters.
- An unexpected package layout raised a bare `StopIteration` traceback.
- No way to pass installer flags non-interactively.

**Fix:** safe extraction for both archive types, single-`v` tag handling, a clear error
for unexpected layouts, and `-y` / `--no-llvm` / `--no-modify-path` forwarded to the
in-package installer (mapped to `-Yes` / `-NoLlvm` / `-NoModifyPath` on Windows).

### 7. `tools/install.ps1` ignored `LANNER_PREFIX`

The pip bootstrapper passes the chosen prefix through the `LANNER_PREFIX` environment
variable; the PowerShell installer silently installed to `%USERPROFILE%\.lanner` anyway,
so the bootstrapper reported the wrong install location.

**Fix:** `LANNER_PREFIX` (if set) is authoritative for the install root.

### 8. Documentation drift

- `docs/release/README.md` "Package contents" described a layout that was never produced
  (`lib/lanner_runtime.c`, a missing `README.txt`), and the Windows section referenced a
  non-existent `%LOCALAPPDATA%\Lanner` location.
- The root `SHA256SUMS.txt` manifest did not cover two
  `tests/bootstrap/function_body` fixtures.

**Fix:** both docs now describe the real layout and working commands; `Bootstrap.md`
documents the restored production C++ build; the manifest was regenerated and now covers
all 1053 files (`tools/verify_sha256sums.sh` passes).

## What was verified (all on this machine, Linux x86_64)

1. `cmake -S . -B build -DLANNER_BUILD_TESTS=ON` + `cmake --build build` builds `lanner`
   with g++ 14.2; `ctest` passes all smoke checks (including the full build+run of
   `hello.lan` with LLVM 23.1.2 on PATH).
2. `tools/package-release.sh` produces `lanner-4.0.0-linux-x86_64.tar.gz` with the
   installer inside; its `.sha256` sidecar is generated.
3. The extracted package's `./install.sh` (with `--llvm-archive` and the official 2 GB
   LLVM 23.1.2 tarball) installs the complete toolchain + LLVM side by side and passes its
   built-in smoke test ("Hello, LANNER!").
4. Through that installed `lanner`: all 31 runtime-backed example exit codes from the
   bootstrap regression gate match (backend_process…deref_method_call), `devops_script`
   with arguments exits 42, and every driver mode works (`--check`, `--dump-tokens`,
   `--dump-ast`, `--dump-comptime` via workers, `--check-bodies`, `--expand-imports`,
   `--emit-llvm`, `--emit-object`, `--emit-asm`, `-o` build + run, negative case
   rejected). `lanner-uninstall` removes the install and PATH entries.
5. `lanner-init.sh --archive <package>` (rustup-style path) installs under `~/.lanner`,
   reuses the system Clang, and runs `hello.lan`.
6. `tools/install-from-source-g++.sh` with `LANNER_SOURCE_DIR` builds with CMake + g++,
   installs binary + runtime + examples + wrapper + uninstaller, and compiles/runs
   `hello.lan` and `clock.lan` (exit 42); `borrow_escape.lan` is correctly rejected.
7. The pip bootstrapper (`lanner_installer.py`) was exercised against a mocked GitHub
   release containing the real package: correct asset selection, safe extraction, prefix
   honored, layout verified, hello compiled and run, tag handling and zip-slip rejection
   unit-checked.
8. `bootstrap.sh` (native seeded bootstrap, trust-root seed through stage 3) passes with
   the updated driver; the shipped `dist-native` integrity (`SHA256SUMS`) is verified.

## Release checklist for the maintainer

1. Publish `lanner-4.0.0-linux-x86_64.tar.gz` **and** `lanner-4.0.0-linux-x86_64.tar.gz.sha256`
   as release assets (tag `v4.0.0`), next to them `lanner-init.sh` and `lanner-uninstall.sh`.
2. The pip bootstrapper picks the asset up automatically (`lanner-install`).
3. The Windows x86_64 package (`bin\lanner.exe`, `install.ps1`) is **not** part of this
   source drop: it needs a Windows build of the compiler. Until it is published, the
   Windows path errors cleanly ("Latest release has no windows-x86_64.zip compiler
   asset"), and `install.ps1` remains the documented entry point for when it exists.
4. Re-run `tools/verify_sha256sums.sh . SHA256SUMS.txt` after any further source change.
