# **LannerLang 4.0.0 Release Packages**

> **Lanner was created and is developed by Monank Gohil, who began developing it at age 15.**

The 4.0.0 binary-package layout documented here is separate from the source-only archive. When the corresponding GitHub release assets are published, the Linux x86_64 and Windows x86_64 packages contain the `lanner` compiler and install wrapper. The installer downloads the official **LLVM/Clang 23.1.2** archive, verifies its SHA-256 checksum, and installs it side by side under Lanner's own directory. It does not replace or modify a system LLVM installation.

## Recommended installation

### Linux

```sh
tar -xzf lanner-4.0.0-linux-x86_64.tar.gz
cd lanner-4.0.0-linux-x86_64
./install.sh
export PATH="$HOME/.local/lanner/4.0.0/bin:$PATH"   # already in PATH after opening a new terminal
lanner examples/hello.lan --run
```

Use `sudo ./install.sh --system` to install under `/usr/local/lib/lanner/4.0.0` (it links `lanner` into `/usr/local/bin`).

`install.sh` options: `-y` (assume yes), `--no-modify-path`, `--no-llvm` (never download LLVM; require a system Clang 15+), `--llvm-archive FILE` (install from a local LLVM 23.1.2 tarball, checksum-checked), `--system`, `--help`. A system Clang/LLVM 15 or newer is reused automatically; otherwise the pinned LLVM 23.1.2 is downloaded side by side. An uninstaller is installed as `lanner-uninstall`.

### Windows

When a Windows x86_64 package is published, extract the ZIP, open PowerShell in the extracted directory, and run:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\install.ps1
lanner.cmd .\examples\hello.lan -o hello.exe
.\hello.exe
```

The Windows installer adds `%USERPROFILE%\.lanner\bin` to your user PATH (or the `LANNER_PREFIX` passed by the pip bootstrapper), uses a system Clang 15+ when one is installed, and otherwise stores the official x86_64 LLVM archive at `%USERPROFILE%\.lanner\llvm\23.1.2`.

## Pinned LLVM downloads

- Linux: `LLVM-23.1.2-Linux-X64.tar.xz`
- Windows: `clang+llvm-23.1.2-x86_64-pc-windows-msvc.tar.xz`
- Official release: [LLVM 23.1.2](https://github.com/llvm/llvm-project/releases/tag/llvmorg-23.1.2)

The installers verify these SHA-256 values before extraction:

```text
Linux:   b5ed9675149cc837c282e9b6962c276c9fa62863d5b2f91537b60848552995b7
Windows: 8fb91cdc44fcbbdcf6b3ffd0a1f9859abd14a3c3aae4423c2b6d4a4f90bf0095
```

## Package contents

- `bin/lanner` — the native toolchain driver (installed as `lanner-native` behind a `lanner` wrapper)
- `bin/lanner-native-core` — the Lanner-generated native compiler core
- `bin/frontend/` — the Lanner-written lexer/parser/comptime/declaration workers
- `share/lanner/runtime/lanner_runtime.c` — runtime support source linked into hosted programs
- `examples/` — the Lanner example corpus (`hello.lan` is the smallest one)
- `install.sh` — the LLVM-aware installer for this package
- `SHA256SUMS` — checksums of every file in the package
- `LICENSE`, `VERSION`, `README.txt` — license, version, and platform notes

## Convenience commands

Install the latest release bootstrapper through pip:

```bash
python -m pip install --upgrade git+https://github.com/Monank2011/LannerLang.git#subdirectory=packaging/python
lanner-install
```

On Linux, build the latest source with `g++`:

```bash
curl -fsSL https://raw.githubusercontent.com/Monank2011/LannerLang/main/tools/install-from-source-g++.sh | bash
```

See [`docs/INSTALL.md`](../INSTALL.md) for the full installation guide.

New users can read the [**Lanner 4.0.0 Handbook**](../../Lanner_handbook.md) for a practical introduction to Lanner syntax, types, ownership, borrowing, memory safety, runtime APIs, and the V1 feature set.

The pip bootstrapper selects the actual latest release asset name correctly and supports an optional `GITHUB_TOKEN` environment variable for GitHub API rate-limit resilience. It forwards `-y`, `--no-llvm`, and `--no-modify-path` to the in-package installer.
