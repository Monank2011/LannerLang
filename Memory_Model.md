# **Lanner 4.0.0 Memory Model**

Lanner's memory model is built around **ownership**, **exclusive access**, **non-owning views**, **storage origins**, and **regions**.

The central rule is simple:

> **Owning storage has one responsible owner, while temporary access is explicitly borrowed and never silently becomes ownership.**

---

## **1. Access forms**

```text
T            owned value
&T           shared read-only borrow
&mut T       exclusive mutable borrow
View[T]      shared read-only range
EditView[T]  exclusive mutable range
Arena        region owner
```

References and views are **non-owning**.

---

## **2. Ownership**

An owning value has one responsible owner at a time.

For non-copy values, ownership can move through:

- initialization
- assignment
- function arguments
- returns
- collection insertion
- aggregate construction

After a move, the old binding cannot continue to act as the owner.

This gives the core invariant:

```text
one responsible owner
        |
        | ownership transfers
        v
one responsible owner
        |
        v
one final destruction
```

---

## **3. Copy versus move**

**Copyable values** may be duplicated according to their type semantics.

**Owning/non-copy values** are transferred rather than silently duplicated.

The backend must preserve that distinction.

---

## **4. Use-after-move**

Once ownership moves:

```text
source --move--> destination
```

the source is no longer a valid owner.

This prevents accidental reuse and later double destruction.

At ownership joins, the checker tracks three states:

- `Live`: the binding owns a valid value on all joined incoming paths.
- `Moved`: ownership has transferred on all joined incoming paths.
- `MaybeMoved`: reachable incoming paths disagree, or the binding is absent/uninitialized on at least one path.

Reads and moves from `Moved` or `MaybeMoved` are rejected. An explicit whole-binding assignment can reinitialize a
`Moved`/`MaybeMoved` binding after its right-hand side is validated, restoring `Live`; this is also what makes safe
reinitialization before a repeated loop move possible.

Pass 31 adds a statement-level CFG for the production checker. It gives `if`/guard paths separate edges, keeps `return`
terminal, directs `break` to loop exits and `continue` to loop headers, and runs a worklist fixed-point solver over
binding-identity `Read`, `Move`, and `Initialize` events. The loop-header state is now derived from all reachable
backedges, not a name-anywhere heuristic. Consuming `take` effects and guard-binding initialization occur only on the
matching guard edge; `for` iterable/range ownership effects are evaluated in a preheader and loop variables are
reinitialized at body entry.

Pass 32 adds expression-level CFG edges for logical `&&` and `||`. Ownership read/move events are attached to the AST
expression that causes them, and the graph evaluates the left operand first, then either enters the RHS or skips it.
Literal left operands (`false && rhs`, `true || rhs`, and their always-evaluate counterparts) prune the unreachable
RHS edge. The typechecker still checks the RHS for type errors, but its ownership effects are discarded when a literal
left operand guarantees that it is not evaluated. For a non-constant left operand, RHS effects join with the
short-circuit path, so later reads/moves remain rejected when the owner may have been transferred. Tests cover nested
logical expressions and native execution under `-O0`/`-O3` AddressSanitizer/leak checks.

Pass 34 adds sparse per-place state for named field chains. Events can address a relative path such as `outer.inner.x`,
missing path entries inherit their nearest ancestor state, and joins preserve sibling independence. A parent aggregate
read is rejected when a descendant field is moved or MaybeMoved; reinitializing one field clears only that field's
subtree. The solver validates events after its fixed point is reached, avoiding diagnostics based on a transient
single-predecessor state. Ordinary field reads and named-field assignments emit these projection-aware events.

Pass 41 adds runtime drop flags for each owning named field in local/parameter structs, recursively through nested named struct fields. Whole-binding initialization/reinitialization activates all flags in that projection subtree, whole-binding moves deactivate the root and all field flags, and named-field assignment reactivates only its own path and tracked descendants. Recursive cleanup first checks/clears the root flag, then checks and clears each owning field flag before invoking that field's destructor logic. Arrays/elements and Optional/Result payload internals remain whole-field cleanup units. These runtime flags do not enable source-level partial moves: semantic ownership-state and self-hosted checker parity remain prerequisites. See `docs/OWNERSHIP_FIELD_DROP_FLAGS_PASS_41.md`.

Pass 40 extends transfer-aware borrow regressions across conditional rebinds, early returns, nested `unsafe` scopes,
`break`/`continue`, and repeated rebinds. Assignment boundaries reject a local storage origin deeper than the destination
scope, including direct/nested origins, so a View into a consuming-guard payload cannot escape that guard-local owner.
The check remains conservative and is not a complete region/points-to analysis. See
`docs/OWNERSHIP_BORROW_TRANSFER_EDGES_PASS_40.md`.

Pass 35 adds projection-aware storage-origin facts to `TypeNode`. Struct literal origins are attached beneath each field
path, and nested aggregate paths are rebased beneath their containing field. When the projection map is complete, reading
`outer.inner.view` selects only that subtree's origins, so unrelated sibling lifetimes do not contaminate the result.
Opaque/incomplete payload origins remain attached conservatively to their containing subtree. Named-field assignment
updates only its path when the destination map is complete. See `docs/OWNERSHIP_NESTED_ORIGIN_PROJECTION_PASS_35.md`.

