#pragma once

#include "../memory/memory_model.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace lanner::sema {

enum class OwnershipEventKind : std::uint8_t {
    Read,
    Move,
    Initialize,
    // Trace-only kinds. The AST-to-CFG builder moves these onto the edge where
    // the binding actually comes into scope or where a consuming tag matches.
    ConditionalMove,
    ConditionalInitialize,
    LoopInitialize
};

struct OwnershipEvent {
    OwnershipEventKind kind = OwnershipEventKind::Read;
    std::uint64_t bindingId = 0;
    std::string bindingName;
    int line = 0;
    // Opaque AST expression identity used by the typechecker to split
    // short-circuit RHS effects onto the edge where they are actually evaluated.
    const void* sourceExpression = nullptr;
    // A dot-separated named-field projection relative to bindingId. Empty
    // denotes the whole binding. Index/slice projections deliberately map to
    // the whole binding until alias/disjointness analysis exists.
    std::string placePath;
};

using OwnershipStateMap = std::map<std::uint64_t, lanner::memory::OwnershipState>;

// Immediate semantic checking and the fixed-point CFG solver share this exact
// place key. An empty path denotes the binding itself; dot-separated paths
// denote named fields. Indexed/sliced projections remain whole-binding facts.
struct OwnershipPlaceKey {
    std::uint64_t bindingId = 0;
    std::string path;

    bool operator<(const OwnershipPlaceKey& other) const {
        if (bindingId != other.bindingId) return bindingId < other.bindingId;
        return path < other.path;
    }

    bool operator==(const OwnershipPlaceKey& other) const {
        return bindingId == other.bindingId && path == other.path;
    }
};

using OwnershipPlaceStateMap =
    std::map<OwnershipPlaceKey, lanner::memory::OwnershipState>;

// Shared place-state operations used by both the structured checker and CFG
// solver. effectiveOwnershipPlaceState checks the place and its ancestors;
// observedOwnershipPlaceState additionally rejects an aggregate with a moved
// descendant. Joins are conservative when predecessors disagree.
lanner::memory::OwnershipState effectiveOwnershipPlaceState(
    const OwnershipPlaceStateMap& state, std::uint64_t bindingId,
    const std::string& path);
lanner::memory::OwnershipState observedOwnershipPlaceState(
    const OwnershipPlaceStateMap& state, std::uint64_t bindingId,
    const std::string& path);
OwnershipPlaceStateMap joinOwnershipPlaceStates(
    const OwnershipPlaceStateMap& left, const OwnershipPlaceStateMap& right);
bool canInitializeOwnershipPlace(const OwnershipPlaceStateMap& state,
                                 std::uint64_t bindingId, const std::string& path,
                                 lanner::memory::OwnershipState* observed = nullptr);
bool initializeOwnershipPlace(OwnershipPlaceStateMap& state,
                              std::uint64_t bindingId, const std::string& path,
                              lanner::memory::OwnershipState* observed = nullptr);
void moveOwnershipPlace(OwnershipPlaceStateMap& state, std::uint64_t bindingId,
                        const std::string& path);

enum class BorrowCfgEventKind : std::uint8_t {
    Begin,
    End,
    SharedAccess,
    ExclusiveAccess,
    Move,
    // Move a live borrow token between value bindings without ending the
    // underlying loan. End events remain holder-specific after this transfer.
    Transfer,
    // A whole-value rebind of an owner (`name = value`). The storage does not move, so shared
    // borrows may stay live and observe the new value; only an exclusive borrow conflicts.
    Rebind
};

enum class BorrowEndReason : std::uint8_t {
    Ordinary,
    LastUse,
    ScopeExit,
    Rebind
};

struct BorrowCfgEvent {
    BorrowCfgEventKind kind = BorrowCfgEventKind::SharedAccess;
    lanner::memory::BorrowRecord record;
    std::uint64_t ownerBindingId = 0;
    std::string ownerName;
    std::string place;
    std::uint64_t throughBorrowerTokenId = 0;
    std::uint64_t transferFromBindingId = 0;
    std::uint64_t transferToBindingId = 0;
    int line = 0;
    // Expression identity lets the CFG builder place access events on the
    // expression edge where they occur instead of flattening short-circuit RHSs.
    const void* sourceExpression = nullptr;
    // `take` and ordinary tagged guards enter only on a matched edge.
    bool conditionalOnMatch = false;
    // The borrow created for a collection loop's element binding begins on each
    // iteration edge, not once in the loop preheader.
    bool loopIterationBegin = false;
    BorrowEndReason endReason = BorrowEndReason::Ordinary;
};

struct OwnershipCfgNode {
    std::vector<OwnershipEvent> events;
    std::vector<std::size_t> successors;
    int line = 0;
    std::vector<BorrowCfgEvent> borrowEvents;
};

struct OwnershipCfgGraph {
    std::vector<OwnershipCfgNode> nodes;
    std::size_t entry = 0;
};

struct OwnershipCfgViolation {
    OwnershipEvent event;
    lanner::memory::OwnershipState observed = lanner::memory::OwnershipState::MaybeMoved;
    bool missingState = false;
};

struct OwnershipCfgResult {
    bool converged = false;
    std::size_t nodeVisits = 0;
    std::optional<OwnershipCfgViolation> violation;
};

struct BorrowCfgViolation {
    BorrowCfgEvent event;
    lanner::memory::BorrowRecord conflictingBorrow;
};

struct BorrowCfgResult {
    bool converged = false;
    std::size_t nodeVisits = 0;
    std::optional<BorrowCfgViolation> violation;
};

// Runs forward ownership dataflow on an explicit CFG. The seed map is keyed by
// stable binding ID; events may address the whole binding or a named field path.
// Absent projection entries inherit the nearest ancestor state, and joins compare
// effective per-place states so a field absent on one path is not mistaken for
// an uninitialized binding. Whole-binding Initialize clears all projection state;
// projected Initialize clears only that field and its descendants.
OwnershipCfgResult solveOwnershipCfg(const OwnershipCfgGraph& graph,
                                     const OwnershipStateMap& initialState);

// Propagates active borrow tokens over the same explicit CFG as ownership.
// Joins retain every token active on any reachable predecessor. A later End
// removes only the exact token/place identity, so one branch cannot release a
// sibling borrow. The worklist iterates loops to a fixed point before checking
// conflicts against final reachable states.
BorrowCfgResult solveBorrowCfg(
    const OwnershipCfgGraph& graph,
    const std::vector<lanner::memory::BorrowRecord>& initialBorrows = {});

} // namespace lanner::sema
