# Native optimization profiles

The Lanner-written Native toolchain uses four named optimization profiles instead of exposing LLVM's `-O0` through `-O3` interface as its primary user-facing control. These profiles are implemented by `tools/lanner-native-driver.sh`; the self-hosted compiler core itself emits LLVM IR and does not run LLVM's optimization pipeline when invoked directly.

## Profiles and target tuning

| Flag | LLVM level | Target tuning | Intended use |
|---|---:|---|---|
| `-raw` | `-O0` | Portable target baseline unless `-native` is added | Debugging generated code, inspecting pre-LLVM-optimization lowering, fastest compile turnaround |
| `-balance` | `-O1` | Portable target baseline unless `-native` is added | Conservative optimization for broad compatibility and modest compile time |
| `-fast` | `-O2` | Portable target baseline unless `-native` is added | Strong general-purpose optimization; default profile |
| `-superfast` | `-O3` | Automatically enables host CPU tuning | Maximum host-focused optimization for deployment on the same CPU family/generation |

`-native` is an independent target-tuning modifier, not a fifth optimization level. It can be combined with `-raw`, `-balance`, or `-fast` to retain that profile's LLVM optimization level while specializing machine-code generation for the CPU compiling the program. With no explicit profile, `-native` uses the default `-fast` profile. `-superfast` is the convenience combination of `-O3` and `-native`; adding `-native` to `-superfast` is harmless but redundant.

Examples:

```sh
# Portable baseline builds
tools/lanner-native-driver.sh app.lan -raw -o app-raw
tools/lanner-native-driver.sh app.lan -balance -o app-balanced
tools/lanner-native-driver.sh app.lan -fast -o app-fast

# Host-tuned builds at different optimization levels
tools/lanner-native-driver.sh app.lan -native -o app-fast-native
tools/lanner-native-driver.sh app.lan -balance -native -o app-balanced-native
tools/lanner-native-driver.sh app.lan -raw -native -o app-raw-native

# Maximum convenience profile: -O3 plus host CPU tuning
tools/lanner-native-driver.sh app.lan -superfast -o app-superfast

# Optimized LLVM IR path (host flags are passed to Clang; see the note below).
tools/lanner-native-driver.sh app.lan --emit-llvm -fast -native -o app-fast-native.ll
```

`-raw` disables LLVM optimization passes; mandatory semantic lowering, code generation, and proof-derived IR attributes still run. It is not a switch that bypasses the compiler's correctness-preserving lowering steps.

## Portability and device compatibility

`-balance` and `-fast` do not add host-specific CPU instructions by themselves. They keep the baseline instruction set selected by the target triple. Their optimization levels affect the code transformations LLVM performs; they do not, by themselves, require a recent CPU. For cross-compilation, use `--target` and `-fast` (or `-balance`) and choose a target triple whose baseline matches the oldest device that must run the program.

`-native` specializes for the machine doing the compilation. On x86 it enables `-march=native`; on AArch64 it requests `-mcpu=native`. This lets Clang/LLVM use the CPU features detected on the build host, but the resulting object or executable may not run on older or different CPUs. Host tuning is rejected whenever `--target` or `--sysroot` is supplied, because the host's CPU features must not leak into a cross-target build. The first supported host-tuning families are x86 and AArch64; other host architectures fail closed rather than silently pretending to use native tuning.

For final executable builds (`build`, `--run`, or `--script`), `-superfast` also enables ThinLTO when LLVM `ld.lld` is available and no incompatible custom linker is selected. If LLD is unavailable, CPU tuning and `-O3` remain enabled and the driver prints a note. `-native` by itself does not enable ThinLTO or change the selected optimization level. Object and assembly modes produce ordinary machine-code outputs and do not turn them into LTO bitcode.

`--emit-llvm` runs the selected LLVM optimization level through Clang for every profile except `-raw`, which preserves the raw LLVM emitted by the Native core. In optimized IR mode, host-tuning flags are passed to Clang, but the emitted textual LLVM is not guaranteed to serialize the host CPU selection as function target attributes. In `--emit-llvm -raw` mode the core IR is copied unchanged, so `-native` cannot affect that textual output. For dependable host-specific machine code, use `-native` with `--emit-object`, `--emit-asm`, or an executable build on the target host. Do not treat IR produced with host tuning as a portable baseline artifact. `--check` and source-dump modes are semantic/tooling operations; optimization profiles do not alter their results.

## Important distinction

Optimization level and instruction-set compatibility are separate controls. A program compiled with `-O3` can still run on an older CPU when compiled for that CPU's baseline. Conversely, a program compiled with `-O1` can still require a new CPU if it is built with a target or feature set that requires new instructions. Lanner makes this distinction explicit: `-native` controls host CPU specialization independently, and `-superfast` enables it automatically alongside `-O3`.
