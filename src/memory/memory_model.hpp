#pragma once

#include <cstdint>
#include <stdexcept>
#include <optional>
#include <string>
#include <vector>
#include <algorithm>

namespace lanner::memory {

enum class OwnershipState : std::uint8_t {
    Live,
    Moved,
    // Control-flow join: some reachable predecessors still own the value and
    // others have transferred it. Treat as unavailable until reinitialized.
    MaybeMoved,
};

enum class BorrowMode : std::uint8_t {
    Shared,
    Exclusive,
};

enum class StorageOriginKind : std::uint8_t {
    Unknown,
    Local,
    Parameter,
    Arena,
    Heap,
    Global,
};

struct StorageOrigin {
    StorageOriginKind kind = StorageOriginKind::Unknown;
    std::string binding;

    bool valid() const { return kind != StorageOriginKind::Unknown; }
    bool isShortLived() const {
        return kind == StorageOriginKind::Local || kind == StorageOriginKind::Arena;
    }
};

struct BorrowRecord {
    BorrowMode mode = BorrowMode::Shared;
    StorageOrigin origin;
    std::string ownerBinding;
    std::string place;
    std::uint64_t ownerId = 0;
    // Stable identity of the borrow token. This remains unchanged when a
    // reference/view value is moved between bindings.
    std::uint64_t borrowerTokenId = 0;
    // Current binding that owns this token. Unlike borrowerTokenId, this may
    // change on a move. CFG joins retain alternatives with different holders so
    // cleanup on one path cannot end a token transferred on another path.
    std::uint64_t holderBindingId = 0;
};

// Single authoritative semantic state for one binding. Ownership and access
// permissions are deliberately kept together so moves, borrows, and release
// cannot drift apart across separate boolean fields.
struct BindingState {
    OwnershipState ownership = OwnershipState::Live;
    // Borrow tokens held by this binding when it is itself a reference/view.
    // `borrow` is the common single-path case; `alternateBorrows` stores other
    // possible tokens after a control-flow join (for example, a View assigned
    // from left in one branch and right in the other).
    std::optional<BorrowRecord> borrow;
    std::vector<BorrowRecord> alternateBorrows;
    // Active borrows granted from this binding's storage. Multiple entries are
    // allowed when their places are disjoint or both are shared borrows.
    std::vector<BorrowRecord> activeBorrows;

    // MaybeMoved is intentionally treated as unavailable by current operations.
    bool isMoved() const { return ownership != OwnershipState::Live; }
    bool hasAnyBorrow() const { return !activeBorrows.empty(); }
    bool hasExclusiveBorrow() const {
        return std::any_of(activeBorrows.begin(), activeBorrows.end(), [](const BorrowRecord& r) {
            return r.mode == BorrowMode::Exclusive;
        });
    }
    void markMoved() { ownership = OwnershipState::Moved; }
    void markLive() { ownership = OwnershipState::Live; }
};

inline bool placesOverlap(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return true;
    if (a == b) return true;

    // Field and collection projections are part of the owner path. An index
    // and a slice of the same collection must overlap: the borrow checker does
    // not yet prove constant-index disjointness, so treating `items[]` and
    // `items[:]` as separate places would incorrectly allow mutation through
    // the owner while a View is live.
    const auto collectionBase = [](const std::string& place) {
        const auto bracket = place.find('[');
        return bracket == std::string::npos ? place : place.substr(0, bracket);
    };
    // Two literal indices into the same collection name different elements when the literals differ.
    // Dynamic indices (`[]`) and slices (`[:]`) remain conservative and overlap everything.
    const auto literalToken = [](const std::string& place) -> std::string {
        const auto open = place.find('[');
        if (open == std::string::npos || place.compare(open, 2, "[#") != 0) return {};
        const auto close = place.find(']', open);
        if (close == std::string::npos) return {};
        return place.substr(open, close - open + 1);
    };
    if (collectionBase(a) == collectionBase(b)) {
        const auto tokenA = literalToken(a);
        const auto tokenB = literalToken(b);
        if (!tokenA.empty() && !tokenB.empty() && tokenA != tokenB) return false;
    }
    if (a.find('[') != std::string::npos && b.find('[') != std::string::npos &&
        collectionBase(a) == collectionBase(b)) {
        return true;
    }

    const auto prefix = [](const std::string& parent, const std::string& child) {
        if (child.size() <= parent.size() || child.compare(0, parent.size(), parent) != 0) return false;
        const char separator = child[parent.size()];
        return separator == '.' || separator == '[';
    };
    return prefix(a, b) || prefix(b, a);
}

inline bool mayBeginBorrow(const BindingState& owner, BorrowMode mode, const std::string& place = {}) {
    if (owner.isMoved()) return false;
    for (const auto& existing : owner.activeBorrows) {
        if (!placesOverlap(existing.place, place)) continue;
        if (mode == BorrowMode::Exclusive || existing.mode == BorrowMode::Exclusive) return false;
    }
    return true;
}

inline bool mayMove(const BindingState& owner) {
    return !owner.isMoved() && !owner.hasAnyBorrow();
}

inline bool mayAccess(const BindingState& owner, BorrowMode mode, const std::string& place = {}) {
    if (owner.isMoved()) return false;
    for (const auto& existing : owner.activeBorrows) {
        if (!placesOverlap(existing.place, place)) continue;
        if (mode == BorrowMode::Exclusive || existing.mode == BorrowMode::Exclusive) return false;
    }
    return true;
}

inline void beginBorrow(BindingState& owner, BorrowRecord borrow) {
    if (!mayBeginBorrow(owner, borrow.mode, borrow.place)) {
        throw std::logic_error("invalid overlapping borrow");
    }
    owner.activeBorrows.push_back(std::move(borrow));
}

inline void endBorrow(BindingState& owner, const BorrowRecord& borrow) {
    const auto it = std::find_if(owner.activeBorrows.begin(), owner.activeBorrows.end(), [&](const BorrowRecord& existing) {
        return existing.mode == borrow.mode && existing.ownerId == borrow.ownerId &&
               existing.ownerBinding == borrow.ownerBinding && existing.place == borrow.place &&
               existing.borrowerTokenId == borrow.borrowerTokenId;
    });
    if (it != owner.activeBorrows.end()) owner.activeBorrows.erase(it);
}

inline const char* originName(StorageOriginKind kind) {
    switch (kind) {
        case StorageOriginKind::Unknown: return "unknown";
        case StorageOriginKind::Local: return "local";
        case StorageOriginKind::Parameter: return "parameter";
        case StorageOriginKind::Arena: return "arena";
        case StorageOriginKind::Heap: return "heap";
        case StorageOriginKind::Global: return "global";
    }
    return "unknown";
}

} // namespace lanner::memory