This remains a bounded ownership/borrow analysis. Array/index/slice accesses collapse to the whole binding, and borrow
conflict/state analysis is not yet generally per-place. Source-level partial field moves remain rejected because runtime
drop flags and destruction still operate per binding rather than per field. Exceptional/trap exits and expression effects
beyond logical short-circuit are not fully modeled. Direct `&T`, `View[T]`, and `EditView[T]` payload extraction remains
unsupported. Full CTest, complete self-host semantic parity and typed/recursive bootstrap remain open.

---

## **5. Projection safety**

Field and index expressions do not silently extract owning subobjects merely because they appear in an expression.

The production analysis now tracks named field paths for diagnostics/state joins, and the LLVM backend has per-field runtime
flags for owning named struct fields. Source-level partial moves remain fail-closed until semantic ownership states, runtime
flags, and the restricted self-hosted checker agree on partial initialization and destruction. Index and slice projections
remain whole-binding conservative because their alias/disjointness relationships are not yet proven.

---

## **6. Shared borrowing**

`&T` provides **read-only, non-owning** access.

Multiple compatible shared borrows may coexist.

A shared borrow conflicts with an exclusive mutable access over overlapping storage.

---

## **7. Exclusive borrowing**

`&mut T` provides **exclusive, mutable, non-owning** access.

Example:

```lanner
inc(v: &mut i64) void:
    v = v + 1
```

While the exclusive borrow is live, conflicting owner access and conflicting borrows are rejected.

The borrow itself does not acquire ownership.

---

## **8. Borrow lifetime inference**

Lanner does not require explicit lifetime parameter syntax.

The compiler determines when a borrow is needed and can end it after its last relevant use.

Conceptually:

```text
borrow begins
    |
    v
uses of borrow
    |
    v
last use
    |
    v
borrow ends
```

This is particularly important for permitting mutation again as soon as a temporary access is finished.

Assignments also obey lexical origin constraints. A View/reference or aggregate that captures a borrow from local storage may not be assigned into a binding or named-field destination whose scope outlives that storage. This includes a View into an owned payload binding introduced by a consuming `take` guard: the source token ending at guard-scope exit does not make an escaped View safe. The current check uses local binding scope depth and origin names, so unresolved Local origins fail closed; this is a bounded outlives check, not a general region solver. See `docs/OWNERSHIP_BORROW_TRANSFER_EDGES_PASS_40.md`.

---

## **9. Views**

`View[T]` is a **read-only, non-owning range**.

`EditView[T]` is an **exclusive mutable, non-owning range**.

Conceptually both contain a range descriptor such as:

```text
pointer/reference information + length
```

Neither view becomes the owner of its backing storage.

---

## **10. Dynamic arrays and invalidation**

A dynamic array logically contains:

```text
data
length
capacity
allocation/region ownership information
```

A growth operation may need to relocate the backing storage.

Therefore Lanner prevents potentially relocating mutation while a conflicting reference or view remains live.

A valid optimization may avoid the actual relocation when capacity is sufficient, but **safety is determined semantically**, not by hoping an optimization happens to preserve an address.

---

## **11. Bounds safety**

Array and view indexing is checked unless the compiler proves the access safe.

Proof information can come from:

- **fixed array size**
- **known lengths**
- **loop ranges**
- **dominating conditions**
- **view lengths**
- **compile-time values**

Invalid runtime indexing traps deterministically.

---

## **12. Storage origins**

Lanner tracks the provenance of storage for lifetime/escape checking.

Relevant origins include storage associated with:

- local variables
- function parameters
- owned dynamic storage
- arena regions
- longer-lived/global storage

A temporary reference cannot be returned, stored, or otherwise escaped in a way that outlives the storage it refers to.

---

## **13. Escape analysis**

The fundamental rule is:

```text
destination lifetime
must not exceed
source lifetime
```

unless the compiler has established a valid longer-lived origin.

This applies to:

- `&T`
- `&mut T`
- `View[T]`
- `EditView[T]`
- arena-backed values

---

## **14. Arenas**

`Arena` provides **region-based ownership**.

Conceptually:

```text
Arena
 |
 +-- allocation A
 +-- allocation B
 +-- allocation C
 +-- ...
```

Arenas are useful when many objects share one lifetime boundary.

The implementation uses a native region allocator and maintains lanner addresses for existing allocations when the region grows by obtaining additional storage.

---

## **15. Arena escape safety**

A reference or view tied to an arena cannot escape the region in a way that would allow use after region destruction.

The same rule applies recursively to aggregate values containing arena-backed storage.

---

## **16. Destruction**

Lanner uses **deterministic, ownership-driven destruction** rather than a tracing collector for ordinary ownership.

Nested cleanup is tracked for supported owning structures including:

- dynamic arrays
- structs
- Optional payloads
- Result payloads
- nested aggregates

