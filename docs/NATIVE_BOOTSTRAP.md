# Native-only bootstrap workflow

Lanner 4.0.0 now has an explicit bootstrap path that does not configure or invoke a C/C++ compiler. It starts from a trusted Lanner-native stage-0 seed, uses Lanner to emit LLVM for the next stages, and uses Clang only to assemble the generated LLVM IR into executables.

## One-command entry point

The combined native bootstrap kit includes `.bootstrap/lanner-native-core`. From its `LannerLang-4.0.0/` directory:

```sh
./bootstrap.sh
```

The command rebuilds stages 1, 2, and 3, requires byte-identical stage-2/stage-3 LLVM, verifies that the generated compiler has no detected C++ runtime linkage, tests the native toolchain driver, runs the 65-case native executable corpus using the generated stage-3 compiler, and packages a native distribution under `dist-native/`.

Clang/LLVM and the hosted C runtime remain external dependencies. The seed is included in the bootstrap kit so an initial build does not depend on compiling the C++ implementation.

## CMake integration without C++

A supported explicit native-only CMake mode is available:

```sh
cmake -S . -B build-native \
  -DLANNER_NATIVE_ONLY=ON \
  -DLANNER_NATIVE_SEED="$PWD/.bootstrap/lanner-native-core"
cmake --build build-native --target lanner_native_bootstrap
```

In this mode CMake is configured with `LANGUAGES NONE`; it does not enable a C or C++ compiler or create the production C++ executable target. CMake only orchestrates the shell bootstrap and Clang's assembly of generated LLVM.

The ordinary `cmake -S . -B build` production build has not been switched to native-only mode because the Lanner-native implementation does not yet have complete production feature parity. Switching the default target prematurely would disable existing language semantics and Web/Mobile/Game project-generation capabilities.

## What this proves and what it does not

This proves a recursive self-hosting fixed point for the implemented native subset from a native seed without invoking C++, CMake's C++ language, or the production C++ compiler during bootstrap. It does not prove that the entire compiler has become self-hosted. The authoritative full typechecker and ownership/borrow analysis, complete language/backend semantics, and all production driver and project-generation workflows still need to be ported and differentially tested before C++ can be deleted from the source tree.
