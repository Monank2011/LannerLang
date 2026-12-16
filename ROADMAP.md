# Release plan

- **4.0.0 (this release): native Lanner compiler, uses Clang/LLVM.** The native compiler is the default driver. It emits
  LLVM IR and calls Clang for optimization, code generation and linking. The C++ reference compiler (oracle) is kept as the
  parity and verification reference.
- **5.0: the C++ oracle becomes the production compiler.** It is the most complete implementation today, so users get the
  full language there.
- **After 5.0: native production compiler, and Clang is dropped.** The native compiler (Lanner-written) becomes production,
  and LLVM is driven without a C compiler dependency. The exact order of "native production" and "drop Clang" is to be
  confirmed for the release after 5.0.

# **Lanner Roadmap**

Lanner 4.0.0 is the current implemented release. Systems/low-level, Web frontend, Backend/Cloud foundation, ML/AI core, Mobile targets, and Game Development core are implemented and regression-tested. The remaining items below are future language/ecosystem expansion rather than missing foundations for those domains.

## **Current compiler-safety milestone (Pass 40)**

Pass 40 hardens transfer-aware cleanup across conditional rebinds, early returns, nested `unsafe` scopes, `break`/`continue`, and repeated holder transfers. A new assignment-boundary outlives check rejects Views/references and nested borrow origins whose local backing storage is in a deeper lexical scope than their destination; in particular, a View of a consuming-`take` guard's extracted local payload cannot escape to an outer binding. Pass 39's stable token/current-holder model and Pass 38's cleanup trampolines remain in place. Dynamic index/slice and raw-pointer aliasing remain conservative. See `WHAT_IS_LEFT_CURRENT.txt` and `docs/OWNERSHIP_BORROW_TRANSFER_EDGES_PASS_40.md`. Field-level runtime drop flags/destruction, source partial moves, self-hosted borrow/origin parity, complete CTest/frontend parity, typed/recursive bootstrap and C++ removal remain open.

## **Language**

- **General user-defined generics**
- **Generic monomorphization and specialization**
- **General `match` / exhaustive pattern matching**
- **Destructuring patterns**
- **Modules and namespaces**
- **Package management**
- **Separate compilation**

## **Compile-time system**

- **Comptime functions**
- **Comptime loops and data generation**
- **Compile-time reflection**
- **Generated-code facilities**

## **Concurrency**

- **Channels**
- **Language-level async/await and task scheduling**
- **Expanded race-aware semantics**

## **Performance**

- **Deeper alias/range analysis**
- **Stronger bounds-check elimination**
- **Compiler-driven auto-vectorization**
- **Higher-level portable SIMD abstractions**
- **Profile-guided optimization**
- **Link-time optimization integration**
- **Incremental compilation**
- **Compilation caching**

## **Tooling**

- **Language server**
- **Debugger integration**
- **Formatter**
- **Linter**
- **Documentation generator**
- **Package manager tooling**
- **Expanded editor integrations**

## **Interoperability**

- **Higher-level safe FFI wrappers**
- **Additional ABI/calling-convention coverage**
- **Platform-specific library bindings**

## **Standard library**

Implemented hosted areas:

- **networking and readiness polling**
- **process management**
- **serialization primitives**
- **threading, atomics, and synchronization**

Still planned for later standard-library expansion:

- **collections**
- **hashing**
- **time/date**
- **database, TLS, and gRPC client libraries**

Future features should preserve Lanner's core principles:

> **safe by default, native performance, explicit costs, predictable ownership, and low cognitive overhead.**


## Web Frontend status

Complete for the browser-oriented wasm32 core: `lanner --web`, generated ES-module loader, JS FFI imports, exported Lanner functions, linear-memory services, DOM/event/timer/animation/microtask/Fetch primitives, browser-safe runtime boundaries, and regression tests.

