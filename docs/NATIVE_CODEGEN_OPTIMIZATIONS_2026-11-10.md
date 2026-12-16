# Native LLVM Code-Generation Optimizations (10 November 2026)

This patch ports a first set of low-risk code-generation improvements from the C++ Oracle into the Lanner-written Native compiler. Oracle source and behavior are unchanged.

## Changes applied

### 1. Whole-program internal linkage

The Native emitter now gives non-`main` Lanner function definitions `internal` linkage. The Native executable path emits one complete program with a `main` entry point, so these functions are not public object-library exports. Keeping them internal gives LLVM stronger whole-module visibility for inlining, dead-code elimination, and related interprocedural optimizations. `main` remains externally visible.

### 2. Reference parameter attributes

The Native emitter adds `nonnull` to supported reference parameters (`&T` / `&mut T` forms represented by the Native reference type codes). It does not apply the attribute to ordinary raw pointers or views.

### 3. `nounwind` on generated functions

Generated Native function definitions now carry `nounwind`, matching the existing Oracle code-generation contract. This is valid only while Lanner's function/FFI contract continues to forbid language-level exception unwinding across these functions.

### 4. Proven range-loop overflow flags

The Native range-loop increment now uses `nsw` for signed indices and `nuw` for unsigned indices. The emitted control flow checks the range bound before incrementing; inclusive ranges also exit at the endpoint before the increment. These flags are therefore attached only to the increment operation whose loop condition establishes that it cannot wrap.

### 5. Branch probability hints

The Native emitter uses `llvm.expect.i1` to communicate likely outcomes for:

- successful view bounds checks;
- the common dynamic-array `push` path where existing capacity is sufficient.

These hints express expected behavior, not correctness conditions. The original checks and trap branches remain present.

### 6. Scalarized dynamic-array header access

Dynamic-array `push` no longer loads the entire `%LannerDynArray` aggregate, extracts its fields, rebuilds the aggregate with `insertvalue`, and stores it back. It accesses the data, length, capacity, and arena fields individually and stores only the modified fields. This mirrors the scalar-field strategy already used by the Oracle and avoids unnecessary aggregate materialization at each push site.

### 7. Shared cold dynamic-array growth helper

The capacity-exhausted path now calls one shared `cold noinline nounwind` helper, `@__lanner_native_array_grow`, rather than emitting the full growth, allocation, and copy sequence at every `push` site. The common capacity-sufficient path remains in the caller and does not call the helper.

The helper preserves Native's existing behavior: zero-capacity arrays start at capacity 1, capacity doubles when possible, the requested new length is used when doubling is insufficient, byte-size overflow traps, arena-backed growth copies existing elements with a checked byte count, and heap-backed growth uses `realloc` with a null check. The Oracle helper was not copied verbatim because its initial-capacity policy differs.

## Deliberately deferred

- **`noalias` on mutable references:** Not emitted in this patch. The Native signature metadata does not yet provide enough independently verified alias/ownership evidence to attach this promise safely to every mutable reference parameter.
- **CPU-specific target flags:** The Native driver still needs an explicit, tested target/CPU/features configuration path before performance comparisons can be considered equivalent to a tuned Oracle build.
- **More advanced loop vectorization and cache optimizations:** Deferred until the basic IR improvements are benchmarked and the emitted IR/assembly has been inspected.

## Validation performed

- The bundled Native seed compiled the modified `selfhost/compiler.lan` into a stage-1 Native compiler core.
- Stage 1 emitted stage-2 LLVM; that module compiled with Clang `-O0` into a stage-2 core.
- `tools/verify_native_selfhost.sh` passed on both stage-1 and stage-2 cores: **81 Native selfhost fixtures passed, 0 failed**, plus the `modules_main` module-loader fixture on each.
- Targeted generated LLVM for Fibonacci, range-loop, dynamic-array push, reference-parameter, arena, and owner-push fixtures compiled and linked with Clang `-O3`; runtime exit codes matched the fixture expectations.
- Generated IR was inspected to confirm internal linkage for non-entry functions, external visibility for `main`, reference `nonnull`, `nounwind`, range increment flags, `llvm.expect.i1` hints, scalarized dynamic-array header fields, and the shared cold growth helper.
- For the two-push `float_push` fixture, emitted LLVM fell from 611 lines / 25,039 bytes before helper extraction to 574 lines / 23,037 bytes after extraction. This is an IR-size observation, **not** a measured runtime speedup.

A complete stage-1/2/3 bootstrap fixed-point was **not** verified in this environment: stage 2 was emitted, compiled at `-O0`, and passed the fixture suite, but stage-3 fixed-point generation was not completed. The four external performance benchmarks were not included in this source archive, so no runtime speedup percentages are claimed. Re-run the same five-run benchmark protocol with identical Clang/LLVM versions, optimization level, CPU target, and runtime conditions before judging the performance effect.