For each owning local or by-value owning parameter, code generation maintains a runtime drop flag. The flag is
initialized inactive before local initialization and activated after the value is stored. Ownership transfer clears
the source flag; replacement first runs guarded cleanup and then activates the destination. Scope exits, early returns,
`break`, `continue`, and branch-specific exits consult the runtime flag, clear it before recursive destruction, and
therefore do not rely on a single compile-time moved/cleaned bit to represent several runtime paths.

A moved-from owner is not destroyed as though it still owned the original resource. The flag is a backend mechanism,
not a user-visible reference count, and does not make unsupported aggregate layouts or borrowing patterns valid.

---

## **17. Optional and Result ownership**

An Optional or Result can contain an owning payload.

Construction, transfer, extraction, return, and destruction must all preserve the payload's ownership state.
The compiler cannot silently duplicate an owning payload merely because it is wrapped in another type.

Non-consuming patterns (`r is Ok(v)`, `r is Err(e)`, or `o is Some(v)`) borrow a non-copy payload and keep the enclosing owner active. They do not transfer ownership.

The explicit form `take value is Ok(payload) -> statement`, `take value is Err(payload) -> statement`, or `take optional is Some(payload) -> statement` consumes the payload only when its tag matches. The source must be a named local Optional/Result owner. In the matching branch, the backend extracts the active field, disables the source drop flag, and initializes the binding as the payload's new owner. In the non-matching branch, the source drop flag is unchanged. Thus the two runtime paths never both retain destruction responsibility for the same active payload.

A guard body that can fall through joins the post-match (moved) state with the unmatched (live) state. The resulting binding is `MaybeMoved` and must be reinitialized before another ownership-sensitive use. A body that returns only on the matching path does not poison the unmatched continuation, because that continuation exists only for the non-matching tag.

The first implementation is intentionally bounded: the source must be a local identifier, and direct `&T`, `View[T]`, and `EditView[T]` payload extraction is rejected pending stronger origin propagation. Nested origins are conservatively carried to the extracted payload. This does not implement general destructuring or a full control-flow-graph ownership solver.

---

## **18. Loop borrows**

`for` iteration may create temporary borrows of elements.

Those borrows obey the same conflict rules as ordinary references.

The compiler can end the loop-held access after its final use.

---

## **19. Alias rules**

The fundamental relationships are:

```text
shared + shared
    allowed when compatible

shared + exclusive
    rejected while overlapping

exclusive + exclusive
    rejected while overlapping
```

This information is useful for both **safety** and **optimization**.

---

## **20. No tracing GC requirement**

Ordinary Lanner ownership does not require tracing garbage collection.

Objects are released according to ownership and region lifetimes.

---

## **21. No hidden reference counting**

Lanner does not silently make every ordinary object reference-counted.

This avoids imposing reference-count bookkeeping and synchronization costs on code that does not request shared ownership semantics.

---

## **22. Backend contract**

LLVM lowering must preserve:

- **ownership transfers**
- **borrow exclusivity**
- **storage provenance**
- **destruction**
- **bounds checks**
- **region lifetime**

The backend is an implementation of the memory model, not an alternative memory model.

---

## **23. Safety invariants**

The implementation aims to preserve these invariants:

1. **No use-after-move.**
2. **No double destruction.**
3. **No dangling references/views.**
4. **No conflicting exclusive aliases.**
5. **No mutation through shared access.**
6. **No invalidating relocation while a conflicting borrow is live.**
7. **No invalid region escape.**
8. **Bounds-safe indexing.**
9. **One responsible owner at a time.**
10. **Deterministic destruction.**

---

## **24. Important qualification**

A memory-safe language design does not make a compiler mathematically infallible.

Lanner therefore relies on multiple layers of validation:

- semantic regression tests
- backend tests
- bootstrap tests
- sanitizer tests
- adversarial memory workloads
- generated-code validation
- ongoing fuzzing and review

The model is designed so that common memory errors are rejected by construction rather than left entirely to programmer discipline.


## **25. Per-edge borrow-state propagation**

The production checker records borrow starts, ends, reads, writes and moves as events on its AST-derived control-flow graph. A worklist propagates active borrow-token records to reachable successors, joins alternative records at branches, and iterates loop backedges until states stabilize. A release removes only the matching token, so two borrows of the same place do not accidentally share cleanup responsibility.

Conflict diagnostics are evaluated against the converged incoming states. This avoids accepting a conflict merely because a predecessor had not yet been visited, and avoids reporting a temporary conflict from an incomplete join. Return, break and continue use the control-flow edges already represented by the graph, with scope/iteration cleanup events attached to the corresponding nodes.

This is a bounded production-checker analysis, not a complete points-to or raw-pointer alias solver. Dynamic index/slice aliasing remains conservative, the self-hosted restricted checker does not yet have equivalent per-edge borrow analysis, and source-level partial moves remain disabled until runtime drop flags and destruction work per field. See `docs/OWNERSHIP_BORROW_CFG_PASS_37.md` for the implementation contract and verification boundaries.