Remaining browser-ecosystem work is intentionally separated from the core target: first-class WebGPU bindings, WASI/component-model support, and language-level `async`/`await` lowering.


## Backend / Cloud status

The hosted backend/runtime foundation is complete for Step 3: TCP/UDP sockets, Linux epoll-backed readiness polling with portable fallbacks, nonblocking I/O, synchronization, child processes, HTTP/1.1 GET/POST, JSON validation/serialization, and growable buffers are implemented and regression-tested. Higher-level TLS, database, gRPC, and cloud-provider packages remain ecosystem work rather than core runtime primitives.

## ML / AI completion

The 1.0 systems/web/backend tree now includes the native ML runtime. Remaining work belongs to optional ecosystem libraries and vendor bindings rather than missing core tensor/autodiff primitives.

## Mobile status

The 1.0 compiler supports native Android/iOS target triples, ARM64 object generation, generated Android NDK/CMake projects, generated Xcode/SwiftUI projects, and a native JNI/Objective-C bridge.


## DevOps / scripting status

The Step 7 core is complete: process arguments, environment variables, filesystem operations, path utilities, regex, shell execution/output, command lookup, and compiled script mode (`lanner --script file.lan -- ...`) are implemented and regression-tested.

Remaining DevOps ecosystem work is intentionally outside the core runtime: package management, richer archive/configuration formats, terminal UI libraries, service-manager/cloud-provider integrations, and shell-specific convenience packages.

## Bootstrap status

The native Lanner-written compiler has a recursive stage-1 -> stage-2 -> stage-3 fixed point for its supported bootstrap subset. The Lanner-written frontend reaches byte-identical lexer/parser/comptime/declaration parity and includes separately gated static-initializer typing plus a restricted function-body checker for scalar expressions, direct calls, returns, simple `if`/`while` blocks, integer range-loop bounds, loop-control placement, aggregate literals, field/index reads and writes, array/View collection iteration, bounded array/View/EditView slices, fixed-array literal/index/slice bounds, enum-qualified values, `View`/`EditView` write restrictions, and basic return-path/unreachable checks. The checker compiles through native stage 1 and stage 2 with byte-identical emitted LLVM. Its current 45-case body gate establishes only bounded accept/reject parity and deliberately skips unsupported bodies. Lanner is **not yet feature-complete with the production compiler**: full semantic and ownership/borrow analysis, complete driver/toolchain workflow, authoritative production code generation, runtime namespace lowering, and platform project generators still depend on C++. See `docs/BOOTSTRAP_AUDIT.md`, `docs/BOOTSTRAP_PROGRESS_2026-10.md`, and [`selfhost/frontend/README.md`](selfhost/frontend/README.md).


## Experimental AST-directed LLVM backend status (14 October 2026)

The isolated `LANNER_BACKEND=custom` backend now consumes the versioned `SemanticModule v4` handoff
and lowers scalar/control-flow programs, integer ranges, checked arithmetic, scalar statics and string
storage, plus a bounded aggregate slice: fixed-size local arrays and flat structs with scalar/string
fields. The aggregate path supports literals, field/index reads and writes, by-value internal function
arguments/returns, and field extraction from aggregate rvalues. Fixed-array indexing checks negative and
upper-bound cases before executing an `inbounds` GEP. Focused native tests execute at Clang `-O0` and
`-O3`: the scalar, CFG, range, checked-arithmetic, binding, global/string and aggregate fixtures return
63, 45, 59, 98, 28, 31 and 32 respectively. Nested/dynamic/managed aggregates, pointer/reference memory
lowering, aggregate statics, ownership cleanup, complete external target ABI behavior, diagnostics parity,
and driver/tooling migration remain open. The default compiler path is unchanged; see
The custom backend prototype was removed in 4.0.0; LLVM is the permanent backend. The
production C++ implementation remains in place until broad feature parity and reproducible end-to-end
native bootstrap are verified. LannerLang is not yet C++-free.
