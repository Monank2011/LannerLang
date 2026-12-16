# **Installing Lanner**

Lanner was created and is developed by **Monank Gohil**, who began developing it at age **15**.

## Latest release via pip

```bash
python -m pip install --upgrade git+https://github.com/Monank2011/LannerLang.git#subdirectory=packaging/python
lanner-install
```

The `lanner-install` command downloads the latest Linux or Windows x86_64 compiler release, unpacks it, and runs its in-package installer, which installs the complete native toolchain and the pinned LLVM/Clang 23.1.2 toolchain side by side. It does not replace a system LLVM installation. If GitHub's unauthenticated API limit is exhausted on a shared IP, retry with an optional GitHub token:

```bash
GITHUB_TOKEN=your_token_here lanner-install
```

The bootstrapper forwards `-y` (answer yes to the LLVM download), `--no-llvm` (require a system Clang 15+ instead), and `--no-modify-path` to the in-package installer, for example:

```bash
lanner-install --no-llvm
```

## Latest release from the package directly

Download `lanner-<version>-linux-x86_64.tar.gz` from the release, then:

```bash
tar -xzf lanner-4.0.0-linux-x86_64.tar.gz
cd lanner-4.0.0-linux-x86_64
./install.sh
```

See [`docs/release/README.md`](release/README.md) for all installer options and the exact package layout.

## Latest source via g++

On Linux, this command clones the latest repository source, configures CMake to use `g++`, builds `lanner`, and installs it under `~/.local/lanner/source/bin`:

```bash
curl -fsSL https://raw.githubusercontent.com/Monank2011/LannerLang/main/tools/install-from-source-g++.sh | bash
```

For a reviewable local copy instead of piping a script:

```bash
curl -fsSLO https://raw.githubusercontent.com/Monank2011/LannerLang/main/tools/install-from-source-g++.sh
bash install-from-source-g++.sh
```

To build from an already-cloned or extracted source tree instead of cloning (for example to test your own changes), set `LANNER_SOURCE_DIR`:

```bash
LANNER_SOURCE_DIR=/path/to/LannerLang bash tools/install-from-source-g++.sh
```

Requirements for the source path: `git` (only when cloning), `g++` with C++17 support, and CMake 3.16 or newer. The source build installs the compiler binary as `lanner-bin`, a `lanner` wrapper that points the compiler at the hosted runtime under `share/lanner/runtime/` and at a system Clang 15+ when one is installed, the runtime sources, and the examples. A `lanner-uninstall` command is installed next to it.

The source-build command builds the compiler itself; LLVM 23.1.2 is installed separately by the release installer when native Lanner programs are compiled. The compiler only needs Clang for object, assembly, and executable modes — `--check` and `--emit-llvm` work without one.
