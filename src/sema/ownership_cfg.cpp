#include "ownership_cfg.hpp"

#include <deque>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace lanner::sema {
namespace {

using State = lanner::memory::OwnershipState;

using PlaceKey = OwnershipPlaceKey;
using PlaceStateMap = OwnershipPlaceStateMap;

bool isSameOrChildPath(const std::string& parent, const std::string& candidate) {
    if (parent.empty()) return true;
    return candidate == parent ||
        (candidate.size() > parent.size() &&
         candidate.compare(0, parent.size(), parent) == 0 &&
         candidate[parent.size()] == '.');
}

std::string parentPath(const std::string& path) {
    const auto dot = path.rfind('.');
    return dot == std::string::npos ? std::string{} : path.substr(0, dot);
}

// Returns the state explicitly governing a place, inheriting the nearest
// ancestor's state when no exact projection entry exists. This is deliberately
// separate from observedPlaceState(): a live parent can contain one moved child.
State stateAtPath(const PlaceStateMap& state, std::uint64_t bindingId,
                  const std::string& path) {
    std::string candidate = path;
    for (;;) {
        const auto it = state.find(PlaceKey{bindingId, candidate});
        if (it != state.end()) return it->second;
        if (candidate.empty()) break;
        candidate = parentPath(candidate);
    }
    return State::MaybeMoved;
}

bool hasNonLiveDescendant(const PlaceStateMap& state, std::uint64_t bindingId,
                          const std::string& path, State* observed = nullptr) {
    bool found = false;
    State merged = State::Live;
    for (const auto& [key, placeState] : state) {
        if (key.bindingId != bindingId || key.path == path ||
            !isSameOrChildPath(path, key.path) || placeState == State::Live) {
            continue;
        }
        if (!found) {
            merged = placeState;
            found = true;
        } else if (merged != placeState) {
            merged = State::MaybeMoved;
        }
        if (placeState == State::MaybeMoved) merged = State::MaybeMoved;
    }
    if (found && observed) *observed = merged;
    return found;
}

// A place is unavailable when an ancestor is unavailable, when the place's
// own state is not Live, or when it is an aggregate containing a moved child.
State observedPlaceState(const PlaceStateMap& state, std::uint64_t bindingId,
                         const std::string& path) {
    std::string candidate = path;
    for (;;) {
        const auto it = state.find(PlaceKey{bindingId, candidate});
        if (it == state.end()) {
            if (candidate.empty()) return State::MaybeMoved;
        } else if (it->second != State::Live) {
            return it->second;
        }
        if (candidate.empty()) break;
        candidate = parentPath(candidate);
    }
    State descendantState = State::Live;
    if (hasNonLiveDescendant(state, bindingId, path, &descendantState)) return descendantState;
    return State::Live;
}

State joinState(State left, State right) {
    if (left == right) return left;
    return State::MaybeMoved;
}

PlaceStateMap joinMaps(const PlaceStateMap& left, const PlaceStateMap& right) {
    std::set<PlaceKey> keys;
    for (const auto& [key, _] : left) keys.insert(key);
    for (const auto& [key, _] : right) keys.insert(key);

    PlaceStateMap joined;
    for (const auto& key : keys) {
        // Missing projection entries inherit from their parent. This is crucial
        // for `p.left` moved on one predecessor and untouched on the other: the
        // join is MaybeMoved, while the untouched sibling can remain Live.
        joined.emplace(key, joinState(stateAtPath(left, key.bindingId, key.path),
                                      stateAtPath(right, key.bindingId, key.path)));
    }
    return joined;
}

bool sameState(const PlaceStateMap& left, const PlaceStateMap& right) {
    return left == right;
}

bool isProjectionInitializeAllowed(const PlaceStateMap& state, const PlaceKey& key,
                                   State* observed) {
    if (key.path.empty()) return true; // whole-binding initialization repairs all places
    std::string ancestor = parentPath(key.path);
    for (;;) {
        const auto it = state.find(PlaceKey{key.bindingId, ancestor});
        if (it == state.end()) {
            if (ancestor.empty()) {
                *observed = State::MaybeMoved;
                return false;
            }
        } else if (it->second != State::Live) {
            *observed = it->second;
            return false;
        }
        if (ancestor.empty()) break;
        ancestor = parentPath(ancestor);
    }
    return true;
}

void erasePlaceAndDescendants(PlaceStateMap& state, std::uint64_t bindingId,
                              const std::string& path) {
    for (auto it = state.begin(); it != state.end();) {
        if (it->first.bindingId == bindingId && isSameOrChildPath(path, it->first.path)) {
            it = state.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace

State effectiveOwnershipPlaceState(const OwnershipPlaceStateMap& state,
                                   std::uint64_t bindingId,
                                   const std::string& path) {
    return stateAtPath(state, bindingId, path);
}

State observedOwnershipPlaceState(const OwnershipPlaceStateMap& state,
                                  std::uint64_t bindingId,
                                  const std::string& path) {
    return observedPlaceState(state, bindingId, path);
}

OwnershipPlaceStateMap joinOwnershipPlaceStates(const OwnershipPlaceStateMap& left,
                                                const OwnershipPlaceStateMap& right) {
    return joinMaps(left, right);
}

bool canInitializeOwnershipPlace(const OwnershipPlaceStateMap& state,
                                 std::uint64_t bindingId, const std::string& path,
                                 State* observed) {
    State ignored = State::Live;
    return isProjectionInitializeAllowed(state, PlaceKey{bindingId, path},
                                         observed ? observed : &ignored);
}

bool initializeOwnershipPlace(OwnershipPlaceStateMap& state, std::uint64_t bindingId,
                              const std::string& path, State* observed) {
    if (!canInitializeOwnershipPlace(state, bindingId, path, observed)) return false;
    erasePlaceAndDescendants(state, bindingId, path);
    state[PlaceKey{bindingId, path}] = State::Live;
    return true;
}

void moveOwnershipPlace(OwnershipPlaceStateMap& state, std::uint64_t bindingId,
                        const std::string& path) {
    erasePlaceAndDescendants(state, bindingId, path);
    state[PlaceKey{bindingId, path}] = State::Moved;
}

OwnershipCfgResult solveOwnershipCfg(const OwnershipCfgGraph& graph,
                                     const OwnershipStateMap& initialState) {
    OwnershipCfgResult result;
    if (graph.nodes.empty() || graph.entry >= graph.nodes.size()) {
        result.converged = false;
        return result;
    }

    const std::size_t count = graph.nodes.size();
    std::vector<std::vector<std::size_t>> predecessors(count);
    for (std::size_t from = 0; from < count; ++from) {
        for (const std::size_t to : graph.nodes[from].successors) {
            if (to >= count) {
                result.converged = false;
                return result;
            }
            predecessors[to].push_back(from);
        }
    }

    PlaceStateMap initialPlaces;
    for (const auto& [bindingId, state] : initialState) {
        initialPlaces.emplace(PlaceKey{bindingId, {}}, state);
    }

    const auto applyTransfer = [](PlaceStateMap& state, const OwnershipEvent& event) -> bool {
        if (event.bindingId == 0) return true;
        const PlaceKey key{event.bindingId, event.placePath};
        if (event.kind == OwnershipEventKind::Initialize) {
            erasePlaceAndDescendants(state, key.bindingId, key.path);
            state[key] = State::Live;
            return true;
        }
        if (event.kind == OwnershipEventKind::Move) {
            erasePlaceAndDescendants(state, key.bindingId, key.path);
            state[key] = State::Moved;
            return true;
        }
        if (event.kind == OwnershipEventKind::Read) return true;
        return false; // Trace-only events must be relocated by the CFG builder.
    };

    std::vector<std::optional<PlaceStateMap>> inStates(count);
    std::vector<std::optional<PlaceStateMap>> outStates(count);
    std::vector<bool> queued(count, false);
    std::deque<std::size_t> worklist;
    inStates[graph.entry] = std::move(initialPlaces);
    worklist.push_back(graph.entry);
    queued[graph.entry] = true;

    // First solve the finite dataflow lattice without emitting diagnostics. A CFG
    // join may initially have only one predecessor's output available; rejecting
    // during that transient state can mistake Moved for the final MaybeMoved and
    // report path-order-dependent diagnostics. Validate only after convergence.
    while (!worklist.empty()) {
        const std::size_t nodeId = worklist.front();
        worklist.pop_front();
        queued[nodeId] = false;
        if (!inStates[nodeId]) continue;
        ++result.nodeVisits;

        PlaceStateMap state = *inStates[nodeId];
        for (const OwnershipEvent& event : graph.nodes[nodeId].events) {
            if (!applyTransfer(state, event)) {
                result.converged = false;
                return result;
            }
        }

        const bool firstOut = !outStates[nodeId].has_value();
        const bool changedOut = firstOut || !sameState(*outStates[nodeId], state);
        if (!changedOut) continue;
        outStates[nodeId] = std::move(state);

        for (const std::size_t successor : graph.nodes[nodeId].successors) {
            std::optional<PlaceStateMap> joinedIn;
            for (const std::size_t pred : predecessors[successor]) {
                if (!outStates[pred]) continue;
                if (!joinedIn) joinedIn = *outStates[pred];
                else joinedIn = joinOwnershipPlaceStates(*joinedIn, *outStates[pred]);
            }
            if (!joinedIn) continue;
            if (!inStates[successor] || !sameState(*inStates[successor], *joinedIn)) {
                inStates[successor] = std::move(*joinedIn);
                if (!queued[successor]) {
                    worklist.push_back(successor);
                    queued[successor] = true;
                }
            }
        }
    }

    // Diagnostics are evaluated against final fixed-point inputs, not partial
    // predecessor information. This makes place joins deterministic and sound.
    for (std::size_t nodeId = 0; nodeId < count; ++nodeId) {
        if (!inStates[nodeId]) continue; // unreachable CFG node
        PlaceStateMap state = *inStates[nodeId];
        for (const OwnershipEvent& event : graph.nodes[nodeId].events) {
            if (event.bindingId == 0) continue;
            const PlaceKey key{event.bindingId, event.placePath};

            if (event.kind == OwnershipEventKind::Initialize) {
                State ancestorState = State::Live;
                if (!canInitializeOwnershipPlace(state, key.bindingId, key.path,
                                                 &ancestorState)) {
                    OwnershipCfgViolation violation;
                    violation.event = event;
                    violation.observed = ancestorState;
                    violation.missingState = false;
                    result.violation = std::move(violation);
                    return result;
                }
            } else if (event.kind == OwnershipEventKind::Read ||
                       event.kind == OwnershipEventKind::Move) {
                const State observed = observedOwnershipPlaceState(state, key.bindingId,
                                                                   key.path);
                if (observed != State::Live) {
                    OwnershipCfgViolation violation;
                    violation.event = event;
                    violation.observed = observed;
                    const PlaceKey root{event.bindingId, {}};
                    violation.missingState = state.find(root) == state.end();
                    result.violation = std::move(violation);
                    return result;
                }
            } else {
                result.converged = false;
                return result;
            }
            if (!applyTransfer(state, event)) {
                result.converged = false;
                return result;
            }
        }
    }

    result.converged = true;
    return result;
}

namespace {

using BorrowSet = std::vector<lanner::memory::BorrowRecord>;

std::uint64_t effectiveHolder(const lanner::memory::BorrowRecord& record) {
    return record.holderBindingId != 0 ? record.holderBindingId : record.borrowerTokenId;
}

bool sameBorrowIdentity(const lanner::memory::BorrowRecord& a,
                        const lanner::memory::BorrowRecord& b) {
    return a.mode == b.mode && a.origin.kind == b.origin.kind &&
           a.origin.binding == b.origin.binding && a.ownerBinding == b.ownerBinding &&
           a.place == b.place && a.ownerId == b.ownerId &&
           a.borrowerTokenId == b.borrowerTokenId;
}

bool sameBorrowToken(const lanner::memory::BorrowRecord& a,
                     const lanner::memory::BorrowRecord& b) {
    return sameBorrowIdentity(a, b) && effectiveHolder(a) == effectiveHolder(b);
}

bool borrowOrder(const lanner::memory::BorrowRecord& a,
                 const lanner::memory::BorrowRecord& b) {
    if (a.ownerId != b.ownerId) return a.ownerId < b.ownerId;
    if (a.borrowerTokenId != b.borrowerTokenId) return a.borrowerTokenId < b.borrowerTokenId;
    if (a.place != b.place) return a.place < b.place;
    if (a.mode != b.mode) return a.mode < b.mode;
    if (a.origin.kind != b.origin.kind) return a.origin.kind < b.origin.kind;
    if (a.origin.binding != b.origin.binding) return a.origin.binding < b.origin.binding;
    if (a.ownerBinding != b.ownerBinding) return a.ownerBinding < b.ownerBinding;
    return effectiveHolder(a) < effectiveHolder(b);
}

void addBorrowUnique(BorrowSet& into, const lanner::memory::BorrowRecord& record) {
    if (std::none_of(into.begin(), into.end(), [&](const auto& prior) {
            return sameBorrowToken(prior, record);
        })) {
        into.push_back(record);
        std::sort(into.begin(), into.end(), borrowOrder);
    }
}

BorrowSet joinBorrowSets(const BorrowSet& left, const BorrowSet& right) {
    BorrowSet joined = left;
    for (const auto& record : right) addBorrowUnique(joined, record);
    return joined;
}

bool sameBorrowSet(const BorrowSet& left, const BorrowSet& right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (!sameBorrowToken(left[i], right[i])) return false;
    }
    return true;
}

bool conflicts(const lanner::memory::BorrowRecord& active,
               lanner::memory::BorrowMode accessMode,
               const std::string& place) {
    if (!lanner::memory::placesOverlap(active.place, place)) return false;
    return accessMode == lanner::memory::BorrowMode::Exclusive ||
           active.mode == lanner::memory::BorrowMode::Exclusive;
}

bool eventConflictsWithBorrow(const BorrowCfgEvent& event,
                              const lanner::memory::BorrowRecord& active) {
    if (active.ownerId != event.ownerBindingId) return false;
    if (event.throughBorrowerTokenId != 0 &&
        active.borrowerTokenId == event.throughBorrowerTokenId) return false;
    if (event.kind == BorrowCfgEventKind::Begin) {
        if (!lanner::memory::placesOverlap(active.place, event.record.place)) return false;
        return event.record.mode == lanner::memory::BorrowMode::Exclusive ||
               active.mode == lanner::memory::BorrowMode::Exclusive;
    }
    if (event.kind == BorrowCfgEventKind::Move) {
        return lanner::memory::placesOverlap(active.place, event.place);
    }
    if (event.kind == BorrowCfgEventKind::SharedAccess) {
        return conflicts(active, lanner::memory::BorrowMode::Shared, event.place);
    }
    if (event.kind == BorrowCfgEventKind::Rebind) {
        return conflicts(active, lanner::memory::BorrowMode::Shared, event.place);
    }
    if (event.kind == BorrowCfgEventKind::ExclusiveAccess) {
        return conflicts(active, lanner::memory::BorrowMode::Exclusive, event.place);
    }
    return false;
}

bool applyBorrowEvent(BorrowSet& state, const BorrowCfgEvent& event) {
    switch (event.kind) {
        case BorrowCfgEventKind::Begin:
            addBorrowUnique(state, event.record);
            return true;
        case BorrowCfgEventKind::End:
            // End is scoped to the binding that currently holds the token. If
            // another path transferred it outward, an old scope's cleanup is
            // a no-op on that path rather than ending the transferred loan.
            state.erase(std::remove_if(state.begin(), state.end(), [&](const auto& active) {
                return sameBorrowToken(active, event.record);
            }), state.end());
            return true;
        case BorrowCfgEventKind::Transfer: {
            const std::uint64_t from = event.transferFromBindingId != 0
                ? event.transferFromBindingId : effectiveHolder(event.record);
            const std::uint64_t to = event.transferToBindingId;
            if (to == 0) return false;
            for (auto& active : state) {
                if (sameBorrowIdentity(active, event.record) && effectiveHolder(active) == from) {
                    active.holderBindingId = to;
                }
            }
            std::sort(state.begin(), state.end(), borrowOrder);
            return true;
        }
        case BorrowCfgEventKind::SharedAccess:
        case BorrowCfgEventKind::ExclusiveAccess:
        case BorrowCfgEventKind::Move:
        case BorrowCfgEventKind::Rebind:
            return true;
    }
    return false;
}

} // namespace

BorrowCfgResult solveBorrowCfg(const OwnershipCfgGraph& graph,
                               const std::vector<lanner::memory::BorrowRecord>& initialBorrows) {
    BorrowCfgResult result;
    if (graph.nodes.empty() || graph.entry >= graph.nodes.size()) {
        result.converged = false;
        return result;
    }

    const std::size_t count = graph.nodes.size();
    std::vector<std::vector<std::size_t>> predecessors(count);
    for (std::size_t from = 0; from < count; ++from) {
        for (const std::size_t to : graph.nodes[from].successors) {
            if (to >= count) {
                result.converged = false;
                return result;
            }
            predecessors[to].push_back(from);
        }
    }

    BorrowSet initial;
    for (const auto& record : initialBorrows) addBorrowUnique(initial, record);
    std::vector<std::optional<BorrowSet>> inStates(count);
    std::vector<std::optional<BorrowSet>> outStates(count);
    std::vector<bool> queued(count, false);
    std::deque<std::size_t> worklist;
    inStates[graph.entry] = std::move(initial);
    worklist.push_back(graph.entry);
    queued[graph.entry] = true;

    while (!worklist.empty()) {
        const std::size_t nodeId = worklist.front();
        worklist.pop_front();
        queued[nodeId] = false;
        if (!inStates[nodeId]) continue;
        ++result.nodeVisits;
        BorrowSet state = *inStates[nodeId];
        for (const auto& event : graph.nodes[nodeId].borrowEvents) {
            if (!applyBorrowEvent(state, event)) {
                result.converged = false;
                return result;
            }
        }
        if (outStates[nodeId] && sameBorrowSet(*outStates[nodeId], state)) continue;
        outStates[nodeId] = std::move(state);

        for (const std::size_t successor : graph.nodes[nodeId].successors) {
            std::optional<BorrowSet> merged;
            for (const std::size_t predecessor : predecessors[successor]) {
                if (!outStates[predecessor]) continue;
                if (!merged) merged = *outStates[predecessor];
                else merged = joinBorrowSets(*merged, *outStates[predecessor]);
            }
            if (!merged) continue;
            if (!inStates[successor] || !sameBorrowSet(*inStates[successor], *merged)) {
                inStates[successor] = std::move(*merged);
                if (!queued[successor]) {
                    worklist.push_back(successor);
                    queued[successor] = true;
                }
            }
        }
    }

    // The solver has reached a fixed point. A later conflict is a semantic
    // violation, not a convergence failure, so keep `converged` true on that
    // result just as callers do for ordinary ownership diagnostics.
    result.converged = true;

    // As with ownership, report only after the loop/branch worklist converges.
    // During the first visits a node may have seen only one predecessor.
    for (std::size_t nodeId = 0; nodeId < count; ++nodeId) {
        if (!inStates[nodeId]) continue;
        BorrowSet state = *inStates[nodeId];
        for (const auto& event : graph.nodes[nodeId].borrowEvents) {
            if (event.kind == BorrowCfgEventKind::Begin ||
                event.kind == BorrowCfgEventKind::SharedAccess ||
                event.kind == BorrowCfgEventKind::ExclusiveAccess ||
                event.kind == BorrowCfgEventKind::Rebind ||
                event.kind == BorrowCfgEventKind::Move) {
                const auto conflict = std::find_if(state.begin(), state.end(), [&](const auto& active) {
                    return eventConflictsWithBorrow(event, active);
                });
                if (conflict != state.end()) {
                    result.violation = BorrowCfgViolation{event, *conflict};
                    return result;
                }
            }
            if (!applyBorrowEvent(state, event)) {
                result.converged = false;
                return result;
            }
        }
    }

    result.converged = true;
    return result;
}

} // namespace lanner::sema
