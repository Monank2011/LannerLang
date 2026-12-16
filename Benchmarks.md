# **Historical Lanner 3.0.0 Benchmarks**

Lanner treats benchmarking as both a **performance measurement** and a **bug-finding instrument**.

The objective is not to declare a universal winner. The objective is to determine whether generated native code is competitive and whether severe workloads expose correctness or memory-management defects.

## **Methodology**

Where practical, the C++ comparison uses:

- **the same hardware**
- **the same LLVM/Clang toolchain**
- **the same optimization level**
- **equivalent workloads**
- **identical result validation**
- **repeated timing**
- **sanitizer instrumentation for memory tests**

Benchmark results are not counted when the workload is not mathematically equivalent or when an optimizer has removed the intended work from both programs.

---

## **Scalar compute campaign**

The scalar suite covered integer mixing, bitwise operations, branches, integer division/modulo, floating-point arithmetic, floating-point branching, function calls, conversions, signed arithmetic, and recursion.

The first campaign exposed real compiler defects in:

- **`f32` LLVM constant emission**
- **typed negative `f32` literals**
- **typed negative `i64` literals**

Those defects were repaired and converted into regression tests.

---

## **Basic memory campaign**

The basic-memory suite exercised:

- **scalar references**
- **exclusive mutable references**
- **fixed arrays**
- **dynamic arrays**
- **struct mutation**
- **nested aggregates**
- **ownership transfer**
- **`View[T]`**
- **`EditView[T]`**

It exposed two compiler issues:

- scalar **`&mut T` assignment** initially targeted the reference binding instead of its pointee;
- **`string.len()`** was missing from one backend surface.

Both were repaired and regression-tested.

---

## **Heavy memory campaign**

The heavy-memory suite exercised:

- **large dynamic allocations**
- **large reallocation/growth**
- **allocator churn**
- **nested ownership**
- **arena growth**
- **multiple large working sets**
- **large views**
- **EditView mutation**
- **repeated owner movement**
- **repeated large lifecycles**

The largest completed red-zone workload reached approximately **1.37 GiB peak RSS**.

---

## **Sanitizers**

Heavy workloads were exercised with:

- **AddressSanitizer**
- **UndefinedBehaviorSanitizer**
- **LeakSanitizer**

The completed Lanner and C++ stress workloads produced **no sanitizer findings** in that campaign.

That is evidence from the executed workloads, not a mathematical proof that no future compiler bug can exist.

---

## **Native performance controls**

The production LLVM path now includes several backend-level optimizations for hot systems code:

- dynamic-array header scalarization on `push`;
- direct scalar-field access for local dynamic-array indexing;
- conservative compile-time fixed-index range elimination;
- hot/cold branch weighting for bounds and allocation failure paths;
- allocator alias/size metadata;
- optional host CPU tuning with `--native`.

For highest host-local performance, build with:

```text
lanner file.lan -O3 --native
```

`--native` is intentionally opt-in because it trades portability for CPU-specific tuning.

## **Performance interpretation**

The benchmark history shows Lanner and optimized C++ in the same general native-performance class on the tested scalar and memory workloads.

Lanner also produced several cases where its ownership/view lowering and allocation patterns were faster than the equivalent C++ workload.

Other workloads favored C++.

The project therefore avoids claiming that Lanner is universally faster than C++.

The desired release property is:

```text
correctness
+
memory safety
+
native performance
+
reproducibility
```


## **3.0.0 measurements**

Single-machine, single-thread sandbox (1 vCPU, clang 18, `-O3`), wall-clock seconds, one run each after a warm-up run, so differences of a few percent are within noise.
The compute kernels (fib(40), a 100M sieve, 700x700 f64 matmul, 800M-iteration xorshift mix) were *already* at C parity before 3.0.0; the numbers below show 3.0.0 did not give that up and where it helps.

| Kernel | Lanner before | Lanner 3.0.0 | C (clang -O3) |
|---|---|---|---|
| fib(40) | 0.332 | 0.287 | 0.289 |
| sieve 100M | 1.406 | 1.326 | 1.353 |
| matmul 700 | 0.140 | 0.112 | 0.119 |
| xorshift mix 800M | 1.943 | 1.896 | 1.862 |
| `examples/perf_hot.lan` | ~0.08 | ~0.06 | ~0.07 |

Compile-side effect of outlining the array-growth path: the selfhost compiler (`selfhost/compiler.lan`) lowers to 80,889 LLVM IR lines instead of 88,098, and its `-O2` native build dropped from about 6.7 s to about 5.7 s.

An intermediate version passed the array header *address* to the growth helper and made matmul about 2x slower because the header escaped and stopped living in registers. The shipped helper takes data/len/cap by value; the `cli_v4_outlined_array_grow` test guards the IR shape.


---

## **Lanner 4.0.0 (hardened-v14) against C++, Rust and Zig**

Five kernels, each written in all four languages with the same algorithm and the same checksum.
The kernel sources and harness are distributed separately from this release. Every binary printed the same checksum in every run.

Method: median of five wall-clock runs, including process start. Lanner is built with clang 18.1.3 (`-superfast`,
and the default `-fast` profile). C++ is built with clang++ 18.1.3 (`-O3 -march=native`). Rust is built with
rustc 1.75.0 (`-C opt-level=3 -C target-cpu=native`). Zig is built with 0.17.1 (`ReleaseFast -mcpu=native -lc`).

| Kernel | C++ clang -O3 | Rust -O3 | Zig ReleaseFast | Lanner -superfast | Lanner default |
|---|---:|---:|---:|---:|---:|
| loop_sum | 0.273 s (1.00x) | 0.288 s (1.05x) | 0.272 s (1.00x) | 0.266 s (0.98x) | 0.277 s (1.02x) |
| fib | 0.120 s (1.00x) | 0.122 s (1.02x) | 0.120 s (1.00x) | 0.111 s (0.93x) | 0.118 s (0.98x) |
| sieve | 0.291 s (1.00x) | 0.322 s (1.10x) | 0.288 s (0.99x) | 0.287 s (0.98x) | 0.320 s (1.10x) |
| matmul | 0.022 s (1.00x) | 0.025 s (1.11x) | 0.028 s (1.26x) | 0.015 s (0.65x) | 0.020 s (0.92x) |
| push_sum | 1.039 s (1.00x) | 0.427 s (0.41x) | 0.484 s (0.47x) | 0.401 s (0.39x) | 0.439 s (0.42x) |

Ratios are relative to C++. Lower is faster.

What the numbers support:

- On `loop_sum`, `fib` and `sieve` all five builds are within a few percent of each other, which is inside run-to-run noise.
- On `matmul`, Lanner ran 0.65 times the C++ time under `-superfast`. The runs are only 15 to 28 ms, so treat this as a signal to investigate, not a settled ranking.
- On `push_sum`, Lanner, Rust and Zig were 2.1 to 2.6 times faster than C++. Its growth pattern is the same in all four, so this needs a closer look at what `std::vector` does here. It is not yet explained.

What they do not support:

- A general claim that Lanner is faster than C++, Rust or Zig. These are five kernels with no I/O, threads, strings or SIMD-specific code.
- A safety-cost comparison. Lanner and Rust keep bounds checks on indexing, while C++ `operator[]` and Zig `ReleaseFast` do not, so the two indexing-heavy kernels are not like-for-like on that axis.
