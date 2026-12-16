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

---

## **5. Projection safety**

Field and index expressions do not silently extract owning subobjects merely because they appear in an expression.

This avoids accidental partial moves from structures and collections.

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

A moved-from owner is not destroyed as though it still owned the original resource.

---

## **17. Optional and Result ownership**

An Optional or Result can contain an owning payload.

Construction, transfer, extraction, return, and destruction must all preserve the payload's ownership state.

The compiler cannot silently duplicate an owning payload merely because it is wrapped in another type.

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


## 25. Disjoint field projections and borrow-state joins

Borrow checking is place-aware for named structure fields. For example, `p.x` and `p.y` are different storage places and may be mutably borrowed at the same time when the projections are disjoint. A borrow of the whole `p` conflicts with both projections. Ancestor/descendant paths overlap; different named siblings may remain disjoint. Indexed and dynamically-sized regions remain conservative where element disjointness cannot be proven.

At structured `if` joins, both branches start from the same borrow snapshot. The checker restores that snapshot before analyzing the sibling branch, then unions borrow records from reachable fallthrough paths. A path-dependent View can therefore conservatively borrow either of the places assigned in its branches. An `if` without `else` joins the unchanged incoming state as its implicit alternative. Guard fallthrough and loops are also checked by the borrow CFG worklist, which propagates active token sets over reachable edges and backedges to a fixed point. Structured borrow snapshots remain an early-checking aid and are not treated as the final path-sensitive result.

Borrow tokens carry a stable borrower identity so release of one same-place shared borrow cannot accidentally remove another token. When a nested field holds an exclusive borrow, access to a disjoint sibling is checked using that sibling's place rather than rejected solely because the root binding contains some exclusive borrow. A direct whole-binding access or a root collection access still conflicts as appropriate.

Exclusive `&mut T` parameters are also lowered with LLVM `noalias`, preserving the semantic guarantee that overlapping mutable access cannot occur through safe Lanner references.


## 26. Control-flow termination and ownership joins

Short-circuit `&&` and `||` evaluate the left operand first. The right operand is conditional unless a literal Boolean left operand syntactically proves it always executes or is skipped. Ownership effects from a potentially skipped right operand join with the state from the skip path.

A direct `trap()` call is a terminal operation: the production LLVM backend emits `llvm.trap` followed by `unreachable`, and the ownership CFG must not propagate that path into a later statement. This is process termination, not exception unwinding; this rule does not promise destructor execution after a trap.

The ownership CFG tracks named-field moves and initialization state. Borrow checking uses a per-edge fixed-point worklist and tracks the holder of each active token across binding transfers. Source-level partial moves remain disabled until runtime destruction/drop flags can represent each field independently. Array/index ownership and borrow disjointness remain conservative, and this bounded analysis is not a general raw-pointer points-to solver.

## 27. Borrow-token transfer and holder-specific cleanup

A borrow has a stable token identity (`borrowerTokenId`) and a separate current holder binding (`holderBindingId`). Moving a non-Copy reference/view binding transfers the token; it does not end the loan or mint a second token. The borrow CFG records this with a `Transfer` event and updates the holder only on paths where the move executes.

An End is specific to both token identity and expected holder. Thus an inner-scope cleanup End can release a loan on a path where the inner binding still owns it, but is a no-op when the same loan has been transferred into an outer binding on that path. The destination's last-use or scope-exit End then releases it. At joins, the solver preserves alternatives where the same token may be held by different bindings, so cleanup on one predecessor cannot accidentally release the transferred token on another.

This is still a bounded static model. It does not establish arbitrary aliasing through raw pointers, nor does it enable partial moves. Per-field runtime drop flags and deterministic destruction remain prerequisites for allowing a field to be moved independently.

