#include "typechecker.hpp"
#include "../comptime/comptime_eval.hpp"
#include <algorithm>
#include <functional>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <functional>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <tuple>

const std::set<std::string> TypeChecker::primitiveTypes = {
    "void", "bool", "string",
    "i8", "i16", "i32", "i64", "i128", "isize",
    "u8", "u16", "u32", "u64", "u128", "usize",
    "f32", "f64", "Arena", "View", "EditView", "Atomic", "Thread", "Socket", "Poller", "Mutex", "RwLock", "Condvar", "Semaphore", "Process", "Buffer", "Tensor", "GradTape", "GameWindow", "GameRenderer", "GameTexture", "GameAudio", "Regex", "v128", "v256", "v512", "i8x16", "i16x8", "i32x4", "i8x32", "i16x16", "i32x8", "i8x64", "i16x32", "i32x16"
};

namespace {

// Shared projection helpers are defined alongside borrow-origin analysis below.
std::string borrowRoot(const Expr* expr);
std::string borrowPlace(const Expr* expr);
std::optional<std::string> namedOwnershipPath(const Symbol* symbol, const Expr* expr);

bool isIntName(const std::string& n) {
    if (n == "isize" || n == "usize") return true;
    return n.size() > 1 && (n[0] == 'i' || n[0] == 'u') &&
           std::all_of(n.begin() + 1, n.end(), [](char c) {
               return std::isdigit(static_cast<unsigned char>(c)) != 0;
           });
}

bool isFloatName(const std::string& n) { return n == "f32" || n == "f64"; }

void rememberOrigin(std::vector<lanner::memory::StorageOrigin>& origins,
                    const lanner::memory::StorageOrigin& origin) {
    if (!origin.valid()) return;
    for (const auto& existing : origins) {
        if (existing.kind == origin.kind && existing.binding == origin.binding) return;
    }
    origins.push_back(origin);
}

bool capturesBackingLifetime(const TypeNode* type) {
    if (!type) return false;
    // Local/parameter origins on ordinary owning values identify the current
    // owner binding, not storage that is being borrowed by another value. They
    // must not make an otherwise movable struct or scalar non-returnable.
    if ((type->isReference || type->name == "View" || type->name == "EditView") && type->origin.valid()) return true;
    if (type->isArray && type->origin.kind == lanner::memory::StorageOriginKind::Arena) return true;
    return false;
}

bool projectionIsSameOrChild(const std::string& parent, const std::string& candidate) {
    return parent.empty() || candidate == parent ||
        (candidate.size() > parent.size() && candidate.compare(0, parent.size(), parent) == 0 &&
         candidate[parent.size()] == '.');
}

bool projectionIsChild(const std::string& parent, const std::string& candidate) {
    return candidate.size() > parent.size() && candidate.compare(0, parent.size(), parent) == 0 &&
           candidate[parent.size()] == '.';
}

std::string prefixedProjection(const std::string& prefix, const std::string& child) {
    if (prefix.empty()) return child;
    if (child.empty()) return prefix;
    return prefix + "." + child;
}

void rememberOriginProjection(TypeNode* destination, const std::string& place,
                              const lanner::memory::StorageOrigin& origin, bool direct,
                              bool exclusive = false) {
    if (!destination || !origin.valid()) return;
    for (auto& existing : destination->nestedOriginProjections) {
        if (existing.place == place && existing.origin.kind == origin.kind &&
            existing.origin.binding == origin.binding) {
            existing.direct = existing.direct || direct;
            existing.exclusive = existing.exclusive || exclusive;
            return;
        }
    }
    destination->nestedOriginProjections.push_back(NestedOriginProjection{place, origin, direct, exclusive});
}

void refreshFlatNestedOrigins(TypeNode* destination) {
    if (!destination || !destination->nestedOriginsProjectionComplete) return;
    destination->nestedOrigins.clear();
    for (const auto& projection : destination->nestedOriginProjections) {
        rememberOrigin(destination->nestedOrigins, projection.origin);
    }
}

void appendOpaqueOriginsAt(TypeNode* destination, const std::string& place, const TypeNode* source) {
    if (!destination || !source) return;
    for (const auto& origin : source->nestedOrigins) {
        rememberOriginProjection(destination, place, origin, false);
    }
    // If the source has an incomplete projection map, its paths cannot prove
    // which child contains a borrow. Collapse those facts to this subtree root.
    if (!source->nestedOriginsProjectionComplete) {
        for (const auto& projection : source->nestedOriginProjections) {
            rememberOriginProjection(destination, place, projection.origin, false, projection.exclusive);
        }
    }
    // Generic payloads (e.g. Result/Optional) can contain views/references even
    // when the wrapper has no named-field projection map. Conservatively attach
    // all such origins to the wrapper's field path rather than losing them.
    std::function<void(const TypeNode*)> collectPayload = [&](const TypeNode* payload) {
        if (!payload) return;
        if (capturesBackingLifetime(payload)) {
            rememberOriginProjection(destination, place, payload->origin, false,
                                     payload->name == "EditView" || payload->isMutable);
        }
        for (const auto& origin : payload->nestedOrigins) {
            rememberOriginProjection(destination, place, origin, false);
        }
        for (const auto& projection : payload->nestedOriginProjections) {
            rememberOriginProjection(destination, place, projection.origin, false);
        }
        for (const auto& generic : payload->generics) collectPayload(generic.get());
    };
    for (const auto& generic : source->generics) collectPayload(generic.get());
}

void appendOriginsAtProjection(TypeNode* destination, const std::string& place, const TypeNode* source) {
    if (!destination || !source) return;
    if (capturesBackingLifetime(source)) {
        rememberOriginProjection(destination, place, source->origin, true,
                                 source->name == "EditView" || source->isMutable);
    }
    if (source->nestedOriginsProjectionComplete) {
        for (const auto& projection : source->nestedOriginProjections) {
            rememberOriginProjection(destination, prefixedProjection(place, projection.place),
                                     projection.origin, projection.direct, projection.exclusive);
        }
    } else {
        appendOpaqueOriginsAt(destination, place, source);
    }
}

void mergeNestedOrigins(TypeNode* destination, const TypeNode* source) {
    if (!destination || !source) return;
    if (capturesBackingLifetime(source)) rememberOrigin(destination->nestedOrigins, source->origin);
    for (const auto& origin : source->nestedOrigins) rememberOrigin(destination->nestedOrigins, origin);
}

// Projects the provenance of one field out of an aggregate. When the source's
// mapping is complete, sibling origins are excluded. Opaque origins attached to
// an ancestor remain conservative because their actual field is not known.
void projectNestedOrigins(TypeNode* destination, const TypeNode* source, const std::string& field) {
    if (!destination || !source) return;
    if (!source->nestedOriginsProjectionComplete) {
        mergeNestedOrigins(destination, source);
        return;
    }

    destination->nestedOriginsProjectionComplete = true;
    destination->nestedOriginProjections.clear();
    destination->nestedOrigins.clear();
    bool selectedDirectOrigin = false;
    for (const auto& projection : source->nestedOriginProjections) {
        if (projection.place == field) {
            if (projection.direct && capturesBackingLifetime(destination)) {
                destination->origin = projection.origin;
                selectedDirectOrigin = true;
            } else {
                rememberOriginProjection(destination, "", projection.origin, false, projection.exclusive);
            }
        } else if (projectionIsChild(field, projection.place)) {
            rememberOriginProjection(destination, projection.place.substr(field.size() + 1),
                                     projection.origin, projection.direct, projection.exclusive);
        } else if (!projection.direct && projectionIsSameOrChild(projection.place, field)) {
            // Empty/coarse ancestor paths represent origins somewhere inside the
            // subtree; projecting further cannot soundly discard them.
            rememberOriginProjection(destination, "", projection.origin, false, projection.exclusive);
        }
    }
    if (capturesBackingLifetime(destination) && !selectedDirectOrigin) destination->origin = {};
    refreshFlatNestedOrigins(destination);
}

void replaceNestedOriginsAtProjection(TypeNode* destination, const std::string& place,
                                     const TypeNode* source) {
    if (!destination || !source) return;
    if (!destination->nestedOriginsProjectionComplete) {
        mergeNestedOrigins(destination, source);
        return;
    }
    auto& projections = destination->nestedOriginProjections;
    projections.erase(std::remove_if(projections.begin(), projections.end(), [&](const auto& projection) {
        return projectionIsSameOrChild(place, projection.place);
    }), projections.end());
    appendOriginsAtProjection(destination, place, source);
    refreshFlatNestedOrigins(destination);
}

bool hasShortLivedNestedOrigin(const TypeNode* type) {
    if (!type) return false;
    if (capturesBackingLifetime(type) && type->origin.isShortLived()) return true;
    for (const auto& origin : type->nestedOrigins) {
        if (origin.isShortLived()) return true;
    }
    for (const auto& g : type->generics) {
        if (hasShortLivedNestedOrigin(g.get())) return true;
    }
    return false;
}

const lanner::memory::StorageOrigin* firstShortLivedOrigin(const TypeNode* type) {
    if (!type) return nullptr;
    if (capturesBackingLifetime(type) && type->origin.isShortLived()) return &type->origin;
    for (const auto& origin : type->nestedOrigins) {
        if (origin.isShortLived()) return &origin;
    }
    for (const auto& g : type->generics) {
        if (const auto* found = firstShortLivedOrigin(g.get())) return found;
    }
    return nullptr;
}

std::string shortLivedOriginDescription(const TypeNode* type) {
    const auto* origin = firstShortLivedOrigin(type);
    if (!origin) return "short-lived storage";
    if (origin->kind == lanner::memory::StorageOriginKind::Arena) {
        return "arena '" + origin->binding + "'";
    }
    if (origin->kind == lanner::memory::StorageOriginKind::Local) {
        return "local storage '" + origin->binding + "'";
    }
    return lanner::memory::originName(origin->kind);
}

int integerBits(const std::string& n) {
    if (n == "isize" || n == "usize") return 64;
    if (!isIntName(n)) return 0;
    try { return std::stoi(n.substr(1)); }
    catch (...) { return 0; }
}

bool isSignedInteger(const std::string& n) {
    return isIntName(n) && n != "usize" && n[0] == 'i';
}

std::uint64_t parseUnsignedLiteralText(const std::string& s);

// True when an integer literal fits in 64 bits. Every context needs this: an untyped initialiser and a range
// start have no type to check the value against, so the 64-bit bound is their only check.
bool literalFitsU64Text(const std::string& s) {
    try {
        (void)parseUnsignedLiteralText(s);
        return true;
    } catch (const std::runtime_error&) {
        return false;
    }
}

std::uint64_t parseUnsignedLiteralText(const std::string& s) {
    int base = 10;
    std::size_t start = 0;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        start = 2;
    } else if (s.size() > 2 && s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
        base = 2;
        start = 2;
    }
    std::uint64_t value = 0;
    const auto result = std::from_chars(s.data() + start, s.data() + s.size(), value, base);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size()) {
        throw std::runtime_error("invalid integer literal '" + s + "'");
    }
    return value;
}

} // namespace

void TypeChecker::setTargetTriple(const std::string& triple) {
    targetTriple = triple;
    pointerBits = 64;
    const auto has = [&](const char* part) { return triple.find(part) != std::string::npos; };
    if (has("wasm32") || has("i386") || has("i486") || has("i586") || has("i686") ||
        has("armv7") || has("armv6") || has("thumbv7") || has("thumbv6") ||
        has("riscv32") || has("mipsel") || has("mips-") || has("powerpc-")) pointerBits = 32;
}

bool TypeChecker::isWebTarget() const { return targetTriple.rfind("wasm32", 0) == 0; }

bool TypeChecker::isAndroidTarget() const { return targetTriple.find("android") != std::string::npos; }
bool TypeChecker::isIOSTarget() const { return targetTriple.find("apple-ios") != std::string::npos; }
bool TypeChecker::isMobileTarget() const { return isAndroidTarget() || isIOSTarget(); }

std::unique_ptr<TypeNode> TypeChecker::makeType(const std::string& name, bool array) const {
    auto t = std::make_unique<TypeNode>();
    t->name = name;
    t->isArray = array;
    return t;
}

std::unique_ptr<TypeNode> TypeChecker::cloneType(const TypeNode* type) const {
    if (!type) return nullptr;
    auto c = std::make_unique<TypeNode>();
    c->name = type->name;
    c->line = type->line;
    c->column = type->column;
    c->isArray = type->isArray;
    c->fixedArraySize = type->fixedArraySize;
    c->isOptional = type->isOptional;
    c->isReference = type->isReference;
    c->isMutable = type->isMutable;
    c->isRawPointer = type->isRawPointer;
    c->isUnsafeFunction = type->isUnsafeFunction;
    c->isUntypedLiteral = type->isUntypedLiteral;
    c->origin = type->origin;
    c->nestedOrigins = type->nestedOrigins;
    c->nestedOriginProjections = type->nestedOriginProjections;
    c->nestedOriginsProjectionComplete = type->nestedOriginsProjectionComplete;
    for (const auto& g : type->generics) c->generics.push_back(cloneType(g.get()));
    return c;
}

std::unique_ptr<TypeNode> TypeChecker::makeResultType(const TypeNode* ok, const TypeNode* err) const {
    auto r = makeType("Result");
    r->generics.push_back(cloneType(ok));
    r->generics.push_back(cloneType(err));
    return r;
}

std::string TypeChecker::typeToString(const TypeNode* type) {
    if (!type) return "<null>";
    std::string s;
    if (type->isReference) s += std::string("&") + (type->isMutable ? "mut " : "");
    else if (type->isRawPointer) s += std::string("*") + (type->isMutable ? "mut " : "");
    if (type->isArray) {
        if (type->fixedArraySize) s += "[" + std::to_string(*type->fixedArraySize) + "]";
        else s += "[]";
    }
    s += type->name;
    if (!type->generics.empty()) {
        s += "[";
        for (std::size_t i = 0; i < type->generics.size(); ++i) {
            if (i) s += ", ";
            s += typeToString(type->generics[i].get());
        }
        s += "]";
    }
    if (type->isOptional) s += "?";
    if (type->origin.kind == lanner::memory::StorageOriginKind::Arena) s += " in " + type->origin.binding;
    return s;
}

bool TypeChecker::typesEqual(const TypeNode* a, const TypeNode* b) {
    if (!a || !b) return a == b;
    if (a->name != b->name || a->isArray != b->isArray ||
        a->fixedArraySize != b->fixedArraySize ||
        a->isOptional != b->isOptional || a->isReference != b->isReference ||
        a->isRawPointer != b->isRawPointer || a->isMutable != b->isMutable ||
        a->isUnsafeFunction != b->isUnsafeFunction ||
        a->generics.size() != b->generics.size()) return false;
    for (std::size_t i = 0; i < a->generics.size(); ++i) {
        if (!typesEqual(a->generics[i].get(), b->generics[i].get())) return false;
    }
    return true;
}

void TypeChecker::rejectStaticMove(const Expr* value) {
    if (!value || value->kind != ExprKind::Identifier) return;
    // Statics are registered as symbols too; only a symbol flagged isStatic is a global, so a local
    // that shadows nothing and a local binding are never affected.
    const Symbol* sym = symbols.resolve(value->strValue);
    if (!sym || !sym->isStatic || !sym->type) return;
    if (!isCopyType(sym->type)) {
        error(value, "cannot move '" + value->strValue + "' out of a static: a non-Copy static can't give up ownership");
    }
}

bool TypeChecker::isCopyType(const TypeNode* type) {
    if (!type) return false;
    if (type->isReference) return !type->isMutable;
    if (type->isRawPointer) return true;
    if (type->isOptional) {
        // Optionality does not make an owning type copyable. A primitive/View
        // optional remains copyable, while arrays, arenas, EditViews and other
        // aggregate owners retain their move-only semantics.
        if (type->name == "View") return true;
        if (type->name == "EditView") return false;
        if (type->isArray || type->fixedArraySize || !type->generics.empty()) return false;
        return primitiveTypes.count(type->name) != 0 && type->name != "Arena";
    }
    if (type->name == "View") return true;
    if (type->name == "EditView") return false;
    if (type->name == "Atomic" || type->name == "Thread" || type->name == "fn" || isVector(type)) return true;
    if (type->name == "Tensor" || type->name == "GradTape") return false;
    if (type->isArray || type->fixedArraySize || !type->generics.empty()) return false;
    return primitiveTypes.count(type->name) != 0 && type->name != "Arena";
}

bool TypeChecker::isNumeric(const TypeNode* type) const {
    return type && !type->isArray && !type->isReference && !type->isOptional &&
           (isIntName(type->name) || isFloatName(type->name));
}

bool TypeChecker::isInteger(const TypeNode* type) const {
    return type && !type->isArray && !type->isReference && !type->isOptional && isIntName(type->name);
}

bool TypeChecker::isBoolean(const TypeNode* type) const {
    return type && !type->isArray && !type->isReference && !type->isOptional && type->name == "bool";
}

bool TypeChecker::isVoid(const TypeNode* type) const {
    return type && !type->isArray && !type->isReference && !type->isOptional && type->name == "void";
}

bool TypeChecker::isResult(const TypeNode* type) const {
    return type && !type->isArray && !type->isReference && type->name == "Result" && type->generics.size() == 2;
}

bool TypeChecker::isAtomic(const TypeNode* type) const {
    return type && !type->isArray && !type->isReference && !type->isOptional &&
           type->name == "Atomic" && type->generics.size() == 1 && isInteger(type->generics[0].get());
}

bool TypeChecker::isVector(const TypeNode* type) {
    return type && !type->isArray && !type->isReference && !type->isOptional &&
           (type->name == "v128" || type->name == "v256" || type->name == "v512" ||
            type->name == "i8x16" || type->name == "i16x8" || type->name == "i32x4" ||
            type->name == "i8x32" || type->name == "i16x16" || type->name == "i32x8" ||
            type->name == "i8x64" || type->name == "i16x32" || type->name == "i32x16");
}

bool TypeChecker::isView(const TypeNode* type) const {
    return type && !type->isArray && !type->isReference && !type->isOptional &&
           (type->name == "View" || type->name == "EditView") && type->generics.size() == 1;
}

bool TypeChecker::isExclusiveView(const TypeNode* type) const {
    return isView(type) && type->name == "EditView";
}

bool TypeChecker::requiresOwnershipTransfer(const TypeNode* type) const {
    if (!type || type->isReference || isView(type) || isCopyType(type)) return false;
    // Enum values are represented as nominal scalars in the current AST. They are
    // not heap/resource owners even though the conservative static copy classifier
    // cannot see the program's enum table.
    if (!type->isArray && !type->isOptional && type->generics.empty() && enums.count(type->name)) return false;
    return true;
}

void TypeChecker::rejectBorrowedOwnerProjection(const Expr* expr, const TypeNode* type, const char* context) const {
    if (!expr || !requiresOwnershipTransfer(type)) return;
#ifdef LANNER_TEST_ENABLE_NAMED_FIELD_MOVES
    // This macro is compiled only into the dedicated, non-installed regression
    // compiler target. It permits a named field of an owned local to cross an
    // ownership-transfer boundary so the real typechecker + LLVM drop-flag
    // lowering can be exercised end-to-end. The production target never defines
    // this macro and continues to reject source-level partial moves.
    if (expr->kind == ExprKind::FieldAccess) {
        const std::string rootName = borrowRoot(expr);
        const auto* root = rootName.empty() ? nullptr : symbols.resolve(rootName);
        if (root && root->type && !root->type->isReference &&
            namedOwnershipPath(root, expr).has_value()) {
            return;
        }
    }
#endif
    if (expr->kind == ExprKind::FieldAccess) {
        // Nominal constants such as `MoveError.NoLegalMoves` use the same AST shape
        // as field access, but they do not project storage and therefore do not move.
        if (expr->target && expr->target->kind == ExprKind::Identifier &&
            !symbols.resolve(expr->target->strValue) &&
            (structs.count(expr->target->strValue) || enums.count(expr->target->strValue))) return;
        error(expr, std::string(context) + " can't move a value out of a struct field or array element here; first copy it into a local variable and use that instead");
    }
    if (expr->kind == ExprKind::Index) {
        error(expr, std::string(context) + " can't move a value out of a struct field or array element here; first copy it into a local variable and use that instead");
    }
}

std::optional<std::size_t> TypeChecker::scopeDepthOfBinding(const Symbol* symbol) const {
    if (!symbol) return std::nullopt;
    std::size_t depth = symbols.depth();
    const Scope* scope = symbols.currentScope();
    while (scope) {
        if (depth > 0) --depth;
        for (const auto& [name, candidate] : scope->entries()) {
            (void)name;
            if (candidate.bindingId == symbol->bindingId) return depth;
        }
        scope = scope->parent();
    }
    return std::nullopt;
}

void TypeChecker::rejectScopedBorrowEscape(const TypeNode* type, std::size_t destinationDepth,
                                            const Expr* expr, const char* context) const {
    if (!type) return;
    std::vector<lanner::memory::StorageOrigin> localOrigins;
    const auto rememberLocal = [&](const lanner::memory::StorageOrigin& origin) {
        if (origin.kind != lanner::memory::StorageOriginKind::Local || origin.binding.empty()) return;
        if (std::none_of(localOrigins.begin(), localOrigins.end(), [&](const auto& prior) {
                return prior.binding == origin.binding;
            })) {
            localOrigins.push_back(origin);
        }
    };
    std::function<void(const TypeNode*)> collect = [&](const TypeNode* node) {
        if (!node) return;
        if (capturesBackingLifetime(node)) rememberLocal(node->origin);
        for (const auto& origin : node->nestedOrigins) rememberLocal(origin);
        for (const auto& projection : node->nestedOriginProjections) rememberLocal(projection.origin);
        for (const auto& generic : node->generics) collect(generic.get());
    };
    collect(type);

    for (const auto& origin : localOrigins) {
        const auto* source = symbols.resolve(origin.binding);
        const auto sourceDepth = scopeDepthOfBinding(source);
        // A Local origin must still resolve while it is used. If it does not,
        // its storage scope has already ended (or the name was shadowed in a
        // way that cannot prove the origin), so retain the fail-closed rule.
        if (!source || !sourceDepth || *sourceDepth > destinationDepth) {
            error(expr, std::string(context) + " would let a borrow of shorter-lived local storage '" +
                        origin.binding + "' escape its scope");
        }
    }
}

void TypeChecker::rejectMoveWhileBorrowed(const Symbol* source, const Expr* expr, const char* context) {
    if (!source) return;
    recordBorrowAccess(source, lanner::sema::BorrowCfgEventKind::Move, expr, source->name);
    if (!lanner::memory::mayMove(source->memory)) {
        error(expr, std::string(context) + " cannot move borrowed value '" + source->name + "'");
    }
}

void TypeChecker::recordReturnedBorrow(const std::string& functionName, const std::string& ownerName, const Expr* expr) {
    if (functionName.empty() || ownerName.empty()) return;
    auto fit = functions.find(functionName);
    if (fit == functions.end()) return;
    const auto* fn = fit->second;
    for (std::size_t i = 0; i < fn->params.size(); ++i) {
        if (fn->params[i].name != ownerName) continue;
        if (!fn->params[i].type->isReference && !isView(fn->params[i].type.get())) {
            error(expr, "returned borrow is not tied to a reference/view parameter");
        }
        auto it = functionReturnBorrowParam.find(functionName);
        if (it == functionReturnBorrowParam.end()) {
            functionReturnBorrowParam.emplace(functionName, i);
        } else if (it->second != i) {
            error(expr, "function '" + functionName + "' returns borrows tied to different parameters");
        }
        return;
    }
    error(expr, "returned borrow is not tied to a parameter of function '" + functionName + "'");
}

bool TypeChecker::compatible(const TypeNode* actual, const TypeNode* expected) const {
    if (!actual || !expected) return false;

    if (actual->name == "none" && expected->isOptional) return true;

    // A value of T can be contextually lifted into T?. The AST records this
    // conversion so each backend materializes the tagged optional representation.
    if (expected->isOptional && !actual->isOptional) {
        auto payload = cloneType(expected);
        payload->isOptional = false;
        return compatible(actual, payload.get());
    }

    // Untyped integer/float literals receive contextual primitive numeric types.
    // Only literal-derived types carry isUntypedLiteral; a value whose declared
    // type is i32/f64 must never silently convert into a different numeric type
    // (`u: u32 = v` with `v: i32`, `xs.push(v)` into `[]u64`, ... are errors).
    if (actual->isUntypedLiteral && actual->name == "i32" && !actual->isArray && !actual->isReference && !actual->isOptional &&
        !expected->isArray && !expected->isReference && !expected->isOptional && isIntName(expected->name)) {
        return true;
    }
    if (actual->isUntypedLiteral && actual->name == "f64" && !actual->isArray && !actual->isReference && !actual->isOptional &&
        !expected->isArray && !expected->isReference && !expected->isOptional &&
        (expected->name == "f32" || expected->name == "f64")) {
        return true;
    }

    // Mutable raw pointers/references can be passed where a read-only pointer/reference is expected.
    // This is the low-level equivalent of const qualification: it does not grant mutation to the callee.
    if (actual->isRawPointer && expected->isRawPointer && actual->isMutable && !expected->isMutable &&
        actual->name == expected->name && actual->isArray == expected->isArray &&
        actual->isOptional == expected->isOptional && actual->isReference == expected->isReference &&
        actual->generics.size() == expected->generics.size()) {
        return true;
    }
    if (actual->isReference && expected->isReference && actual->isMutable && !expected->isMutable &&
        actual->name == expected->name && actual->isArray == expected->isArray &&
        actual->isOptional == expected->isOptional && actual->generics.size() == expected->generics.size()) {
        return true;
    }

    // Storage provenance is a safety property, not part of nominal type identity.
    // Strip it for contextual type compatibility while retaining it for escape checks.
    if (actual->origin.valid() && !expected->origin.valid()) {
        auto plain = cloneType(actual);
        plain->origin = {};
        return typesEqual(plain.get(), expected);
    }
    return typesEqual(actual, expected);
}

void TypeChecker::validateType(TypeNode* type, int line) {
    if (!type || type->name.empty()) {
        throw std::runtime_error("Invalid type at line " + std::to_string(line));
    }
    if (type->isRawPointer && (type->isArray || type->isOptional || type->isReference)) {
        throw std::runtime_error("raw pointer type cannot also be an array, optional, or reference at line " + std::to_string(line));
    }
    if (type->isOptional && type->name == "void") {
        throw std::runtime_error("void cannot be optional at line " + std::to_string(line));
    }
    if (type->isArray && type->name == "void") {
        throw std::runtime_error("void cannot be an array element type at line " + std::to_string(line));
    }

    if (!type->fixedArraySize && type->fixedArraySizeExpr) {
        ComptimeEvaluator evaluator(symbols);
        auto value = evaluator.evaluate(type->fixedArraySizeExpr.get());
        if (!std::holds_alternative<std::int64_t>(value)) {
            throw std::runtime_error("fixed array size must be an integer comptime expression at line " + std::to_string(line));
        }
        const auto n = std::get<std::int64_t>(value);
        if (n <= 0) {
            throw std::runtime_error("fixed arrays must have a positive size at line " + std::to_string(line));
        }
        type->fixedArraySize = static_cast<std::uint64_t>(n);
        type->fixedArraySizeExpr.reset();
    }
    if (type->fixedArraySize && *type->fixedArraySize == 0) {
        throw std::runtime_error("fixed arrays must have a positive size at line " + std::to_string(line));
    }

    if (type->name == "fn") {
        if (type->generics.empty()) {
            throw std::runtime_error("function-pointer type requires a return type at line " + std::to_string(line));
        }
        for (const auto& g : type->generics) {
            if (g->name == "fn" || g->isArray || g->isOptional || g->isReference || g->isRawPointer) continue;
            // Ordinary function-pointer argument/return types are validated below.
        }
        for (const auto& g : type->generics) validateType(g.get(), line);
        return;
    }

    const bool knownNominal = primitiveTypes.count(type->name) || structs.count(type->name) || enums.count(type->name);
    if (type->name != "Result" && !knownNominal) {
        throw std::runtime_error("Unknown type '" + type->name + "' at line " + std::to_string(line));
    }
    if (type->name == "Result" && type->generics.size() != 2) {
        throw std::runtime_error("Result requires exactly two type arguments at line " + std::to_string(line));
    }
    if ((type->name == "View" || type->name == "EditView" || type->name == "Atomic") && type->generics.size() != 1) {
        throw std::runtime_error(type->name + " requires exactly one type argument at line " + std::to_string(line));
    }
    if (type->name == "Atomic" && !type->generics.empty() && !isInteger(type->generics[0].get())) {
        throw std::runtime_error("Atomic currently supports integer payloads only at line " + std::to_string(line));
    }
    if ((type->name == "v128" || type->name == "v256" || type->name == "v512" || type->name == "i8x16" || type->name == "i16x8" || type->name == "i32x4" || type->name == "i8x32" || type->name == "i16x16" || type->name == "i32x8" ||
        type->name == "i8x64" || type->name == "i16x32" || type->name == "i32x16") && !type->generics.empty()) {
        throw std::runtime_error(type->name + " does not accept generic arguments at line " + std::to_string(line));
    }
    if (type->name != "Result" && type->name != "View" && type->name != "EditView" && type->name != "Atomic" &&
        type->name != "v128" && type->name != "v256" && type->name != "v512" &&
        type->name != "i8x16" && type->name != "i16x8" && type->name != "i32x4" &&
        type->name != "i8x32" && type->name != "i16x16" && type->name != "i32x8" &&
        type->name != "i8x64" && type->name != "i16x32" && type->name != "i32x16" && !type->generics.empty()) {
        throw std::runtime_error("Type '" + type->name + "' does not accept generic arguments at line " + std::to_string(line));
    }
    for (const auto& g : type->generics) validateType(g.get(), line);
}

void TypeChecker::checkStructDecl(const StructDecl& st) {
    std::set<std::string> seen;
    for (const auto& f : st.fields) {
        if (!seen.insert(f.name).second) {
            throw std::runtime_error("Duplicate field '" + f.name + "' in struct '" + st.name +
                                     "' at line " + std::to_string(st.line));
        }
        validateType(f.type.get(), st.line);
    }
}

void TypeChecker::checkEnumDecl(const EnumDecl& en) const {
    std::set<std::string> seen;
    std::set<std::int64_t> values;
    for (const auto& v : en.variants) {
        if (!seen.insert(v.name).second) {
            throw std::runtime_error("Duplicate enum variant '" + en.name + "." + v.name +
                                     "' at line " + std::to_string(en.line));
        }
        if (!values.insert(v.value).second) {
            throw std::runtime_error("Duplicate enum value " + std::to_string(v.value) +
                                     " in enum '" + en.name + "' at line " + std::to_string(en.line));
        }
    }
}

bool TypeChecker::isExternAbiType(const TypeNode* type) const {
    if (!type) return false;
    if (type->isArray || type->isOptional || type->isReference) return false;
    if (type->isRawPointer) return true;
    if (type->name == "fn" || type->name == "string") return true;
    if (type->name == "void" || type->name == "bool" || type->name == "i8" || type->name == "i16" ||
        type->name == "i32" || type->name == "i64" || type->name == "i128" || type->name == "isize" ||
        type->name == "u8" || type->name == "u16" || type->name == "u32" || type->name == "u64" ||
        type->name == "u128" || type->name == "usize" || type->name == "f32" || type->name == "f64") return true;
    return false;
}

void TypeChecker::checkFunctionSignature(const FunctionDecl& fn) {
    validateType(fn.returnType.get(), fn.line);
    std::set<std::string> seen;
    for (const auto& p : fn.params) {
        if (!seen.insert(p.name).second) {
            throw std::runtime_error("Duplicate parameter '" + p.name + "' in function '" + fn.name +
                                     "' at line " + std::to_string(fn.line));
        }
        validateType(p.type.get(), fn.line);
        if (fn.isExtern && !isExternAbiType(p.type.get())) {
            throw std::runtime_error("extern function '" + fn.name + "' uses an unsupported by-value ABI type in parameter '" +
                                     p.name + "'; pass aggregates through raw pointers or an explicit C wrapper");
        }
    }
    if (fn.isExtern && !isExternAbiType(fn.returnType.get())) {
        throw std::runtime_error("extern function '" + fn.name + "' uses an unsupported by-value ABI return type; return through a raw pointer or an explicit C wrapper");
    }
}

bool TypeChecker::isStaticConstantExpr(const Expr* expr) {
    if (!expr) return false;
    switch (expr->kind) {
        case ExprKind::IntLit:
        case ExprKind::FloatLit:
        case ExprKind::StringLit:
        case ExprKind::BoolLit:
            return true;
        case ExprKind::Identifier:
            return false;
        case ExprKind::UnaryOp:
            return (expr->op == "+" || expr->op == "-" || expr->op == "~" || expr->op == "!") &&
                   isStaticConstantExpr(expr->value.get());
        case ExprKind::BinaryOp:
            return isStaticConstantExpr(expr->left.get()) && isStaticConstantExpr(expr->right.get());
        case ExprKind::ArrayLit:
            for (const auto& a : expr->args) if (!isStaticConstantExpr(a.get())) return false;
            return true;
        case ExprKind::StructLit:
            for (const auto& f : expr->fields) if (!isStaticConstantExpr(f.second.get())) return false;
            return true;
        case ExprKind::NoneLit:
            return expr->strValue == "null";
        case ExprKind::Cast:
            return isStaticConstantExpr(expr->value.get());
        default:
            return false;
    }
}

void TypeChecker::checkStaticDecl(StaticDecl& st) {
    validateType(st.type.get(), st.line);
    if (!st.isExtern) {
        const bool functionAddress = st.value && st.value->kind == ExprKind::Identifier && functions.count(st.value->strValue) && st.type->name == "fn";
        if (!st.value || (!isStaticConstantExpr(st.value.get()) && !functionAddress)) {
            throw std::runtime_error("static '" + st.name + "' must use a compile-time constant initializer at line " +
                                     std::to_string(st.line));
        }
        if (!declarationsOnly) {
            auto actual = checkExpr(st.value.get(), st.type.get());
            if (!compatible(actual.get(), st.type.get())) {
                throw std::runtime_error("static '" + st.name + "' initializer has type " + typeToString(actual.get()) +
                                         ", expected " + typeToString(st.type.get()));
            }
        }
    }
    Symbol sym;
    sym.name = st.name;
    sym.type = st.type.get();
    sym.isStatic = true;
    sym.isConst = !st.isMutable;
    sym.declaredLine = st.line;
    symbols.declare(st.name, sym);
}

void TypeChecker::registerTopLevel(Program& program) {
    functionReturnBorrowParam.clear();
    currentFunctionName.clear();
    functions.clear();
    structs.clear();
    enums.clear();
    statics.clear();

    for (auto& d : program.decls) {
        switch (d->kind) {
            case DeclKind::Function:
                if (!d->fn) throw std::runtime_error("Invalid function declaration");
                if (functions.count(d->fn->name) || structs.count(d->fn->name) || enums.count(d->fn->name) || statics.count(d->fn->name)) {
                    throw std::runtime_error("Duplicate top-level name '" + d->fn->name +
                                             "' at line " + std::to_string(d->fn->line));
                }
                functions[d->fn->name] = d->fn.get();
                break;
            case DeclKind::Struct:
                if (!d->st) throw std::runtime_error("Invalid struct declaration");
                if (functions.count(d->st->name) || structs.count(d->st->name) || enums.count(d->st->name) || statics.count(d->st->name)) {
                    throw std::runtime_error("Duplicate top-level name '" + d->st->name +
                                             "' at line " + std::to_string(d->st->line));
                }
                structs[d->st->name] = d->st.get();
                break;
            case DeclKind::Enum:
                if (!d->en) throw std::runtime_error("Invalid enum declaration");
                if (functions.count(d->en->name) || structs.count(d->en->name) || enums.count(d->en->name) || statics.count(d->en->name)) {
                    throw std::runtime_error("Duplicate top-level name '" + d->en->name +
                                             "' at line " + std::to_string(d->en->line));
                }
                enums[d->en->name] = d->en.get();
                break;
            case DeclKind::ComptimeGlobal:
                break;
            case DeclKind::Static:
                if (!d->staticDecl) throw std::runtime_error("Invalid static declaration");
                if (functions.count(d->staticDecl->name) || structs.count(d->staticDecl->name) ||
                    enums.count(d->staticDecl->name) || statics.count(d->staticDecl->name)) {
                    throw std::runtime_error("Duplicate top-level name '" + d->staticDecl->name +
                                             "' at line " + std::to_string(d->staticDecl->line));
                }
                statics[d->staticDecl->name] = d->staticDecl.get();
                break;
        }
    }

    {
        std::set<std::string> allNames;
        for (const auto& d : program.decls) {
            std::string name;
            if (d->kind == DeclKind::Function) name = d->fn->name;
            else if (d->kind == DeclKind::Struct) name = d->st->name;
            else if (d->kind == DeclKind::Enum) name = d->en->name;
            else if (d->kind == DeclKind::Static) name = d->staticDecl->name;
            else continue;
            if (!allNames.insert(name).second) throw std::runtime_error("Duplicate top-level name '" + name + "'");
        }
    }

    for (const auto& [_, st] : structs) checkStructDecl(*st);
    for (const auto& [_, en] : enums) checkEnumDecl(*en);
    for (const auto& [_, fn] : functions) checkFunctionSignature(*fn);
    for (const auto& [_, st] : statics) checkStaticDecl(*st);
}

void TypeChecker::checkDeclarations(Program& program) {
    ComptimeEvaluator evaluator(symbols);
    for (auto& d : program.decls) {
        if (d->kind == DeclKind::ComptimeGlobal) {
            evaluator.evaluateAndDeclare(d->comptimeGlobal.get());
        }
    }
    declarationsOnly = true;
    try {
        registerTopLevel(program);
    } catch (...) {
        declarationsOnly = false;
        throw;
    }
    declarationsOnly = false;
}

void TypeChecker::checkProgram(Program& program) {
    ComptimeEvaluator evaluator(symbols);
    for (auto& d : program.decls) {
        if (d->kind == DeclKind::ComptimeGlobal) {
            evaluator.evaluateAndDeclare(d->comptimeGlobal.get());
        }
    }
    registerTopLevel(program);

    // Borrow-return provenance is interprocedural: a caller must know which
    // parameter a callee's returned reference/view is tied to before the caller
    // itself is checked. Check the static call graph depth-first so callees are
    // analyzed before their callers, including forward declarations in source.
    // Recursive cycles are still legal for ordinary functions; a borrow-return
    // cycle simply has no provenance until the language grows a recursive lifetime
    // model, so we conservatively leave that cycle unannotated.
    std::map<std::string, int> visitState;
    // This call-graph walker recurses once per AST node without a depth bound;
    // a long operator chain (`1+1+1...`) used to overflow the C++ stack here
    // before checkExpr's own guard ever ran. Bound it like every other walker.
    int visitDepth = 0;
    std::function<void(const Expr*)> visitExpr;
    std::function<void(const Stmt*)> visitStmt;
    std::function<void(FunctionDecl*)> visitFunction;

    visitExpr = [&](const Expr* expr) {
        if (!expr) return;
        if (++visitDepth > 4096) {
            throw std::runtime_error("Type error at " + std::to_string(expr->line) + ":" +
                                     std::to_string(expr->column) + ": expression nesting is too deep");
        }
        struct VisitRollback { int& d; ~VisitRollback() { --d; } } rollback{visitDepth};
        if (expr->kind == ExprKind::Call && expr->callee &&
            expr->callee->kind == ExprKind::Identifier) {
            auto it = functions.find(expr->callee->strValue);
            if (it != functions.end()) visitFunction(it->second);
        }
        visitExpr(expr->left.get());
        visitExpr(expr->right.get());
        visitExpr(expr->callee.get());
        visitExpr(expr->target.get());
        visitExpr(expr->value.get());
        visitExpr(expr->arena.get());
        for (const auto& arg : expr->args) visitExpr(arg.get());
        for (const auto& field : expr->fields) visitExpr(field.second.get());
    };

    visitStmt = [&](const Stmt* stmt) {
        if (!stmt) return;
        if (++visitDepth > 4096) {
            throw std::runtime_error("Type error at " + std::to_string(stmt->line) + ":" +
                                     std::to_string(stmt->column) + ": statement nesting is too deep");
        }
        struct VisitRollback { int& d; ~VisitRollback() { --d; } } rollback{visitDepth};
        visitExpr(stmt->expr.get());
        visitExpr(stmt->assignValue.get());
        visitExpr(stmt->iterable.get());
        visitExpr(stmt->rangeEnd.get());
        visitExpr(stmt->guardCondition.get());
        if (stmt->guardBody) visitStmt(stmt->guardBody.get());
        for (const auto& child : stmt->body) visitStmt(child.get());
        for (const auto& child : stmt->elseBody) visitStmt(child.get());
        visitExpr(stmt->comptimeValue.get());
    };

    visitFunction = [&](FunctionDecl* fn) {
        if (!fn) return;
        const auto it = visitState.find(fn->name);
        if (it != visitState.end()) {
            if (it->second == 2 || it->second == 1) return;
        }
        visitState[fn->name] = 1;
        for (const auto& stmt : fn->body) visitStmt(stmt.get());
        if (!fn->isExtern) checkFunction(*fn);
        visitState[fn->name] = 2;
    };

    for (auto& d : program.decls) {
        if (d->kind == DeclKind::Function) visitFunction(d->fn.get());
    }
}

TypeChecker::OwnershipSnapshot TypeChecker::joinOwnershipSnapshots(
    const OwnershipSnapshot& left, const OwnershipSnapshot& right) {
    OwnershipSnapshot joined;
    joined.bindings = left.bindings;
    for (const auto& [bindingId, rightState] : right.bindings) {
        const auto it = joined.bindings.find(bindingId);
        if (it == joined.bindings.end()) {
            joined.bindings.emplace(bindingId, rightState);
        } else if (it->second != rightState) {
            it->second = lanner::memory::OwnershipState::MaybeMoved;
        }
    }
    joined.places = lanner::sema::joinOwnershipPlaceStates(left.places, right.places);
    // Root entries in the shared place map must reflect the joined direct
    // binding states. Descendant entries stay independent of those roots.
    for (const auto& [bindingId, state] : joined.bindings) {
        joined.places[lanner::sema::OwnershipPlaceKey{bindingId, {}}] = state;
    }
    return joined;
}

TypeChecker::BorrowSnapshot TypeChecker::snapshotBorrowState() const {
    BorrowSnapshot snapshot;
    for (const Scope* scope = symbols.currentScope(); scope; scope = scope->parent()) {
        for (const auto& [_, sym] : scope->entries()) {
            if (sym.bindingId == 0) continue;
            auto& entry = snapshot[sym.bindingId];
            if (sym.memory.borrow) entry.held.push_back(*sym.memory.borrow);
            entry.held.insert(entry.held.end(), sym.memory.alternateBorrows.begin(),
                              sym.memory.alternateBorrows.end());
            entry.active = sym.memory.activeBorrows;
        }
    }
    return snapshot;
}

TypeChecker::BorrowSnapshot TypeChecker::joinBorrowSnapshots(
    const BorrowSnapshot& left, const BorrowSnapshot& right) {
    // A borrow that is active on either reachable predecessor must be assumed
    // active after the join. Records include borrower-token identity so two
    // same-place shared borrows are not accidentally collapsed into one.
    const auto sameRecord = [](const lanner::memory::BorrowRecord& a,
                               const lanner::memory::BorrowRecord& b) {
        return a.mode == b.mode && a.origin.kind == b.origin.kind &&
               a.origin.binding == b.origin.binding && a.ownerBinding == b.ownerBinding &&
               a.place == b.place && a.ownerId == b.ownerId &&
               a.borrowerTokenId == b.borrowerTokenId &&
               (a.holderBindingId ? a.holderBindingId : a.borrowerTokenId) ==
                   (b.holderBindingId ? b.holderBindingId : b.borrowerTokenId);
    };
    const auto addUnique = [&](std::vector<lanner::memory::BorrowRecord>& to,
                               const std::vector<lanner::memory::BorrowRecord>& from) {
        for (const auto& record : from) {
            if (std::none_of(to.begin(), to.end(), [&](const auto& prior) {
                    return sameRecord(prior, record);
                })) {
                to.push_back(record);
            }
        }
    };

    BorrowSnapshot joined = left;
    for (const auto& [bindingId, rightEntry] : right) {
        auto& entry = joined[bindingId];
        addUnique(entry.held, rightEntry.held);
        addUnique(entry.active, rightEntry.active);
    }
    return joined;
}

void TypeChecker::restoreBorrowState(const BorrowSnapshot& snapshot) {
    // First clear the active borrow state of every currently visible binding,
    // including bindings created on the just-analyzed sibling path. Then replay
    // the immutable snapshot by stable binding identity.
    for (const Scope* scope = symbols.currentScope(); scope; scope = scope->parent()) {
        for (const auto& [_, view] : scope->entries()) {
            if (view.bindingId == 0) continue;
            if (auto* sym = symbols.resolveBinding(view.bindingId)) {
                sym->memory.borrow.reset();
                sym->memory.alternateBorrows.clear();
                sym->memory.activeBorrows.clear();
            }
        }
    }
    for (const auto& [bindingId, entry] : snapshot) {
        auto* sym = symbols.resolveBinding(bindingId);
        if (!sym) continue; // a branch-local binding left scope
        if (!entry.held.empty()) {
            sym->memory.borrow = entry.held.front();
            sym->memory.alternateBorrows.assign(entry.held.begin() + 1, entry.held.end());
        }
        sym->memory.activeBorrows = entry.active;
    }
}

void TypeChecker::mergeFlowOutcomes(FlowOutcomes& destination, const FlowOutcomes& source) {
    destination.fallsThrough = destination.fallsThrough || source.fallsThrough;
    const auto mergeOne = [](std::optional<OwnershipSnapshot>& into,
                             const std::optional<OwnershipSnapshot>& from) {
        if (!from) return;
        if (!into) into = *from;
        else into = TypeChecker::joinOwnershipSnapshots(*into, *from);
    };
    mergeOne(destination.fallthrough, source.fallthrough);
    mergeOne(destination.returns, source.returns);
    mergeOne(destination.breaks, source.breaks);
    mergeOne(destination.continues, source.continues);
}

void TypeChecker::recordOwnershipEvent(const Symbol* symbol, OwnershipTraceKind kind, int line,
                                       const Expr* sourceExpression) {
    if (!symbol || symbol->bindingId == 0 || !currentOwnershipTraceStmt) return;
    if (line == 0) line = currentOwnershipTraceStmt->line;
    lanner::sema::OwnershipEvent event{kind, symbol->bindingId, symbol->name, line, sourceExpression, {}};
    if (sourceExpression) {
        // Only named field chains are tracked as individual places. Array/index
        // and slice paths collapse to the root binding until alias/disjointness
        // analysis can prove their relationship soundly.
        if (const auto path = namedOwnershipPath(symbol, sourceExpression)) event.placePath = *path;
    }
    ownershipTrace[currentOwnershipTraceStmt].push_back(std::move(event));
}

void TypeChecker::recordBorrowEvent(lanner::sema::BorrowCfgEvent event) {
    if (!currentBorrowTraceStmt) return;
    if (event.line == 0) event.line = currentBorrowTraceStmt->line;
    borrowTrace[currentBorrowTraceStmt].push_back(std::move(event));
}

void TypeChecker::recordBorrowAccess(const Symbol* owner,
                                     lanner::sema::BorrowCfgEventKind kind,
                                     const Expr* expr, const std::string& requestedPlace) {
    if (!owner || owner->bindingId == 0 || !currentBorrowTraceStmt) return;
    const std::string place = requestedPlace.empty()
        ? (expr ? borrowPlace(expr) : owner->name) : requestedPlace;

    const auto emit = [&](std::uint64_t ownerId, const std::string& ownerName,
                          const std::string& effectivePlace, std::uint64_t throughToken) {
        lanner::sema::BorrowCfgEvent event;
        event.kind = kind;
        event.ownerBindingId = ownerId;
        event.ownerName = ownerName;
        event.place = effectivePlace;
        event.throughBorrowerTokenId = throughToken;
        event.line = expr ? expr->line : currentBorrowTraceStmt->line;
        event.sourceExpression = expr;
        recordBorrowEvent(std::move(event));
    };

    std::vector<lanner::memory::BorrowRecord> held;
    if (owner->memory.borrow) held.push_back(*owner->memory.borrow);
    held.insert(held.end(), owner->memory.alternateBorrows.begin(),
                owner->memory.alternateBorrows.end());
    if (!held.empty()) {
        for (const auto& record : held) {
            std::string suffix;
            if (place == owner->name) {
                suffix.clear();
            } else if (place.size() > owner->name.size() &&
                       place.compare(0, owner->name.size(), owner->name) == 0 &&
                       (place[owner->name.size()] == '.' || place[owner->name.size()] == '[')) {
                suffix = place.substr(owner->name.size());
            }
            emit(record.ownerId, record.ownerBinding,
                 record.place + suffix, record.borrowerTokenId);
        }
        return;
    }
    emit(owner->bindingId, owner->name, place, 0);
}

void TypeChecker::markOwnershipMoved(Symbol* symbol, const Expr* cause) {
    if (!symbol) return;
    const auto path = cause ? namedOwnershipPath(symbol, cause) : std::nullopt;
    if (symbol->memory.ownership == lanner::memory::OwnershipState::Live) {
        OwnershipTraceKind kind = OwnershipTraceKind::Move;
        // A consuming `take` guard only transfers the whole sum value on the
        // matching tag edge. Keep this event conditional instead of executing
        // it before the guard branches.
        if (currentOwnershipTraceStmt &&
            currentOwnershipTraceStmt->kind == StmtKind::Guard &&
            currentOwnershipTraceStmt->takesPayload &&
            currentOwnershipTraceStmt->guardCondition &&
            currentOwnershipTraceStmt->guardCondition->kind == ExprKind::IsMatch &&
            currentOwnershipTraceStmt->guardCondition->left &&
            currentOwnershipTraceStmt->guardCondition->left->kind == ExprKind::Identifier &&
            currentOwnershipTraceStmt->guardCondition->left->strValue == symbol->name) {
            kind = OwnershipTraceKind::ConditionalMove;
        }
        recordOwnershipEvent(symbol, kind, cause ? cause->line : 0, cause);
    }
    if (path && !path->empty()) {
        // A projected move keeps the parent binding and disjoint siblings
        // independently live. The frontend rejection gate still prevents
        // source programs from reaching this path until sanitizer coverage is
        // enabled for actual partial moves.
        lanner::sema::moveOwnershipPlace(immediateOwnershipPlaces, symbol->bindingId, *path);
    } else {
        lanner::sema::moveOwnershipPlace(immediateOwnershipPlaces, symbol->bindingId, {});
        symbol->memory.markMoved();
    }
}

void TypeChecker::markOwnershipLive(Symbol* symbol, int line) {
    if (!symbol) return;
    // Record an assignment even when the first-pass state was already Live.
    // On a loop backedge the same assignment can be the operation that safely
    // reinitializes a Moved/MaybeMoved binding on every later iteration.
    recordOwnershipEvent(symbol, OwnershipTraceKind::Initialize, line);
    lanner::sema::initializeOwnershipPlace(immediateOwnershipPlaces, symbol->bindingId, {});
    symbol->memory.markLive();
}

void TypeChecker::trackOwnershipBinding(const Symbol* symbol) {
    if (!symbol || symbol->bindingId == 0) return;
    immediateOwnershipPlaces[lanner::sema::OwnershipPlaceKey{symbol->bindingId, {}}] =
        symbol->memory.ownership;
}

void TypeChecker::validateOwnershipRead(const Expr* expr) const {
    if (!expr) return;
    if (expr->kind == ExprKind::Identifier) {
        const auto* symbol = symbols.resolve(expr->strValue);
        if (!symbol || symbol->isComptime || !symbol->type || symbol->type->isRawPointer) return;
        if (symbol->memory.isMoved()) error(expr, "'" + expr->strValue + "' was already moved, so it can't be used here");
        if (ownershipProjectionBaseDepth > 0) return;
        const auto observed = lanner::sema::observedOwnershipPlaceState(
            immediateOwnershipPlaces, symbol->bindingId, {});
        if (observed != lanner::memory::OwnershipState::Live) {
            error(expr, "'" + expr->strValue + "' was already moved, so it can't be used here");
        }
        return;
    }
    if (expr->kind != ExprKind::FieldAccess) return;

    const std::string rootName = borrowRoot(expr);
    const auto* symbol = rootName.empty() ? nullptr : symbols.resolve(rootName);
    const auto path = namedOwnershipPath(symbol, expr);
    if (!symbol || !path) return;
    const auto observed = ownershipProjectionBaseDepth > 0
        ? lanner::sema::effectiveOwnershipPlaceState(immediateOwnershipPlaces,
                                                     symbol->bindingId, *path)
        : lanner::sema::observedOwnershipPlaceState(immediateOwnershipPlaces,
                                                    symbol->bindingId, *path);
    if (observed != lanner::memory::OwnershipState::Live) {
        const std::string displayPlace = path->empty() ? rootName : rootName + "." + *path;
        error(expr, "'" + displayPlace + "' was already moved, so it can't be used here");
    }
}

void TypeChecker::verifyFunctionOwnershipCfg(const FunctionDecl& fn,
                                            const OwnershipSnapshot& initialState) {
    using Graph = lanner::sema::OwnershipCfgGraph;
    using NodeId = std::size_t;
    constexpr NodeId noNode = std::numeric_limits<NodeId>::max();

    Graph graph;
    const auto addNode = [&graph](std::vector<lanner::sema::OwnershipEvent> events,
                                  int line) -> NodeId {
        graph.nodes.push_back(lanner::sema::OwnershipCfgNode{std::move(events), {}, line, {}});
        return graph.nodes.size() - 1;
    };
    const auto addEdge = [&graph, noNode](NodeId from, NodeId to) {
        if (from != noNode && to != noNode) graph.nodes[from].successors.push_back(to);
    };
    const auto eventsFor = [this](const Stmt* stmt) {
        const auto it = ownershipTrace.find(stmt);
        return it == ownershipTrace.end()
            ? std::vector<lanner::sema::OwnershipEvent>{}
            : it->second;
    };
    const auto ordinaryEvents = [](const std::vector<lanner::sema::OwnershipEvent>& events) {
        std::vector<lanner::sema::OwnershipEvent> result;
        for (const auto& event : events) {
            if (event.kind != OwnershipTraceKind::ConditionalMove &&
                event.kind != OwnershipTraceKind::ConditionalInitialize &&
                event.kind != OwnershipTraceKind::LoopInitialize) {
                result.push_back(event);
            }
        }
        return result;
    };
    const auto conditionalEvents = [](const std::vector<lanner::sema::OwnershipEvent>& events) {
        std::vector<lanner::sema::OwnershipEvent> result;
        for (auto event : events) {
            if (event.kind == OwnershipTraceKind::ConditionalMove) {
                event.kind = OwnershipTraceKind::Move;
                result.push_back(std::move(event));
            } else if (event.kind == OwnershipTraceKind::ConditionalInitialize) {
                event.kind = OwnershipTraceKind::Initialize;
                result.push_back(std::move(event));
            }
        }
        return result;
    };
    const auto loopInitializers = [](const std::vector<lanner::sema::OwnershipEvent>& events) {
        std::vector<lanner::sema::OwnershipEvent> result;
        for (auto event : events) {
            if (event.kind == OwnershipTraceKind::LoopInitialize) {
                event.kind = OwnershipTraceKind::Initialize;
                result.push_back(std::move(event));
            }
        }
        return result;
    };

    using ExprEventMap = std::map<const Expr*, std::vector<lanner::sema::OwnershipEvent>>;
    using BorrowExprEventMap = std::map<const Expr*, std::vector<lanner::sema::BorrowCfgEvent>>;
    struct StatementTrace {
        std::vector<const Expr*> roots;
        ExprEventMap expressionEvents;
        std::vector<lanner::sema::OwnershipEvent> statementEvents;
        BorrowExprEventMap borrowExpressionEvents;
        std::vector<lanner::sema::BorrowCfgEvent> borrowStatementEvents;
        std::vector<lanner::sema::BorrowCfgEvent> borrowConditionalEvents;
        std::vector<lanner::sema::BorrowCfgEvent> borrowScopeExitEvents;
        std::vector<lanner::sema::BorrowCfgEvent> borrowIterationBeginEvents;
        bool hasShortCircuit = false;
    };

    const auto expressionChildren = [this](const Expr* expr) {
        std::vector<const Expr*> children;
        if (!expr) return children;
        switch (expr->kind) {
            case ExprKind::BinaryOp:
                if (expr->left) children.push_back(expr->left.get());
                if (expr->right) children.push_back(expr->right.get());
                break;
            case ExprKind::UnaryOp:
            case ExprKind::Reference:
            case ExprKind::Cast:
            case ExprKind::OkLit:
            case ExprKind::ErrLit:
                if (expr->value) children.push_back(expr->value.get());
                break;
            case ExprKind::Call:
                if (expr->callee) children.push_back(expr->callee.get());
                for (const auto& arg : expr->args) if (arg) children.push_back(arg.get());
                break;
            case ExprKind::FieldAccess:
                if (expr->target) children.push_back(expr->target.get());
                break;
            case ExprKind::StructLit: {
                // Struct construction type-checks in declaration-field order, not
                // necessarily source spelling order. Preserve that event order here.
                const auto st = structs.find(expr->structName);
                if (st != structs.end()) {
                    for (const auto& declaredField : st->second->fields) {
                        for (const auto& supplied : expr->fields) {
                            if (supplied.first == declaredField.name && supplied.second) {
                                children.push_back(supplied.second.get());
                                break;
                            }
                        }
                    }
                } else {
                    for (const auto& field : expr->fields) if (field.second) children.push_back(field.second.get());
                }
                break;
            }
            case ExprKind::ArrayLit:
                for (const auto& arg : expr->args) if (arg) children.push_back(arg.get());
                break;
            case ExprKind::ArenaAlloc:
                if (expr->value) children.push_back(expr->value.get());
                if (expr->arena) children.push_back(expr->arena.get());
                break;
            case ExprKind::IsMatch:
                if (expr->left) children.push_back(expr->left.get());
                if (expr->right) children.push_back(expr->right.get());
                break;
            case ExprKind::Index:
            case ExprKind::Slice:
                if (expr->target) children.push_back(expr->target.get());
                for (const auto& arg : expr->args) if (arg) children.push_back(arg.get());
                break;
            default:
                break;
        }
        return children;
    };

    const auto statementRoots = [](const Stmt* stmt) {
        std::vector<const Expr*> roots;
        if (!stmt) return roots;
        switch (stmt->kind) {
            case StmtKind::ExprStmt:
            case StmtKind::Return:
            case StmtKind::If:
            case StmtKind::While:
                if (stmt->expr) roots.push_back(stmt->expr.get());
                break;
            case StmtKind::Assign:
            case StmtKind::ConstAssign:
                if (stmt->expr) roots.push_back(stmt->expr.get());
                if (stmt->assignValue) roots.push_back(stmt->assignValue.get());
                break;
            case StmtKind::For:
                if (stmt->iterable) roots.push_back(stmt->iterable.get());
                if (stmt->rangeEnd) roots.push_back(stmt->rangeEnd.get());
                break;
            case StmtKind::Guard:
                if (stmt->guardCondition) roots.push_back(stmt->guardCondition.get());
                break;
            default:
                break;
        }
        return roots;
    };

    const auto prepareTrace = [&](const Stmt* stmt) {
        StatementTrace prepared;
        prepared.roots = statementRoots(stmt);
        std::set<const Expr*> reachableExpressions;
        std::function<void(const Expr*)> collectExpressions = [&](const Expr* expr) {
            if (!expr || !reachableExpressions.insert(expr).second) return;
            if (expr->kind == ExprKind::BinaryOp && (expr->op == "&&" || expr->op == "||")) {
                prepared.hasShortCircuit = true;
            }
            for (const Expr* child : expressionChildren(expr)) collectExpressions(child);
        };
        for (const Expr* root : prepared.roots) collectExpressions(root);

        for (const auto& event : eventsFor(stmt)) {
            if (event.kind == OwnershipTraceKind::ConditionalMove ||
                event.kind == OwnershipTraceKind::ConditionalInitialize ||
                event.kind == OwnershipTraceKind::LoopInitialize) {
                continue;
            }
            const auto* sourceExpr = static_cast<const Expr*>(event.sourceExpression);
            if (sourceExpr && reachableExpressions.count(sourceExpr)) {
                prepared.expressionEvents[sourceExpr].push_back(event);
            } else {
                prepared.statementEvents.push_back(event);
            }
        }

        const bool splitBorrowExpressions = prepared.hasShortCircuit ||
            stmt->kind == StmtKind::If || stmt->kind == StmtKind::While ||
            stmt->kind == StmtKind::Guard;
        const auto borrowIt = borrowTrace.find(stmt);
        if (borrowIt != borrowTrace.end()) {
            for (const auto& event : borrowIt->second) {
                if (event.conditionalOnMatch) {
                    prepared.borrowConditionalEvents.push_back(event);
                } else if (event.endReason == lanner::sema::BorrowEndReason::ScopeExit) {
                    prepared.borrowScopeExitEvents.push_back(event);
                } else if (event.loopIterationBegin) {
                    prepared.borrowIterationBeginEvents.push_back(event);
                } else if (event.sourceExpression && splitBorrowExpressions &&
                           reachableExpressions.count(static_cast<const Expr*>(event.sourceExpression))) {
                    prepared.borrowExpressionEvents[static_cast<const Expr*>(event.sourceExpression)].push_back(event);
                } else {
                    prepared.borrowStatementEvents.push_back(event);
                }
            }
        }
        return prepared;
    };

    const auto addBorrowEventsToNode = [&graph](NodeId node,
            const std::vector<lanner::sema::BorrowCfgEvent>& events) {
        auto& destination = graph.nodes[node].borrowEvents;
        destination.insert(destination.end(), events.begin(), events.end());
    };
    const auto addNodeWithBorrow = [&](std::vector<lanner::sema::OwnershipEvent> events,
            int line, const std::vector<lanner::sema::BorrowCfgEvent>& borrowEvents) -> NodeId {
        const NodeId node = addNode(std::move(events), line);
        addBorrowEventsToNode(node, borrowEvents);
        return node;
    };
    const auto joinBorrowEventLists = [](const std::vector<lanner::sema::BorrowCfgEvent>& first,
                                        const std::vector<lanner::sema::BorrowCfgEvent>& second) {
        std::vector<lanner::sema::BorrowCfgEvent> result = first;
        result.insert(result.end(), second.begin(), second.end());
        return result;
    };

    std::function<NodeId(const Expr*, NodeId, const ExprEventMap&, const BorrowExprEventMap&)> buildExpr;
    std::function<NodeId(const Stmt*, NodeId, NodeId, NodeId)> buildStmt;
    std::function<NodeId(const std::vector<std::unique_ptr<Stmt>>&, NodeId, NodeId, NodeId)> buildSequence;

    buildExpr = [&](const Expr* expr, NodeId next, const ExprEventMap& expressionEvents,
                    const BorrowExprEventMap& borrowExpressionEvents) -> NodeId {
        if (!expr) return next;
        std::vector<lanner::sema::OwnershipEvent> ownEvents;
        if (const auto it = expressionEvents.find(expr); it != expressionEvents.end()) ownEvents = it->second;
        const NodeId after = addNode(std::move(ownEvents), expr->line);
        if (const auto it = borrowExpressionEvents.find(expr); it != borrowExpressionEvents.end()) {
            addBorrowEventsToNode(after, it->second);
        }
        addEdge(after, next);

        if (expr->kind == ExprKind::BinaryOp && (expr->op == "&&" || expr->op == "||") &&
            expr->left && expr->right) {
            const bool literalLeft = expr->left->kind == ExprKind::BoolLit;
            const bool leftValue = literalLeft && expr->left->strValue == "true";
            const bool rhsAlways = literalLeft &&
                ((expr->op == "&&" && leftValue) || (expr->op == "||" && !leftValue));
            const bool rhsNever = literalLeft && !rhsAlways;
            if (rhsNever) return buildExpr(expr->left.get(), after, expressionEvents, borrowExpressionEvents);
            const NodeId rightEntry = buildExpr(expr->right.get(), after, expressionEvents, borrowExpressionEvents);
            if (rhsAlways) return buildExpr(expr->left.get(), rightEntry, expressionEvents, borrowExpressionEvents);
            const NodeId branch = addNode({}, expr->line);
            addEdge(branch, rightEntry);
            addEdge(branch, after); // short-circuit edge skips the RHS
            return buildExpr(expr->left.get(), branch, expressionEvents, borrowExpressionEvents);
        }

        NodeId entry = after;
        const auto children = expressionChildren(expr);
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            entry = buildExpr(*it, entry, expressionEvents, borrowExpressionEvents);
        }
        return entry;
    };

    const auto buildExpressionRoots = [&](const StatementTrace& trace, NodeId next) {
        NodeId entry = next;
        for (auto it = trace.roots.rbegin(); it != trace.roots.rend(); ++it) {
            entry = buildExpr(*it, entry, trace.expressionEvents,
                              trace.borrowExpressionEvents);
        }
        return entry;
    };

    buildSequence = [&](const std::vector<std::unique_ptr<Stmt>>& body, NodeId next,
                        NodeId breakTarget, NodeId continueTarget) -> NodeId {
        NodeId entry = next;
        for (auto it = body.rbegin(); it != body.rend(); ++it) {
            entry = buildStmt(it->get(), entry, breakTarget, continueTarget);
        }
        return entry;
    };

    buildStmt = [&](const Stmt* stmt, NodeId next, NodeId breakTarget,
                    NodeId continueTarget) -> NodeId {
        if (!stmt) return next;
        const bool isDirectTrapStatement = stmt->kind == StmtKind::ExprStmt && stmt->expr &&
            stmt->expr->kind == ExprKind::Call && stmt->expr->callee &&
            stmt->expr->callee->kind == ExprKind::Identifier &&
            stmt->expr->callee->strValue == "trap";
        if (isDirectTrapStatement) {
            // The LLVM lowering emits `call @llvm.trap` followed by `unreachable`.
            // Do not connect this node to `next`: doing so would merge the
            // ownership state of a terminated path into later statements.
            const NodeId terminal = addNode(ordinaryEvents(eventsFor(stmt)), stmt->line);
            addBorrowEventsToNode(terminal, prepareTrace(stmt).borrowStatementEvents);
            return terminal;
        }
        const auto trace = eventsFor(stmt);
        const auto regular = ordinaryEvents(trace);
        const auto prepared = prepareTrace(stmt);
        const auto conditional = conditionalEvents(trace);

        switch (stmt->kind) {
            case StmtKind::Return: {
                if (prepared.hasShortCircuit) {
                    const NodeId terminal = addNodeWithBorrow(prepared.statementEvents, stmt->line,
                                                               prepared.borrowStatementEvents);
                    return buildExpressionRoots(prepared, terminal);
                }
                // Return has no successor: transfer effects are checked, but its
                // state never joins a later statement's fallthrough state.
                return addNodeWithBorrow(regular, stmt->line, prepared.borrowStatementEvents);
            }
            case StmtKind::Break: {
                const NodeId node = addNodeWithBorrow(regular, stmt->line, prepared.borrowStatementEvents);
                addEdge(node, breakTarget);
                return node;
            }
            case StmtKind::Continue: {
                const NodeId node = addNodeWithBorrow(regular, stmt->line, prepared.borrowStatementEvents);
                addEdge(node, continueTarget);
                return node;
            }
            case StmtKind::If: {
                const auto postEvents = joinBorrowEventLists(prepared.borrowScopeExitEvents,
                                                              prepared.borrowStatementEvents);
                const NodeId afterIf = addNodeWithBorrow({}, stmt->line, postEvents);
                addEdge(afterIf, next);
                // Exiting the branch scope through break/continue must release
                // its loans just like ordinary fallthrough. Routing those exits
                // straight to the enclosing loop skipped this scope's End events,
                // leaving a stale loan active at the loop exit/backedge.
                const NodeId breakCleanup = addNodeWithBorrow({}, stmt->line, postEvents);
                addEdge(breakCleanup, breakTarget);
                const NodeId continueCleanup = addNodeWithBorrow({}, stmt->line, postEvents);
                addEdge(continueCleanup, continueTarget);
                const NodeId thenEntry = buildSequence(stmt->body, afterIf,
                                                       breakCleanup, continueCleanup);
                const NodeId elseEntry = stmt->elseBody.empty()
                    ? afterIf : buildSequence(stmt->elseBody, afterIf,
                                              breakCleanup, continueCleanup);
                if (prepared.hasShortCircuit && stmt->expr) {
                    const NodeId branch = addNode(prepared.statementEvents, stmt->line);
                    addEdge(branch, thenEntry);
                    addEdge(branch, elseEntry);
                    return buildExpr(stmt->expr.get(), branch, prepared.expressionEvents,
                                     prepared.borrowExpressionEvents);
                }
                const NodeId test = addNode(regular, stmt->line);
                addEdge(test, thenEntry);
                addEdge(test, elseEntry);
                static const ExprEventMap noOwnershipExprEvents{};
                if (stmt->expr && !prepared.borrowExpressionEvents.empty()) {
                    return buildExpr(stmt->expr.get(), test, noOwnershipExprEvents,
                                     prepared.borrowExpressionEvents);
                }
                return test;
            }
            case StmtKind::While: {
                const NodeId afterLoop = addNodeWithBorrow({}, stmt->line,
                                                            prepared.borrowStatementEvents);
                addEdge(afterLoop, next);
                // While-condition ownership events execute on every trip through the
                // header, including backedges. Split expression events out of the header
                // whenever the condition has short-circuiting, ownership effects, or
                // borrow accesses; otherwise Read/Move events in a consuming condition
                // were omitted from the CFG and a later iteration could reuse a moved owner.
                const bool lowerConditionEvents = stmt->expr &&
                    (prepared.hasShortCircuit || !prepared.expressionEvents.empty() ||
                     !prepared.borrowExpressionEvents.empty());
                const NodeId header = addNode(lowerConditionEvents ? prepared.statementEvents : regular,
                                              stmt->line);
                // `header` is the post-condition decision node. When expression events
                // are split into their own nodes, backedges must target the expression
                // entry, not this decision node, or ownership effects in the condition
                // would be executed only on the first iteration.
                const NodeId conditionEntry = lowerConditionEvents
                    ? buildExpr(stmt->expr.get(), header, prepared.expressionEvents,
                                prepared.borrowExpressionEvents)
                    : header;
                const auto cleanupEvents = prepared.borrowScopeExitEvents;
                const NodeId bodyFallthrough = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyFallthrough, conditionEntry);
                const NodeId bodyContinue = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyContinue, conditionEntry);
                const NodeId bodyBreak = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyBreak, afterLoop);
                const NodeId bodyEntry = buildSequence(stmt->body, bodyFallthrough, bodyBreak, bodyContinue);
                addEdge(header, bodyEntry);
                addEdge(header, afterLoop); // condition false
                return conditionEntry;
            }
            case StmtKind::For: {
                const NodeId afterLoop = addNodeWithBorrow({}, stmt->line,
                                                            prepared.borrowStatementEvents);
                addEdge(afterLoop, next);
                const NodeId header = addNode({}, stmt->line);
                const auto cleanupEvents = prepared.borrowScopeExitEvents;
                const NodeId bodyFallthrough = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyFallthrough, header);
                const NodeId bodyContinue = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyContinue, header);
                const NodeId bodyBreak = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyBreak, afterLoop);
                const NodeId bodyEntry = buildSequence(stmt->body, bodyFallthrough, bodyBreak, bodyContinue);
                const NodeId initNode = addNode(loopInitializers(trace), stmt->line);
                addBorrowEventsToNode(initNode, prepared.borrowIterationBeginEvents);
                addEdge(initNode, bodyEntry);
                addEdge(header, initNode);
                addEdge(header, afterLoop); // zero iterations / loop exhaustion
                const NodeId preheader = addNode(prepared.hasShortCircuit ? prepared.statementEvents : regular,
                                                 stmt->line);
                addEdge(preheader, header);
                if (prepared.hasShortCircuit) return buildExpressionRoots(prepared, preheader);
                return preheader;
            }
            case StmtKind::Guard: {
                const NodeId afterGuard = addNodeWithBorrow({}, stmt->line,
                                                             prepared.borrowStatementEvents);
                addEdge(afterGuard, next);
                const auto cleanupEvents = prepared.borrowScopeExitEvents;
                const NodeId bodyNormalCleanup = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyNormalCleanup, afterGuard);
                const NodeId bodyBreakCleanup = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyBreakCleanup, breakTarget);
                const NodeId bodyContinueCleanup = addNodeWithBorrow({}, stmt->line, cleanupEvents);
                addEdge(bodyContinueCleanup, continueTarget);
                const NodeId matched = addNode(conditional, stmt->line);
                addBorrowEventsToNode(matched, prepared.borrowConditionalEvents);
                const NodeId bodyEntry = buildStmt(stmt->guardBody.get(), bodyNormalCleanup,
                                                   bodyBreakCleanup, bodyContinueCleanup);
                addEdge(matched, bodyEntry);
                const NodeId test = addNode(prepared.hasShortCircuit ? prepared.statementEvents : regular,
                                            stmt->line);
                addEdge(test, matched); // tag/condition matched, body is entered
                addEdge(test, afterGuard); // mismatch bypass preserves the source
                static const ExprEventMap noOwnershipExprEvents{};
                if (stmt->guardCondition && !prepared.borrowExpressionEvents.empty()) {
                    return buildExpr(stmt->guardCondition.get(), test,
                        prepared.hasShortCircuit ? prepared.expressionEvents : noOwnershipExprEvents,
                        prepared.borrowExpressionEvents);
                }
                if (prepared.hasShortCircuit && stmt->guardCondition) {
                    return buildExpr(stmt->guardCondition.get(), test, prepared.expressionEvents,
                                     prepared.borrowExpressionEvents);
                }
                return test;
            }
            case StmtKind::UnsafeBlock: {
                const auto postEvents = joinBorrowEventLists(prepared.borrowScopeExitEvents,
                                                              prepared.borrowStatementEvents);
                const NodeId afterBlock = addNodeWithBorrow({}, stmt->line, postEvents);
                addEdge(afterBlock, next);
                // A lexical unsafe block still has a lexical lifetime. Explicit
                // loop exits must pass through its cleanup node instead of
                // bypassing End events for borrows created in the block.
                const NodeId breakCleanup = addNodeWithBorrow({}, stmt->line, postEvents);
                addEdge(breakCleanup, breakTarget);
                const NodeId continueCleanup = addNodeWithBorrow({}, stmt->line, postEvents);
                addEdge(continueCleanup, continueTarget);
                const NodeId bodyEntry = buildSequence(stmt->body, afterBlock,
                                                       breakCleanup, continueCleanup);
                const NodeId prefix = addNode(regular, stmt->line);
                addEdge(prefix, bodyEntry);
                return prefix;
            }
            default: {
                if (prepared.hasShortCircuit) {
                    const NodeId statementNode = addNodeWithBorrow(prepared.statementEvents, stmt->line,
                                                                    prepared.borrowStatementEvents);
                    addEdge(statementNode, next);
                    return buildExpressionRoots(prepared, statementNode);
                }
                const NodeId node = addNodeWithBorrow(regular, stmt->line,
                                                       prepared.borrowStatementEvents);
                addEdge(node, next);
                return node;
            }
        }
    };

    const NodeId exit = addNode({}, 0);
    const NodeId bodyEntry = buildSequence(fn.body, exit, noNode, noNode);
    const NodeId root = addNode({}, fn.line);
    addEdge(root, bodyEntry);
    graph.entry = root;

    const auto solved = lanner::sema::solveOwnershipCfg(graph, initialState.bindings);
    if (solved.violation) {
        const auto& violation = *solved.violation;
        const char* action = violation.event.kind == OwnershipTraceKind::Move ? "move" : "use";
        const std::string state = violation.missingState
            ? "not initialized on every reachable path"
            : (violation.observed == lanner::memory::OwnershipState::Moved
                ? "already moved" : "maybe moved on some path");
        const std::string displayPlace = violation.event.placePath.empty()
            ? violation.event.bindingName
            : violation.event.bindingName + "." + violation.event.placePath;
        throw std::runtime_error("'" + displayPlace + "' is " + state + " before line " +
            std::to_string(violation.event.line) + ", so it can't be used here");
    }
    if (!solved.converged) {
        throw std::runtime_error("internal error: ownership CFG dataflow did not converge for function '" +
                                 fn.name + "'");
    }

    const auto borrowSolved = lanner::sema::solveBorrowCfg(graph);
    if (borrowSolved.violation) {
        const auto& violation = *borrowSolved.violation;
        const char* operation = violation.event.kind == lanner::sema::BorrowCfgEventKind::Begin
            ? "begin a borrow" : violation.event.kind == lanner::sema::BorrowCfgEventKind::Move
                ? "move" : violation.event.kind == lanner::sema::BorrowCfgEventKind::ExclusiveAccess
                    ? "mutate" : "read";
        throw std::runtime_error(std::string("borrow CFG rejects ") + operation + " of '" +
            (violation.event.place.empty() ? violation.event.ownerName : violation.event.place) +
            "' because it conflicts with an active " +
            (violation.conflictingBorrow.mode == lanner::memory::BorrowMode::Exclusive
                ? "exclusive" : "shared") + " borrow of '" +
            violation.conflictingBorrow.place + "' at line " +
            std::to_string(violation.event.line));
    }
    if (!borrowSolved.converged) {
        throw std::runtime_error("internal error: borrow CFG dataflow did not converge for function '" +
                                 fn.name + "'");
    }
}

TypeChecker::FlowOutcomes TypeChecker::checkBlockFlow(
    const std::vector<std::unique_ptr<Stmt>>& body) {
    FlowOutcomes accumulated;
    bool active = true;

    for (const auto& statement : body) {
        if (!active) {
            throw std::runtime_error("Unreachable statement at line " +
                                     std::to_string(statement->line));
        }

        ++currentStmtSerial;
        FlowOutcomes statementFlow = checkStmtFlow(statement.get());
        // Attribute last-use End events to the statement whose successful
        // evaluation ends the loan, even though the structured checker has
        // restored its outer statement-trace context by this point.
        const Stmt* previousBorrowTraceStmt = currentBorrowTraceStmt;
        currentBorrowTraceStmt = statement.get();
        releaseBorrowsAtLastUse();
        currentBorrowTraceStmt = previousBorrowTraceStmt;

        FlowOutcomes terminalFlows;
        terminalFlows.returns = statementFlow.returns;
        terminalFlows.breaks = statementFlow.breaks;
        terminalFlows.continues = statementFlow.continues;
        mergeFlowOutcomes(accumulated, terminalFlows);

        active = statementFlow.fallsThrough;
        if (active && statementFlow.fallthrough) {
            restoreOwnership(*statementFlow.fallthrough);
        }
    }

    accumulated.fallsThrough = active;
    if (active) accumulated.fallthrough = snapshotOwnership();

    const auto restoreRepresentative = [&]() {
        if (accumulated.fallsThrough && accumulated.fallthrough) restoreOwnership(*accumulated.fallthrough);
        else if (accumulated.returns) restoreOwnership(*accumulated.returns);
        else if (accumulated.breaks) restoreOwnership(*accumulated.breaks);
        else if (accumulated.continues) restoreOwnership(*accumulated.continues);
    };
    restoreRepresentative();
    return accumulated;
}

bool TypeChecker::checkBlock(const std::vector<std::unique_ptr<Stmt>>& body) {
    const FlowOutcomes outcomes = checkBlockFlow(body);
    if (outcomes.fallsThrough) {
        if (outcomes.fallthrough) restoreOwnership(*outcomes.fallthrough);
        return false;
    }
    if (outcomes.returns) restoreOwnership(*outcomes.returns);
    else if (outcomes.breaks) restoreOwnership(*outcomes.breaks);
    else if (outcomes.continues) restoreOwnership(*outcomes.continues);
    return true;
}

std::unique_ptr<TypeNode> TypeChecker::inferExprType(const Expr* expr) {
    if (!expr) throw std::runtime_error("Type error: null expression");
    if (expr->checkedType) {
        // Cached types do not cache ownership facts: branch/loop joins may have
        // changed the state since this AST node was first typed.
        validateOwnershipRead(expr);
        return cloneType(expr->checkedType.get());
    }
    return checkExpr(expr, nullptr);
}

void TypeChecker::checkFunction(FunctionDecl& fn) {
    if (fn.isExtern) return;
    symbols.pushScope();
    auto savedReturn = std::move(currentReturnType);
    const int savedLoopDepth = loopDepth;
    const int savedUnsafeDepth = unsafeDepth;
    const std::string savedFunctionName = std::move(currentFunctionName);
    currentReturnType = cloneType(fn.returnType.get());
    currentFunctionName = fn.name;
    loopDepth = 0;
    unsafeDepth = fn.isUnsafe ? 1 : 0;
    currentStmtSerial = 0;
    lastUseByName.clear();
    ownershipTrace.clear();
    borrowTrace.clear();
    immediateOwnershipPlaces.clear();
    ownershipProjectionBaseDepth = 0;
    currentOwnershipTraceStmt = nullptr;
    currentBorrowTraceStmt = nullptr;
    OwnershipSnapshot initialOwnershipState;
    std::size_t useSerial = 0;
    collectBlockUses(fn.body, useSerial);

    try {
        for (auto& p : fn.params) {
            Symbol s;
            s.name = p.name;
            s.type = p.type.get();
            s.declaredLine = fn.line;
            s.isParameter = true;
            s.type->origin = lanner::memory::StorageOrigin{
                lanner::memory::StorageOriginKind::Parameter, p.name};
            symbols.declare(p.name, s);
            if (auto* inserted = symbols.currentScope()->resolveLocal(p.name)) {
                trackOwnershipBinding(inserted);
            }
        }
        initialOwnershipState = snapshotOwnership();

        const bool term = checkBlock(fn.body);
        if (!term && !isVoid(currentReturnType.get())) {
            throw std::runtime_error("Function '" + fn.name + "' may fall through without returning " +
                                     typeToString(currentReturnType.get()));
        }

        verifyFunctionOwnershipCfg(fn, initialOwnershipState);
        popCheckedScope();
        currentReturnType = std::move(savedReturn);
        currentFunctionName = std::move(savedFunctionName);
        loopDepth = savedLoopDepth;
        unsafeDepth = savedUnsafeDepth;
    } catch (...) {
        popCheckedScope();
        currentReturnType = std::move(savedReturn);
        currentFunctionName = std::move(savedFunctionName);
        loopDepth = savedLoopDepth;
        unsafeDepth = savedUnsafeDepth;
        throw;
    }
}

[[noreturn]] void TypeChecker::error(const Expr* expr, const std::string& message) const {
    const int line = expr ? expr->line : 0;
    const int column = expr ? expr->column : 1;
    throw std::runtime_error("Type error at " + std::to_string(line) + ":" +
                             std::to_string(column) + ": " + message);
}

bool TypeChecker::literalFits(const Expr* expr, const TypeNode* type) const {
    if (!expr || !type || expr->kind != ExprKind::IntLit || !isInteger(type)) return true;
    try {
        const std::uint64_t value = parseUnsignedLiteralText(expr->strValue);
        int bits = integerBits(type->name);
        if (type->name == "isize" || type->name == "usize") bits = pointerBits;
        if (isSignedInteger(type->name)) {
            if (bits >= 64) return true;
            const std::uint64_t max = (std::uint64_t{1} << (bits - 1)) - 1;
            return value <= max;
        }
        if (bits >= 64) return true;
        return value < (std::uint64_t{1} << bits);
    } catch (...) {
        return false;
    }
}

namespace {

std::string borrowRoot(const Expr* expr) {
    if (!expr) return {};
    if (expr->kind == ExprKind::Identifier) return expr->strValue;
    if (expr->kind == ExprKind::FieldAccess) return borrowRoot(expr->target.get());
    if (expr->kind == ExprKind::Index) return borrowRoot(expr->target.get());
    if (expr->kind == ExprKind::Slice) return borrowRoot(expr->target.get());
    return {};
}

std::optional<std::string> namedOwnershipPath(const Symbol* symbol, const Expr* expr) {
    if (!symbol || !symbol->type || !expr || symbol->bindingId == 0 ||
        symbol->type->isReference || symbol->type->name == "View" ||
        symbol->type->name == "EditView") {
        return std::nullopt;
    }
    const std::string place = borrowPlace(expr);
    if (place == symbol->name) return std::string{};
    const std::string rootPrefix = symbol->name + ".";
    if (place.compare(0, rootPrefix.size(), rootPrefix) != 0 ||
        place.find('[') != std::string::npos || place.find(':') != std::string::npos) {
        return std::nullopt;
    }
    return place.substr(rootPrefix.size());
}

class ProjectionBaseGuard {
public:
    explicit ProjectionBaseGuard(int& depth) : depth_(depth) { ++depth_; }
    ProjectionBaseGuard(const ProjectionBaseGuard&) = delete;
    ProjectionBaseGuard& operator=(const ProjectionBaseGuard&) = delete;
    ~ProjectionBaseGuard() { --depth_; }

private:
    int& depth_;
};

std::string borrowPlace(const Expr* expr) {
    if (!expr) return {};
    if (expr->kind == ExprKind::Identifier) return expr->strValue;
    if (expr->kind == ExprKind::FieldAccess) {
        auto base = borrowPlace(expr->target.get());
        return base.empty() ? expr->field : base + "." + expr->field;
    }
    if (expr->kind == ExprKind::Index) {
        auto base = borrowPlace(expr->target.get());
        // A literal index names one element, so distinct literals are disjoint. Dynamic indices are
        // conservatively the entire indexed projection.
        if (expr->args.size() == 1 && expr->args[0] && expr->args[0]->kind == ExprKind::IntLit) {
            return base + "[#" + expr->args[0]->strValue + "]";
        }
        return base.empty() ? "[]" : base + "[]";
    }
    if (expr->kind == ExprKind::Slice) {
        auto base = borrowPlace(expr->target.get());
        return base.empty() ? "[:]" : base + "[:]";
    }
    return {};
}

} // namespace

lanner::memory::StorageOrigin TypeChecker::inferOrigin(const Symbol* owner, const std::string& ownerName) {
    if (owner && owner->type && owner->type->origin.valid()) return owner->type->origin;
    lanner::memory::StorageOrigin origin;
    origin.kind = owner && owner->isParameter
        ? lanner::memory::StorageOriginKind::Parameter
        : lanner::memory::StorageOriginKind::Local;
    origin.binding = ownerName;
    return origin;
}

std::optional<lanner::memory::BorrowRecord> TypeChecker::registerBorrow(
    Symbol* owner, const TypeNode* borrowedType, const std::string& ownerName,
    const std::string& place, std::uint64_t borrowerTokenId) {
    if (!owner || ownerName.empty()) return std::nullopt;
    const bool exclusive = borrowedType &&
        (borrowedType->isMutable || borrowedType->name == "EditView");
    if (exclusive && owner->isConst) {
        throw std::runtime_error("cannot create a mutable borrow of const value '" + ownerName + "'");
    }

    lanner::memory::BorrowRecord record;
    record.mode = exclusive ? lanner::memory::BorrowMode::Exclusive
                            : lanner::memory::BorrowMode::Shared;
    record.origin = inferOrigin(owner, ownerName);
    record.ownerBinding = ownerName;
    record.place = place.empty() ? ownerName : place;
    record.ownerId = owner->bindingId;
    record.borrowerTokenId = borrowerTokenId;
    record.holderBindingId = borrowerTokenId;
    if (!lanner::memory::mayBeginBorrow(owner->memory, record.mode, record.place)) {
        if (exclusive) {
            throw std::runtime_error("cannot create a mutable borrow of '" + ownerName + "' while it is already borrowed");
        }
        throw std::runtime_error("cannot create a shared borrow of '" + ownerName + "' while it has a mutable borrow");
    }
    lanner::memory::beginBorrow(owner->memory, record);
    lanner::sema::BorrowCfgEvent event;
    event.kind = lanner::sema::BorrowCfgEventKind::Begin;
    event.record = record;
    event.ownerBindingId = record.ownerId;
    event.ownerName = record.ownerBinding;
    event.place = record.place;
    event.line = owner->declaredLine;
    if (currentBorrowTraceStmt) {
        event.line = currentBorrowTraceStmt->line;
        if (currentBorrowTraceStmt->kind == StmtKind::Guard &&
            !currentBorrowTraceStmt->takesPayload &&
            currentBorrowTraceStmt->guardCondition &&
            currentBorrowTraceStmt->guardCondition->kind == ExprKind::IsMatch) {
            event.conditionalOnMatch = true;
        }
        if (currentBorrowTraceStmt->kind == StmtKind::For) {
            event.loopIterationBegin = true;
        }
    }
    recordBorrowEvent(std::move(event));
    return record;
}

void TypeChecker::registerAggregateBorrowOrigins(Symbol* borrower, const TypeNode* aggregateType) {
    if (!borrower || !aggregateType || isView(aggregateType) || aggregateType->isReference) return;

    // A named aggregate can own one or more Views in its payload. TypeNode already
    // carries the storage origins; turn those facts into actual held borrow tokens
    // so mutators on the backing owners see the loans for the aggregate's lifetime.
    // One token per owner is enough for write exclusion at this level, and keeps a
    // field rebinding/reinitialization from accidentally multiplying identical loans.
    std::map<std::string, bool> originModes;
    if (aggregateType->nestedOriginsProjectionComplete) {
        for (const auto& projection : aggregateType->nestedOriginProjections) {
            if (!projection.origin.valid() || projection.origin.binding.empty()) continue;
            auto& exclusive = originModes[projection.origin.binding];
            exclusive = exclusive || projection.exclusive;
        }
    } else {
        // Opaque payload provenance no longer identifies the source field's mode.
        // Be conservative rather than silently weakening an embedded EditView.
        for (const auto& origin : aggregateType->nestedOrigins) {
            if (!origin.valid() || origin.binding.empty()) continue;
            originModes[origin.binding] = true;
        }
    }

    for (const auto& [ownerName, exclusive] : originModes) {
        const auto origin = std::find_if(aggregateType->nestedOrigins.begin(), aggregateType->nestedOrigins.end(),
            [&](const auto& item) { return item.binding == ownerName; });
        if (origin == aggregateType->nestedOrigins.end() ||
            origin->kind != lanner::memory::StorageOriginKind::Local) continue;
        Symbol* owner = symbols.resolve(ownerName);
        if (!owner || owner == borrower) continue;

        TypeNode borrowType;
        borrowType.name = exclusive ? "EditView" : "View";
        const auto record = registerBorrow(owner, &borrowType, ownerName, ownerName, borrower->bindingId);
        if (!record) continue;
        if (!borrower->memory.borrow) borrower->memory.borrow = *record;
        else borrower->memory.alternateBorrows.push_back(*record);
    }
}

void TypeChecker::releaseBorrow(Symbol* borrower, lanner::sema::BorrowEndReason reason) {
    if (!borrower || (!borrower->memory.borrow && borrower->memory.alternateBorrows.empty())) return;
    std::vector<lanner::memory::BorrowRecord> records;
    if (borrower->memory.borrow) records.push_back(*borrower->memory.borrow);
    records.insert(records.end(), borrower->memory.alternateBorrows.begin(),
                   borrower->memory.alternateBorrows.end());
    for (auto record : records) {
        if (record.holderBindingId == 0) record.holderBindingId = borrower->bindingId;
        lanner::sema::BorrowCfgEvent event;
        event.kind = lanner::sema::BorrowCfgEventKind::End;
        event.record = record;
        event.ownerBindingId = record.ownerId;
        event.ownerName = record.ownerBinding;
        event.place = record.place;
        event.line = borrower->declaredLine;
        event.endReason = reason;
        if (currentBorrowTraceStmt) event.line = currentBorrowTraceStmt->line;
        recordBorrowEvent(std::move(event));
        Symbol* owner = record.ownerId != 0 ? symbols.resolveBinding(record.ownerId)
                                            : symbols.resolve(record.ownerBinding);
        if (owner) lanner::memory::endBorrow(owner->memory, record);
    }
    borrower->memory.borrow.reset();
    borrower->memory.alternateBorrows.clear();
}

void TypeChecker::releaseBorrowsAtLastUse() {
    auto* scope = symbols.currentScope();
    if (!scope) return;

    struct HeldLoan {
        lanner::memory::BorrowRecord record;
        std::uint64_t holderBindingId = 0;
    };
    const auto effectiveHolder = [](const lanner::memory::BorrowRecord& record) {
        return record.holderBindingId != 0 ? record.holderBindingId : record.borrowerTokenId;
    };
    const auto sameLoanAtHolder = [&](const HeldLoan& a, const HeldLoan& b) {
        const auto& x = a.record;
        const auto& y = b.record;
        return x.mode == y.mode && x.origin.kind == y.origin.kind &&
               x.origin.binding == y.origin.binding && x.ownerBinding == y.ownerBinding &&
               x.place == y.place && x.ownerId == y.ownerId &&
               x.borrowerTokenId == y.borrowerTokenId &&
               a.holderBindingId == b.holderBindingId;
    };

    std::vector<Symbol*> toRelease;
    for (const auto& [name, sym] : scope->entries()) {
        const auto it = lastUseByName.find(name);
        if (it != lastUseByName.end() && it->second > currentStmtSerial) continue;

        // A binding may hold a loan only on one branch, or may have received
        // it by a move. The structured checker can therefore have forgotten a
        // token that is still active in the CFG. Reconstruct every token that
        // could have been held by this binding; holder-specific Ends are safe
        // on paths where that token was transferred elsewhere.
        std::vector<HeldLoan> historical;
        for (const auto& [traceStmt, events] : borrowTrace) {
            (void)traceStmt;
            for (const auto& event : events) {
                if (event.kind == lanner::sema::BorrowCfgEventKind::Begin) {
                    const auto holder = effectiveHolder(event.record);
                    if (holder == sym.bindingId) {
                        HeldLoan item{event.record, holder};
                        item.record.holderBindingId = holder;
                        if (std::none_of(historical.begin(), historical.end(), [&](const auto& prior) {
                                return sameLoanAtHolder(prior, item);
                            })) historical.push_back(std::move(item));
                    }
                } else if (event.kind == lanner::sema::BorrowCfgEventKind::Transfer &&
                           event.transferToBindingId == sym.bindingId) {
                    HeldLoan item{event.record, event.transferToBindingId};
                    item.record.holderBindingId = item.holderBindingId;
                    if (std::none_of(historical.begin(), historical.end(), [&](const auto& prior) {
                            return sameLoanAtHolder(prior, item);
                        })) historical.push_back(std::move(item));
                }
            }
        }
        if (sym.memory.borrow || !sym.memory.alternateBorrows.empty() || !historical.empty()) {
            toRelease.push_back(scope->resolveLocal(name));
        }
        for (const auto& item : historical) {
            lanner::sema::BorrowCfgEvent event;
            event.kind = lanner::sema::BorrowCfgEventKind::End;
            event.record = item.record;
            event.record.holderBindingId = item.holderBindingId;
            event.ownerBindingId = item.record.ownerId;
            event.ownerName = item.record.ownerBinding;
            event.place = item.record.place;
            event.line = currentBorrowTraceStmt ? currentBorrowTraceStmt->line : sym.declaredLine;
            event.endReason = lanner::sema::BorrowEndReason::LastUse;
            recordBorrowEvent(std::move(event));
        }
    }
    for (auto* borrower : toRelease) {
        if (borrower) releaseBorrow(borrower, lanner::sema::BorrowEndReason::LastUse);
    }
}

void TypeChecker::collectExprUses(const Expr* expr, std::size_t serial) {
    if (!expr) return;
    if (expr->kind == ExprKind::Identifier) {
        lastUseByName[expr->strValue] = serial;
    }
    collectExprUses(expr->left.get(), serial);
    collectExprUses(expr->right.get(), serial);
    collectExprUses(expr->callee.get(), serial);
    collectExprUses(expr->target.get(), serial);
    collectExprUses(expr->value.get(), serial);
    collectExprUses(expr->arena.get(), serial);
    for (const auto& arg : expr->args) collectExprUses(arg.get(), serial);
    for (const auto& field : expr->fields) collectExprUses(field.second.get(), serial);
}

void TypeChecker::collectStmtUses(const Stmt* stmt, std::size_t& serial) {
    if (!stmt) return;
    ++serial;
    // A plain identifier on the left side of a declaration/assignment is a definition,
    // not a use. Field/index lvalues still count their contained owner identifiers.
    if (!((stmt->kind == StmtKind::Assign || stmt->kind == StmtKind::ConstAssign) &&
          stmt->expr && stmt->expr->kind == ExprKind::Identifier)) {
        collectExprUses(stmt->expr.get(), serial);
    }
    if (stmt->kind == StmtKind::Assign && !stmt->declaredType && !stmt->assignTarget.empty()) {
        // A plain assignment to an existing name is a use of that name when it writes through a `&mut`
        // holder (`m = 2`): the holder's borrow must stay live up to the write. Declarations stay definitions.
        lastUseByName[stmt->assignTarget] = serial;
    }
    collectExprUses(stmt->assignValue.get(), serial);
    collectExprUses(stmt->iterable.get(), serial);
    collectExprUses(stmt->rangeEnd.get(), serial);
    collectExprUses(stmt->guardCondition.get(), serial);
    collectExprUses(stmt->comptimeValue.get(), serial);
    collectBlockUses(stmt->body, serial);
    collectBlockUses(stmt->elseBody, serial);
    collectStmtUses(stmt->guardBody.get(), serial);
}

void TypeChecker::collectBlockUses(const std::vector<std::unique_ptr<Stmt>>& body, std::size_t& serial) {
    for (const auto& stmt : body) collectStmtUses(stmt.get(), serial);
}




TypeChecker::OwnershipSnapshot TypeChecker::snapshotOwnership() {
    OwnershipSnapshot snapshot;
    std::set<std::uint64_t> visibleBindings;
    for (const Scope* scope = symbols.currentScope(); scope; scope = scope->parent()) {
        for (const auto& entry : scope->entries()) {
            const auto& sym = entry.second;
            if (sym.bindingId != 0) {
                visibleBindings.insert(sym.bindingId);
                snapshot.bindings[sym.bindingId] = sym.memory.ownership;
            }
        }
    }
    // Discard place facts for bindings that left scope, then mirror each
    // currently visible Symbol's direct root state into the shared map.
    for (auto it = immediateOwnershipPlaces.begin(); it != immediateOwnershipPlaces.end();) {
        if (visibleBindings.find(it->first.bindingId) == visibleBindings.end()) {
            it = immediateOwnershipPlaces.erase(it);
        } else {
            ++it;
        }
    }
    snapshot.places = immediateOwnershipPlaces;
    for (const auto& [bindingId, state] : snapshot.bindings) {
        snapshot.places[lanner::sema::OwnershipPlaceKey{bindingId, {}}] = state;
    }
    immediateOwnershipPlaces = snapshot.places;
    return snapshot;
}

void TypeChecker::restoreOwnership(const OwnershipSnapshot& snapshot) {
    for (const auto& [bindingId, state] : snapshot.bindings) {
        if (auto* sym = symbols.resolveBinding(bindingId)) sym->memory.ownership = state;
    }
    immediateOwnershipPlaces = snapshot.places;
    for (const auto& [bindingId, state] : snapshot.bindings) {
        immediateOwnershipPlaces[lanner::sema::OwnershipPlaceKey{bindingId, {}}] = state;
    }
}

void TypeChecker::popCheckedScope() {
    auto* scope = symbols.currentScope();
    if (scope) {
        struct ScopedLoan {
            lanner::memory::BorrowRecord record;
            std::uint64_t holderBindingId = 0;
        };
        const auto effectiveHolder = [](const lanner::memory::BorrowRecord& record) {
            return record.holderBindingId != 0 ? record.holderBindingId : record.borrowerTokenId;
        };
        const auto sameLoanAtHolder = [](const ScopedLoan& a, const ScopedLoan& b) {
            const auto& x = a.record;
            const auto& y = b.record;
            return x.mode == y.mode && x.origin.kind == y.origin.kind &&
                   x.origin.binding == y.origin.binding && x.ownerBinding == y.ownerBinding &&
                   x.place == y.place && x.ownerId == y.ownerId &&
                   x.borrowerTokenId == y.borrowerTokenId &&
                   a.holderBindingId == b.holderBindingId;
        };

        std::set<std::uint64_t> scopedBindingIds;
        for (const auto& [name, symbol] : scope->entries()) {
            (void)name;
            if (symbol.bindingId != 0) scopedBindingIds.insert(symbol.bindingId);
        }

        std::vector<ScopedLoan> historicalLocalLoans;
        const auto addHistorical = [&](lanner::memory::BorrowRecord record, std::uint64_t holder) {
            if (holder == 0 || !scopedBindingIds.count(holder)) return;
            record.holderBindingId = holder;
            ScopedLoan item{std::move(record), holder};
            if (std::none_of(historicalLocalLoans.begin(), historicalLocalLoans.end(),
                             [&](const auto& prior) { return sameLoanAtHolder(prior, item); })) {
                historicalLocalLoans.push_back(std::move(item));
            }
        };
        for (const auto& [traceStmt, events] : borrowTrace) {
            (void)traceStmt;
            for (const auto& event : events) {
                if (event.kind == lanner::sema::BorrowCfgEventKind::Begin) {
                    addHistorical(event.record, effectiveHolder(event.record));
                } else if (event.kind == lanner::sema::BorrowCfgEventKind::Transfer) {
                    addHistorical(event.record, event.transferToBindingId);
                }
            }
        }

        // Emit one lexical End for every token that could have been owned by a
        // binding in this scope. The End names its expected holder: after a move
        // to an outer binding it is a no-op on that path, while still cleaning
        // paths on which the original local retained the token.
        for (const auto& loan : historicalLocalLoans) {
            lanner::sema::BorrowCfgEvent event;
            event.kind = lanner::sema::BorrowCfgEventKind::End;
            event.record = loan.record;
            event.record.holderBindingId = loan.holderBindingId;
            event.ownerBindingId = loan.record.ownerId;
            event.ownerName = loan.record.ownerBinding;
            event.place = loan.record.place;
            event.line = currentBorrowTraceStmt ? currentBorrowTraceStmt->line : 0;
            event.endReason = lanner::sema::BorrowEndReason::ScopeExit;
            recordBorrowEvent(std::move(event));
        }

        std::vector<std::string> toRelease;
        for (const auto& [name, sym] : scope->entries()) {
            if (sym.memory.borrow || !sym.memory.alternateBorrows.empty()) toRelease.push_back(name);
        }
        for (const auto& name : toRelease) {
            if (auto* borrower = scope->resolveLocal(name)) {
                releaseBorrow(borrower, lanner::sema::BorrowEndReason::ScopeExit);
            }
        }
    }
    symbols.popScope();
}

std::unique_ptr<TypeNode> TypeChecker::checkExpr(const Expr* expr, const TypeNode* expected) {
    if (!expr) throw std::runtime_error("Type error: null expression");
    // checkExpr recurses once per AST node; without a bound, a deeply nested
    // expression overflows the C++ stack. The parser rejects nesting above
    // Parser::kMaxExprDepth, and this re-checks any AST that got here anyway.
    if (++exprCheckDepth > 4096) {
        throw std::runtime_error("Type error at " + std::to_string(expr->line) + ":" +
                                 std::to_string(expr->column) + ": expression nesting is too deep");
    }
    struct DepthRollback { int& d; ~DepthRollback() { --d; } } rollback{exprCheckDepth};

    auto finish = [&](std::unique_ptr<TypeNode> type) {
        auto* mutableExpr = const_cast<Expr*>(expr);
        mutableExpr->implicitOptionalWrap = false;
        if (expected && expected->isOptional && type && !type->isOptional) {
            auto payload = cloneType(expected);
            payload->isOptional = false;
            if (compatible(type.get(), payload.get())) {
                mutableExpr->implicitOptionalWrap = true;
                type = cloneType(expected);
            }
        }
        expr->checkedType = cloneType(type.get());
        return type;
    };

    switch (expr->kind) {
        case ExprKind::IntLit: {
            // Every integer literal must fit in 64 bits, whatever its context. An untyped initialiser or a range
            // start has no type to check the value against, so the value is validated here. Overflow throws.
            if (!literalFitsU64Text(expr->strValue)) {
                error(expr, "integer literal does not fit 64 bits");
            }
            // Atomic[T] stores exactly the payload T in memory. Allow the literal
            // shorthand `a: Atomic[u64] = 0` and preserve the contextual atomic type
            // on the expression for the backend.
            if (expected && isAtomic(expected) && expected->generics.size() == 1) {
                const auto* payload = expected->generics[0].get();
                if (!literalFits(expr, payload)) {
                    error(expr, "integer literal does not fit " + typeToString(payload));
                }
                return finish(cloneType(expected));
            }
            const bool intLitAdopted = expected && isInteger(expected);
            auto t = makeType(intLitAdopted ? expected->name : "i32");
            if (!intLitAdopted) t->isUntypedLiteral = true;
            if (expected && isInteger(expected) && !literalFits(expr, expected)) {
                error(expr, "integer literal does not fit " + typeToString(expected));
            }
            if (expected && !compatible(t.get(), expected)) {
                error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            }
            return finish(std::move(t));
        }
        case ExprKind::FloatLit: {
            const bool floatLitAdopted = expected && (expected->name == "f32" || expected->name == "f64");
            auto t = makeType(floatLitAdopted ? expected->name : "f64");
            if (!floatLitAdopted) t->isUntypedLiteral = true;
            if (expected && !compatible(t.get(), expected)) {
                error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            }
            return finish(std::move(t));
        }
        case ExprKind::StringLit: {
            auto t = makeType("string");
            if (expected && !compatible(t.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got string");
            return finish(std::move(t));
        }
        case ExprKind::BoolLit: {
            auto t = makeType("bool");
            if (expected && !compatible(t.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got bool");
            return finish(std::move(t));
        }
        case ExprKind::NoneLit: {
            if (expr->strValue == "null") {
                if (!expected || !expected->isRawPointer) error(expr, "'null' requires a raw-pointer expected type");
                return finish(cloneType(expected));
            }
            if (!expected || !expected->isOptional) error(expr, "'none' requires an optional expected type");
            return finish(cloneType(expected));
        }
        case ExprKind::Identifier: {
            Symbol* s = symbols.resolve(expr->strValue);
            if (!s) {
                auto fit = functions.find(expr->strValue);
                if (fit != functions.end()) {
                    auto fnType = makeType("fn");
                    fnType->isUnsafeFunction = fit->second->isUnsafe;
                    for (const auto& p : fit->second->params) fnType->generics.push_back(cloneType(p.type.get()));
                    fnType->generics.push_back(cloneType(fit->second->returnType.get()));
                    if (!expected || !compatible(fnType.get(), expected)) {
                        error(expr, "function '" + expr->strValue + "' can only be used as a compatible function-pointer value");
                    }
                    return finish(std::move(fnType));
                }
                error(expr, "unknown identifier '" + expr->strValue + "'");
            }
            if (s->isComptime) {
                // Comptime globals never populate Symbol::type (they aren't real
                // storage), so they must be typed from their ComptimeValue instead,
                // the same way a literal adapts to the expected context.
                std::unique_ptr<TypeNode> ct;
                if (std::holds_alternative<std::int64_t>(*s->comptimeValue)) {
                    const bool ctIntAdopted = expected && isInteger(expected);
                    ct = makeType(ctIntAdopted ? expected->name : "i32");
                    if (!ctIntAdopted) ct->isUntypedLiteral = true;
                } else if (std::holds_alternative<double>(*s->comptimeValue)) {
                    const bool ctFloatAdopted = expected && (expected->name == "f32" || expected->name == "f64");
                    ct = makeType(ctFloatAdopted ? expected->name : "f64");
                    if (!ctFloatAdopted) ct->isUntypedLiteral = true;
                } else if (std::holds_alternative<bool>(*s->comptimeValue)) {
                    ct = makeType("bool");
                } else {
                    ct = makeType("string");
                }
                if (expected && !compatible(ct.get(), expected)) {
                    error(expr, "expected " + typeToString(expected) + ", got " + typeToString(ct.get()));
                }
                return finish(std::move(ct));
            }
            recordOwnershipEvent(s, OwnershipTraceKind::Read, expr->line, expr);
            if (!s->type || !s->type->isRawPointer) {
                if (s->memory.isMoved()) error(expr, "'" + expr->strValue + "' was already moved, so it can't be used here");
                validateOwnershipRead(expr);
                const bool wholeBindingExclusiveBorrow = std::any_of(
                    s->memory.activeBorrows.begin(), s->memory.activeBorrows.end(),
                    [&](const lanner::memory::BorrowRecord& borrow) {
                        const bool wholeBinding = borrow.place.empty() || borrow.place == s->name;
                        const bool collectionProjection = borrow.place.size() > s->name.size() &&
                            borrow.place.compare(0, s->name.size(), s->name) == 0 &&
                            borrow.place[s->name.size()] == '[';
                        return borrow.mode == lanner::memory::BorrowMode::Exclusive &&
                               (wholeBinding || collectionProjection);
                    });
                if (wholeBindingExclusiveBorrow) {
                    // A whole-binding read conflicts with `&mut owner`, but a
                    // projected expression such as `owner.right[i]` must be
                    // checked against its actual place by FieldAccess/Index.
                    // Rejecting every root identifier here erased that
                    // projection context and incorrectly blocked disjoint
                    // sibling access while `&mut owner.left` was active.
                    error(expr, "cannot access '" + expr->strValue + "' while an exclusive borrow is active");
                }
            }
            auto t = cloneType(s->type);
            // References are transparent in value contexts. Keeping the reference
            // when no expected type is supplied preserves explicit reference assignment,
            // while arithmetic/returns/arguments naturally read the referenced value.
            if (expected && !expected->isReference && t->isReference) {
                auto valueType = cloneType(t.get());
                valueType->isReference = false;
                valueType->isMutable = false;
                valueType->origin = {};
                if (!isCopyType(valueType.get())) {
                    error(expr, "cannot read borrowed non-copy value as an owned value");
                }
                t = std::move(valueType);
            }
            if (expected && !compatible(t.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            return finish(std::move(t));
        }
        case ExprKind::UnaryOp: {
            // Unary numeric operators preserve the surrounding numeric context.
            // This is essential for typed literals such as `x: f32 = -0.9` and
            // `x: i64 = -918273645`: the operand must be checked against the
            // declared/expected type rather than first defaulting to i32/f64.
            if (expr->op == "*") {
                if (unsafeDepth <= 0) error(expr, "raw-pointer dereference requires an unsafe block");
                auto pointer = inferExprType(expr->value.get());
                if (!pointer->isRawPointer) error(expr, "unary '*' requires a raw pointer");
                if (pointer->name == "void") error(expr, "cannot dereference a void raw pointer");
                auto pointee = cloneType(pointer.get());
                pointee->isRawPointer = false;
                pointee->isMutable = false;
                if (expected && !compatible(pointee.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(pointee.get()));
                return finish(std::move(pointee));
            }
            auto inner = (((expr->op == "+" || expr->op == "-") && expected && isNumeric(expected)) ||
                          (expr->op == "~" && expected && isInteger(expected)))
                ? checkExpr(expr->value.get(), expected)
                : inferExprType(expr->value.get());
            if (expr->op == "&raw") {
                if (unsafeDepth <= 0) error(expr, "raw address creation requires an unsafe block");
                if (expr->value->kind != ExprKind::Identifier && expr->value->kind != ExprKind::FieldAccess && expr->value->kind != ExprKind::Index && expr->value->kind != ExprKind::UnaryOp) {
                    error(expr, "raw address creation requires an addressable value");
                }
                auto raw = cloneType(inner.get());
                raw->isReference = false;
                raw->isRawPointer = true;
                raw->isMutable = true;
                raw->origin = {};
                return finish(std::move(raw));
            }
            if (expr->op == "&" || expr->op == "&mut") {
                if (expr->value->kind != ExprKind::Identifier && expr->value->kind != ExprKind::FieldAccess && expr->value->kind != ExprKind::Index) {
                    error(expr, "reference creation requires an addressable value");
                }
                const std::string ownerName = borrowRoot(expr->value.get());
                if (ownerName.empty()) error(expr, "could not determine the owner of this reference");
                auto* owner = symbols.resolve(ownerName);
                if (!owner || owner->memory.isMoved()) error(expr, "cannot borrow an unknown or moved value");
                const bool mut = expr->op == "&mut";
                const auto mode = mut ? lanner::memory::BorrowMode::Exclusive : lanner::memory::BorrowMode::Shared;
                if (!lanner::memory::mayBeginBorrow(owner->memory, mode, borrowPlace(expr->value.get()))) {
                    error(expr, mut ? "can't take a mutable reference here: the value is already in use through another reference. Finish using that reference first."
                                    : "cannot create a shared reference while the value has a mutable borrow");
                }
                inner->isReference = true;
                inner->isMutable = mut;
                inner->origin = inferOrigin(owner, ownerName);
                if (expected && !compatible(inner.get(), expected)) {
                    error(expr, "expected " + typeToString(expected) + ", got " + typeToString(inner.get()));
                }
                return finish(std::move(inner));
            }
            if (expr->op == "+" || expr->op == "-") {
                if (!isNumeric(inner.get())) error(expr, "unary '" + expr->op + "' requires a numeric operand");
                if (expected && !compatible(inner.get(), expected)) {
                    error(expr, "expected " + typeToString(expected) + ", got " + typeToString(inner.get()));
                }
                return finish(std::move(inner));
            }
            if (expr->op == "!") {
                if (!isBoolean(inner.get())) error(expr, "'!' requires bool");
                return finish(makeType("bool"));
            }
            if (expr->op == "~") {
                if (!isInteger(inner.get())) error(expr, "'~' requires an integer operand");
                if (expected && !compatible(inner.get(), expected)) {
                    error(expr, "expected " + typeToString(expected) + ", got " + typeToString(inner.get()));
                }
                return finish(std::move(inner));
            }
            error(expr, "unknown unary operator '" + expr->op + "'");
        }
        case ExprKind::BinaryOp: {
            auto t = checkBinaryOp(expr, expected);
            if (expected && !compatible(t.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            return finish(std::move(t));
        }
        case ExprKind::Reference: {
            auto inner = inferExprType(expr->value.get());
            inner->isReference = true;
            return finish(std::move(inner));
        }
        case ExprKind::ArenaAlloc: {
            auto value = inferExprType(expr->value.get());
            if (!value->isArray || value->fixedArraySize) {
                error(expr, "'in arena' currently requires a dynamic array literal such as []T in arena");
            }
            if (expr->arena->kind != ExprKind::Identifier) error(expr, "arena target of 'in' must be a simple variable");
            auto arenaExprType = inferExprType(expr->arena.get());
            Symbol* arena = symbols.resolve(expr->arena->strValue);
            if (!arena || !arena->type || arena->type->name != "Arena" || !arenaExprType || arenaExprType->name != "Arena") {
                error(expr, "'" + expr->arena->strValue + "' is not an Arena");
            }
            if (arena->memory.isMoved()) error(expr, "cannot allocate from moved Arena '" + expr->arena->strValue + "'");
            // An arena-backed value inherits the arena binding's lifetime. A function
            // parameter can legally carry the result across the callee boundary because
            // the caller owns the region; a function-local Arena cannot escape. Encode the
            // former as a parameter origin so the general short-lived-origin machinery
            // does not mistake it for a local region.
            const auto arenaOriginKind = arena->isParameter
                ? lanner::memory::StorageOriginKind::Parameter
                : lanner::memory::StorageOriginKind::Arena;
            value->origin = lanner::memory::StorageOrigin{arenaOriginKind, expr->arena->strValue};
            mergeNestedOrigins(value.get(), expr->value->checkedType.get());
            if (expected && !compatible(value.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(value.get()));
            return finish(std::move(value));
        }
        case ExprKind::ArrayLit: {
            std::unique_ptr<TypeNode> t;

            // An expected fixed-array type supplies the element type directly. This must
            // happen before checking elements so an owning identifier is moved exactly
            // once, rather than first being inferred and then checked a second time.
            std::unique_ptr<TypeNode> elementType;
            std::unique_ptr<TypeNode> expectedArray;
            if (expected && expected->isOptional) {
                expectedArray = cloneType(expected);
                expectedArray->isOptional = false;
            } else if (expected) {
                expectedArray = cloneType(expected);
            }

            if (expectedArray && expectedArray->isArray && expectedArray->fixedArraySize) {
                if (expr->args.size() != *expectedArray->fixedArraySize) {
                    error(expr, "array literal has " + std::to_string(expr->args.size()) +
                                " elements but " + std::to_string(*expectedArray->fixedArraySize) + " were required");
                }
                elementType = cloneType(expectedArray.get());
                elementType->isArray = false;
                elementType->fixedArraySize.reset();
                elementType->isOptional = false;
                elementType->origin = {};
                elementType->isReference = false;
                elementType->isMutable = false;
                t = std::move(expectedArray);
            } else if (expectedArray && expectedArray->isArray && expr->elementTypeName.empty()) {
                // A dynamic array literal adopts the declared element type, so literal elements
                // take it: `b: []u8 = [1, 2, 3]` is a []u8, exactly like a fixed-array literal.
                elementType = cloneType(expectedArray.get());
                elementType->isArray = false;
                elementType->fixedArraySize.reset();
                elementType->isOptional = false;
                elementType->origin = {};
                elementType->isReference = false;
                elementType->isMutable = false;
                t = std::move(expectedArray);
            } else {
                if (!expr->elementTypeName.empty()) {
                    t = makeType(expr->elementTypeName, true);
                    validateType(t.get(), expr->line);
                } else {
                    if (expr->args.empty()) error(expr, "cannot infer the element type of an empty array");
                    auto el = inferExprType(expr->args.front().get());
                    el->isArray = true;
                    t = std::move(el);
                }
                elementType = cloneType(t.get());
                elementType->isArray = false;
                elementType->fixedArraySize.reset();
                elementType->isOptional = false;
                elementType->origin = {};
                elementType->isReference = false;
                elementType->isMutable = false;
            }

            // Constructing an owning aggregate consumes an owned identifier, just like
            // passing it to an owning function parameter.
            for (const auto& arg : expr->args) {
                auto argType = checkExpr(arg.get(), elementType.get());
                mergeNestedOrigins(t.get(), argType.get());
                rejectBorrowedOwnerProjection(arg.get(), elementType.get(), "array literal");
                if (arg->kind == ExprKind::Identifier && !isCopyType(elementType.get())) {
                    if (auto* source = symbols.resolve(arg->strValue)) {
                        rejectMoveWhileBorrowed(source, arg.get(), "array literal");
                        markOwnershipMoved(source, arg.get());
                    }
                }
            }

            if (expected && !compatible(t.get(), expected)) {
                error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            }
            return finish(std::move(t));
        }
        case ExprKind::StructLit: {
            auto t = checkStructLiteral(expr);
            if (expected && !compatible(t.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            return finish(std::move(t));
        }
        case ExprKind::FieldAccess: {
            std::unique_ptr<TypeNode> t;
            {
                ProjectionBaseGuard projectionBase(ownershipProjectionBaseDepth);
                t = checkFieldAccess(expr);
            }
            validateOwnershipRead(expr);
            const std::string projectedRoot = borrowRoot(expr);
            const std::string projectedPlace = borrowPlace(expr);
            if (!projectedRoot.empty() && projectedPlace.find('.') != std::string::npos &&
                projectedPlace.find('[') == std::string::npos &&
                projectedPlace.find(':') == std::string::npos) {
                if (auto* owner = symbols.resolve(projectedRoot)) {
                    recordOwnershipEvent(owner, OwnershipTraceKind::Read, expr->line, expr);
                }
            }
            // Provenance needs to follow a field only when that field can itself
            // carry a borrow/region dependency. Avoid re-resolving nominal enum/struct
            // qualified constants such as `Color.White`, whose target is a type name.
            if (isView(t.get()) || t->isReference || requiresOwnershipTransfer(t.get())) {
                const bool qualifiedTypeConstant =
                    expr->target && expr->target->kind == ExprKind::Identifier &&
                    !symbols.resolve(expr->target->strValue) &&
                    (structs.count(expr->target->strValue) || enums.count(expr->target->strValue));
                if (!qualifiedTypeConstant) {
                    auto target = inferExprType(expr->target.get());
                    projectNestedOrigins(t.get(), target.get(), expr->field);
                }
            }
            if (expected && !compatible(t.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            return finish(std::move(t));
        }
        case ExprKind::Call:
            return finish(checkCall(expr, expected));
        case ExprKind::OkLit:
        case ExprKind::ErrLit:
            return finish(checkResultLiteral(expr, expected));
        case ExprKind::IsMatch:
            return finish(checkIsMatch(expr));
        case ExprKind::Cast: {
            auto t = checkCast(expr);
            if (expected && !compatible(t.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(t.get()));
            return finish(std::move(t));
        }
        case ExprKind::Slice: {
            auto target = inferExprType(expr->target.get());
            if (!target->isArray && !isView(target.get())) {
                error(expr, "slicing requires an array or View");
            }

            std::unique_ptr<TypeNode> element;
            lanner::memory::StorageOrigin sourceOrigin = target->origin;
            if (target->isArray) {
                element = cloneType(target.get());
                element->isArray = false;
                element->fixedArraySize.reset();
                element->origin = {};
                element->isReference = false;
                element->isMutable = false;
                if (expr->target->kind == ExprKind::Identifier) {
                    if (auto* source = symbols.resolve(expr->target->strValue)) sourceOrigin = inferOrigin(source, expr->target->strValue);
                }
            } else {
                element = cloneType(target->generics.at(0).get());
                element->origin = {};
                sourceOrigin = target->origin;
            }

            const auto checkBound = [&](const Expr* bound, std::uint64_t limit, const char* label) {
                if (!bound || bound->kind != ExprKind::IntLit) return;
                try {
                    const auto value = parseUnsignedLiteralText(bound->strValue);
                    if (value > limit) error(bound, std::string(label) + " bound is outside the source range");
                } catch (const std::exception&) {
                    error(bound, "invalid slice bound");
                }
            };

            // Slice bounds are full expressions, not just optional integer literals.
            // Type-check them here so nested expressions such as `a[0:a.len()]`
            // carry semantic types into later code generation.
            auto boundType = makeType("usize");
            if (!expr->args.empty() && expr->args[0]) checkExpr(expr->args[0].get(), boundType.get());
            if (expr->args.size() > 1 && expr->args[1]) checkExpr(expr->args[1].get(), boundType.get());

            if (target->fixedArraySize) {
                const std::uint64_t limit = *target->fixedArraySize;
                if (!expr->args.empty()) checkBound(expr->args[0].get(), limit, "slice lower");
                if (expr->args.size() > 1) checkBound(expr->args[1].get(), limit, "slice upper");
                if (expr->args.size() == 2 && expr->args[0] && expr->args[1] &&
                    expr->args[0]->kind == ExprKind::IntLit && expr->args[1]->kind == ExprKind::IntLit) {
                    const auto lo = parseUnsignedLiteralText(expr->args[0]->strValue);
                    const auto hi = parseUnsignedLiteralText(expr->args[1]->strValue);
                    if (lo > hi) error(expr, "slice lower bound exceeds upper bound");
                }
            }

            bool mutableView = false;
            if (isView(target.get()) && target->name == "EditView") mutableView = true;
            if (expected && expected->name == "EditView") mutableView = true;
            auto view = makeType(mutableView ? "EditView" : "View");
            view->generics.push_back(std::move(element));
            if (!sourceOrigin.valid()) {
                const auto ownerName = borrowRoot(expr->target.get());
                if (!ownerName.empty()) {
                    if (auto* owner = symbols.resolve(ownerName)) sourceOrigin = inferOrigin(owner, ownerName);
                }
            }
            view->origin = sourceOrigin;
            return finish(std::move(view));
        }

        case ExprKind::Index: {
            auto source = inferExprType(expr->target.get());
            auto target = cloneType(source.get());
            if (source->isRawPointer) {
                if (unsafeDepth <= 0) error(expr, "raw pointer indexing requires an unsafe block");
                if (source->name == "void") error(expr, "cannot index a void raw pointer");
                if (expr->args.size() != 1) error(expr, "raw pointer indexing requires one index");
                auto index = inferExprType(expr->args[0].get());
                if (!isInteger(index.get())) error(expr, "raw pointer index must be an integer");
                target->isRawPointer = false;
                target->isMutable = false;
                target->origin = {};
                if (expected && !compatible(target.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(target.get()));
                return finish(std::move(target));
            }
            if (source->name == "string" && !source->isArray && !source->isReference) {
                auto index = inferExprType(expr->args.at(0).get());
                if (!isInteger(index.get())) error(expr, "string index must be an integer");
                target = makeType("u8");
                if (expected && !compatible(target.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got u8");
                return finish(std::move(target));
            }
            if (!source->isArray && !isView(source.get())) error(expr, "indexing requires an array, View, or string");
            // Indexing through a reference borrows the container, but the element
            // expression is a value by default. The element should not retain the
            // container's reference qualifier.
            if (source->isReference) {
                target->isReference = false;
                target->isMutable = false;
                target->origin = {};
            }
            auto index = inferExprType(expr->args.at(0).get());
            if (!isInteger(index.get())) error(expr, "array index must be an integer");
            if (source->fixedArraySize && expr->args[0]->kind == ExprKind::IntLit) {
                const auto idx = parseUnsignedLiteralText(expr->args[0]->strValue);
                if (idx >= *source->fixedArraySize) error(expr, "fixed-array index is out of bounds");
            }
            if (isView(source.get())) target = cloneType(source->generics.at(0).get());
            else {
                target->isArray = false;
                target->fixedArraySize.reset();
                target->origin = {};
            }
            // Preserve provenance captured by an aggregate when the extracted
            // element can itself carry that dependency onward. Scalar values are
            // independent copies, while views/references and non-copy aggregates
            // retain the conservative nested provenance.
            if (isView(target.get()) || target->isReference || requiresOwnershipTransfer(target.get())) {
                for (const auto& origin : source->nestedOrigins) rememberOrigin(target->nestedOrigins, origin);
            }
            if (expected && !compatible(target.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(target.get()));
            return finish(std::move(target));
        }
    }

    throw std::runtime_error("Unreachable expression kind");
}

// Teaching diagnostic: `total = 0` is an i32, and a later i64 value cannot combine with it. Name the
// starting value and show the declaration that fixes it, instead of a bare "expected i32, got i64".
void TypeChecker::teachLiteralDefault(const std::string& name, const TypeNode* target, const Expr* value) {
    if (!target || !isInteger(target) || name.empty()) return;
    const Symbol* sym = symbols.resolve(name);
    if (!sym || !sym->literalDefault) return;
    auto valueType = inferExprType(value);
    if (!valueType || !isInteger(valueType.get()) || valueType->name == target->name) return;
    error(value, "'" + name + "' has type " + target->name + " only because its starting value has no type, so it can't be used together with a value of type " +
                 valueType->name + ". Declare its type when you create it, for example `" + name + ": " +
                 valueType->name + " = 0`.");
}

std::unique_ptr<TypeNode> TypeChecker::checkBinaryOp(const Expr* expr, const TypeNode* expected) {
    const std::string& op = expr->op;
    const bool expectedNumeric = expected && isNumeric(expected);
    const bool arithmeticLike = op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
                                op == "|" || op == "&" || op == "^" || op == "<<" || op == ">>";
    // Lanner 4.0.0: a numeric literal on the LEFT adopts the type of a non-literal right operand
    // (`48 + digit % 10`, `1 << n`), exactly like a literal on the right already adopted the left's.
    const auto isNumericLiteral = [](const Expr* e) {
        while (e && e->kind == ExprKind::UnaryOp && (e->op == "-" || e->op == "+")) e = e->value.get();
        return e && (e->kind == ExprKind::IntLit || e->kind == ExprKind::FloatLit);
    };
    std::unique_ptr<TypeNode> left;
    std::unique_ptr<TypeNode> right;
    if (!(arithmeticLike && expectedNumeric) && op != "&&" && op != "||" &&
        isNumericLiteral(expr->left.get()) && !isNumericLiteral(expr->right.get())) {
        right = inferExprType(expr->right.get());
        if (isNumeric(right.get()) && !right->isRawPointer) {
            left = checkExpr(expr->left.get(), right.get());
        } else {
            right.reset();
        }
    }
    if (!left) {
        left = arithmeticLike && expectedNumeric ? checkExpr(expr->left.get(), expected)
                                                 : inferExprType(expr->left.get());
    }

    // A logical RHS is conditionally evaluated. Type-check it from the state
    // after the left operand, then merge its effects with the short-circuit path.
    // Literal left operands let us eliminate an unreachable RHS conservatively.
    const bool logicalShortCircuit = op == "&&" || op == "||";
    const std::optional<OwnershipSnapshot> afterLeft = logicalShortCircuit
        ? std::optional<OwnershipSnapshot>(snapshotOwnership()) : std::nullopt;

    if (left->isRawPointer && (op == "+" || op == "-")) {
        if (unsafeDepth <= 0) error(expr, "raw pointer arithmetic requires an unsafe block");
        auto pointerOffset = inferExprType(expr->right.get());
        if (isInteger(pointerOffset.get())) return cloneType(left.get());
        error(expr, "raw pointer arithmetic requires an integer offset");
    }
    if (left->isRawPointer && (op == "+") ) {
        auto pointerOffset = inferExprType(expr->right.get());
        if (isInteger(pointerOffset.get())) return cloneType(left.get());
    }
    if (left && isInteger(left.get()) && expr->left->kind == ExprKind::Identifier) {
        teachLiteralDefault(expr->left->strValue, left.get(), expr->right.get());
    }
    if ((op == "+") && isInteger(left.get()) && !right) {
        // Type the right operand once, in the left operand's context, so literal-only
        // subtrees such as (17 % 3) adopt the left type instead of defaulting to i32.
        // Probing it context-free here used to commit an i32 and break `a + ((17 % 3) * a)`.
        right = checkExpr(expr->right.get(), left.get());
        if (right->isRawPointer) {
            if (unsafeDepth <= 0) error(expr, "raw pointer arithmetic requires an unsafe block");
            return cloneType(right.get());
        }
    }
    if (!right) right = checkExpr(expr->right.get(), left.get());

    if (logicalShortCircuit && afterLeft) {
        const OwnershipSnapshot afterRight = snapshotOwnership();
        const bool constantLeft = expr->left && expr->left->kind == ExprKind::BoolLit;
        const bool leftValue = constantLeft && expr->left->strValue == "true";
        const bool rhsAlwaysEvaluated = constantLeft &&
            ((op == "&&" && leftValue) || (op == "||" && !leftValue));
        const bool rhsNeverEvaluated = constantLeft && !rhsAlwaysEvaluated;
        if (rhsNeverEvaluated) {
            restoreOwnership(*afterLeft);
        } else if (rhsAlwaysEvaluated) {
            restoreOwnership(afterRight);
        } else {
            restoreOwnership(joinOwnershipSnapshots(*afterLeft, afterRight));
        }
    }

    if (op == "&&" || op == "||") {
        if (!isBoolean(left.get()) || !isBoolean(right.get())) error(expr, "logical operators require bool operands");
        return makeType("bool");
    }

    if (op == "==" || op == "!=") {
        if (!compatible(left.get(), right.get()) && !compatible(right.get(), left.get())) {
            error(expr, "comparison operands have incompatible types");
        }
        return makeType("bool");
    }

    if (op == "<" || op == ">" || op == "<=" || op == ">=") {
        if (left->isRawPointer && right->isRawPointer && typesEqual(left.get(), right.get())) {
            if (unsafeDepth <= 0) error(expr, "raw pointer ordering comparison requires an unsafe block");
            return makeType("bool");
        }
        if (!isNumeric(left.get()) || !isNumeric(right.get()) || !typesEqual(left.get(), right.get())) {
            error(expr, "ordering comparison requires two values of the same numeric type");
        }
        return makeType("bool");
    }

    if (op == "|" || op == "&" || op == "^" || op == "<<" || op == ">>" || op == "%") {
        if (!isInteger(left.get()) || !isInteger(right.get()) || !typesEqual(left.get(), right.get())) {
            error(expr, "bitwise/shift/modulo operators require integer operands of the same type");
        }
        return cloneType(left.get());
    }

    if (op == "+" || op == "-" || op == "*" || op == "/") {
        if (!isNumeric(left.get()) || !isNumeric(right.get()) || !typesEqual(left.get(), right.get())) {
            error(expr, "arithmetic operands must have the same numeric type");
        }
        return cloneType(left.get());
    }

    error(expr, "unknown binary operator '" + op + "'");
}

std::unique_ptr<TypeNode> TypeChecker::checkCall(const Expr* expr, const TypeNode* expected) {
    // Small, explicit runtime surface used by the standard library and bootstrap
    // compiler. These are compiler-known primitives, not magic overload resolution.
    if (expr->callee->kind == ExprKind::Identifier) {
        const std::string& name = expr->callee->strValue;
        if (name == "allocAligned") {
            if (expr->args.size() != 2) error(expr, "allocAligned() takes byte-count and alignment");
            checkExpr(expr->args[0].get(), makeType("usize").get());
            checkExpr(expr->args[1].get(), makeType("usize").get());
            auto r = makeType("u8"); r->isRawPointer = true; r->isMutable = true;
            return r;
        }
        if (name == "deallocAligned") {
            if (expr->args.size() != 1) error(expr, "deallocAligned() takes exactly one pointer argument");
            auto p = makeType("u8"); p->isRawPointer = true; p->isMutable = true;
            checkExpr(expr->args[0].get(), p.get());
            return makeType("void");
        }
        if (name == "sizeOf" || name == "alignOf") {
            if (expr->args.size() != 1) error(expr, name + "() takes exactly one value whose type is inspected");
            auto t = inferExprType(expr->args[0].get());
            if (isVoid(t.get())) error(expr, name + "() cannot inspect void");
            return makeType("usize");
        }
        if (name == "offsetOf") {
            if (expr->args.size() != 2 || expr->args[1]->kind != ExprKind::StringLit) error(expr, "offsetOf() takes a struct value and a field-name string");
            auto t = inferExprType(expr->args[0].get());
            if (t->isReference) t->isReference = false;
            if (t->isArray || !structs.count(t->name)) error(expr, "offsetOf() requires a struct value");
            const auto fieldName = expr->args[1]->strValue;
            bool found = false;
            for (const auto& f : structs.at(t->name)->fields) if (f.name == fieldName) { found = true; break; }
            if (!found) error(expr, "struct '" + t->name + "' has no field '" + fieldName + "'");
            return makeType("usize");
        }
        if (name == "alloc") {
            if (expr->args.size() != 1) error(expr, "alloc() takes exactly one byte-count argument");
            checkExpr(expr->args[0].get(), makeType("usize").get());
            auto r = makeType("u8"); r->isRawPointer = true; r->isMutable = true;
            return r;
        }
        if (name == "realloc") {
            if (expr->args.size() != 2) error(expr, "realloc() takes pointer and byte-count arguments");
            auto p = makeType("u8"); p->isRawPointer = true; p->isMutable = true;
            checkExpr(expr->args[0].get(), p.get());
            checkExpr(expr->args[1].get(), makeType("usize").get());
            auto r = makeType("u8"); r->isRawPointer = true; r->isMutable = true;
            return r;
        }
        if (name == "ptrDiff") {
            if (expr->args.size() != 2) error(expr, "ptrDiff() takes two raw pointers");
            auto a = inferExprType(expr->args[0].get());
            auto b = inferExprType(expr->args[1].get());
            if (!a->isRawPointer || !b->isRawPointer || !typesEqual(a.get(), b.get())) {
                error(expr, "ptrDiff() requires two raw pointers of the same pointee type");
            }
            if (unsafeDepth <= 0) error(expr, "ptrDiff() requires an unsafe block");
            return makeType("isize");
        }
        if (name == "stackAlloc") {
            if (unsafeDepth <= 0) error(expr, "stackAlloc() requires an unsafe block");
            if (expr->args.size() < 1 || expr->args.size() > 2) error(expr, "stackAlloc() takes a byte count and optional constant alignment");
            checkExpr(expr->args[0].get(), makeType("usize").get());
            if (expr->args.size() == 2) {
                if (expr->args[1]->kind != ExprKind::IntLit) error(expr, "stackAlloc() alignment must be an integer literal");
                const auto alignment = parseUnsignedLiteralText(expr->args[1]->strValue);
                if (alignment == 0 || (alignment & (alignment - 1)) != 0) error(expr, "stackAlloc() alignment must be a positive power of two");
            }
            auto r = makeType("u8"); r->isRawPointer = true; r->isMutable = true;
            return r;
        }
        if (name == "assume") {
            if (expr->args.size() != 1) error(expr, "assume() takes exactly one bool condition");
            checkExpr(expr->args[0].get(), makeType("bool").get());
            return makeType("void");
        }
        if (name == "trap") {
            if (!expr->args.empty()) error(expr, "trap() takes no arguments");
            return makeType("void");
        }
        if (name == "dealloc") {
            if (expr->args.size() != 1) error(expr, "dealloc() takes exactly one pointer argument");
            auto p = makeType("u8"); p->isRawPointer = true; p->isMutable = true;
            checkExpr(expr->args[0].get(), p.get());
            auto r = makeType("void");
            return r;
        }
        if (name == "volatileLoad") {
            if (expr->args.size() != 1) error(expr, "volatileLoad() takes exactly one raw pointer");
            auto p = inferExprType(expr->args[0].get());
            if (!p->isRawPointer) error(expr, "volatileLoad() requires a raw pointer");
            auto r = cloneType(p.get()); r->isRawPointer = false; r->isMutable = false;
            return r;
        }
        if (name == "volatileStore") {
            if (expr->args.size() != 2) error(expr, "volatileStore() takes pointer and value arguments");
            auto p = inferExprType(expr->args[0].get());
            if (!p->isRawPointer || !p->isMutable) error(expr, "volatileStore() requires a mutable raw pointer");
            auto r = cloneType(p.get()); r->isRawPointer = false; r->isMutable = false;
            checkExpr(expr->args[1].get(), r.get());
            return makeType("void");
        }
        if (name == "unalignedLoad") {
            if (expr->args.size() != 1) error(expr, "unalignedLoad() takes exactly one raw pointer");
            auto p = inferExprType(expr->args[0].get());
            if (!p->isRawPointer || p->name == "void") error(expr, "unalignedLoad() requires a non-void raw pointer");
            auto r = cloneType(p.get()); r->isRawPointer = false; r->isMutable = false;
            return r;
        }
        if (name == "unalignedStore") {
            if (expr->args.size() != 2) error(expr, "unalignedStore() takes pointer and value arguments");
            auto p = inferExprType(expr->args[0].get());
            if (!p->isRawPointer || !p->isMutable || p->name == "void") error(expr, "unalignedStore() requires a mutable non-void raw pointer");
            auto r = cloneType(p.get()); r->isRawPointer = false; r->isMutable = false;
            checkExpr(expr->args[1].get(), r.get());
            return makeType("void");
        }
        if (name == "memset") {
            if (expr->args.size() != 3) error(expr, "memset() takes pointer, byte, and size");
            auto p = makeType("u8"); p->isRawPointer = true; p->isMutable = true;
            checkExpr(expr->args[0].get(), p.get()); checkExpr(expr->args[1].get(), makeType("u8").get()); checkExpr(expr->args[2].get(), makeType("usize").get());
            return cloneType(p.get());
        }
        if (name == "memcpy") {
            if (expr->args.size() != 3) error(expr, "memcpy() takes destination, source, and size");
            auto dp = makeType("u8"); dp->isRawPointer = true; dp->isMutable = true;
            auto sp = makeType("u8"); sp->isRawPointer = true; sp->isMutable = false;
            checkExpr(expr->args[0].get(), dp.get()); checkExpr(expr->args[1].get(), sp.get()); checkExpr(expr->args[2].get(), makeType("usize").get());
            return cloneType(dp.get());
        }
        if (name == "memmove") {
            if (expr->args.size() != 3) error(expr, "memmove() takes destination, source, and size");
            auto dp = makeType("u8"); dp->isRawPointer = true; dp->isMutable = true;
            auto sp = makeType("u8"); sp->isRawPointer = true; dp->isMutable = true;
            checkExpr(expr->args[0].get(), dp.get()); checkExpr(expr->args[1].get(), sp.get()); checkExpr(expr->args[2].get(), makeType("usize").get());
            return cloneType(dp.get());
        }
        if (name == "memcmp") {
            if (expr->args.size() != 3) error(expr, "memcmp() takes two pointers and a size");
            auto dp = makeType("u8"); dp->isRawPointer = true; dp->isMutable = false;
            checkExpr(expr->args[0].get(), dp.get()); checkExpr(expr->args[1].get(), dp.get()); checkExpr(expr->args[2].get(), makeType("usize").get());
            return makeType("i32");
        }
        if (name == "atomicFence") {
            if (expr->args.size() != 1 || expr->args[0]->kind != ExprKind::StringLit) {
                error(expr, "atomicFence() requires one memory-order string literal");
            }
            const auto& order = expr->args[0]->strValue;
            if (order != "relaxed" && order != "acquire" && order != "release" && order != "acq_rel" && order != "seq_cst") {
                error(expr, "invalid atomic memory order '" + order + "'");
            }
            return makeType("void");
        }
        if (name == "compilerFence") {
            if (!expr->args.empty()) error(expr, "compilerFence() takes no arguments");
            return makeType("void");
        }
        if (name == "unreachable") {
            if (!expr->args.empty()) error(expr, "unreachable() takes no arguments");
            return makeType("void");
        }
        if (name == "asm" || name == "asmI64" || name == "asmI32" || name == "asmPtr") {
            if (expr->args.size() < 2) error(expr, "asm() requires template and constraint strings");
            checkExpr(expr->args[0].get(), makeType("string").get()); checkExpr(expr->args[1].get(), makeType("string").get());
            for (std::size_t i=2;i<expr->args.size();++i) {
                auto operand = inferExprType(expr->args[i].get());
                if (!isInteger(operand.get()) && !operand->isRawPointer && !operand->isReference) error(expr, "asm operands must be integers, references, or raw pointers");
            }
            if (unsafeDepth <= 0) error(expr, "inline assembly requires an unsafe block");
            if (name == "asm") return makeType("void");
            if (name == "asmI32") return makeType("i32");
            if (name == "asmPtr") {
                auto p = makeType("u8"); p->isRawPointer = true; p->isMutable = true; return p;
            }
            return makeType("i64");
        }

        if (name == "parseF64") {
            // Lanner 4.0.0: parseF64(bytes, start, len) parses the decimal text bytes[start..start+len).
            // A compiler written in Lanner needs this because it keeps token text in byte arrays.
            if (expr->args.size() != 3) error(expr, "parseF64() takes a []u8, a start index and a length");
            auto bytes = inferExprType(expr->args[0].get());
            if (!bytes->isArray || bytes->fixedArraySize || bytes->name != "u8") {
                error(expr, "parseF64() takes a []u8 (or &[]u8) as its first argument");
            }
            checkExpr(expr->args[1].get(), makeType("usize").get());
            checkExpr(expr->args[2].get(), makeType("usize").get());
            auto result = makeType("f64");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(result.get()));
            return result;
        }
        if (name == "readFile") {
            if (expr->args.size() != 1) error(expr, "readFile() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("string").get());
            auto result = makeType("u8", true);
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(result.get()));
            return result;
        }
        if (name == "writeStdout") {
            if (expr->args.size() != 1) error(expr, "writeStdout() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("string").get());
            auto result = makeType("void");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got void");
            return result;
        }
        if (name == "writeRaw") {
            if (expr->args.size() != 1) error(expr, "writeRaw() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("string").get());
            auto result = makeType("void");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got void");
            return result;
        }
        if (name == "writeIntRaw") {
            if (expr->args.size() != 1) error(expr, "writeIntRaw() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("i64").get());
            auto result = makeType("void");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got void");
            return result;
        }
        if (name == "writeByteRaw") {
            if (expr->args.size() != 1) error(expr, "writeByteRaw() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("i64").get());
            auto result = makeType("void");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got void");
            return result;
        }
        if (name == "print") {
            if (expr->args.size() != 1) error(expr, "print() takes exactly one argument");
            auto value = inferExprType(expr->args[0].get());
            const bool printable =
                value->name == "string" || value->name == "bool" ||
                isInteger(value.get()) || isFloatName(value->name);
            if (!printable || value->isArray || value->isOptional || value->isReference) {
                error(expr, "print() currently supports string, bool, integer, and floating-point values");
            }
            auto result = makeType("void");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got void");
            return result;
        }
        if (name == "printInt") {
            if (expr->args.size() != 1) error(expr, "printInt() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("i64").get());
            auto result = makeType("void");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got void");
            return result;
        }
        if (name == "stringLen") {
            if (expr->args.size() != 1) error(expr, "stringLen() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("string").get());
            auto result = makeType("usize");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(result.get()));
            return result;
        }
        if (name == "getEnv") {
            if (expr->args.size() != 1) error(expr, "getEnv() takes exactly one argument");
            checkExpr(expr->args[0].get(), makeType("string").get());
            auto result = makeType("string");
            if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(result.get()));
            return result;
        }
    }

    // Built-in region constructor. It is deliberately a language primitive rather
    // than a library call so the compiler knows the resulting ownership boundary.
    if (expr->callee->kind == ExprKind::FieldAccess &&
        expr->callee->target->kind == ExprKind::Identifier &&
        expr->callee->target->strValue == "Arena" &&
        expr->callee->field == "create") {
        if (expr->args.size() != 1) error(expr, "Arena.create() takes exactly one size argument");
        auto sizeType = checkExpr(expr->args[0].get(), makeType("usize").get());
        if (!isInteger(sizeType.get())) error(expr, "Arena.create() size must be an integer");
        if (expr->args[0]->kind == ExprKind::IntLit) {
            try {
                const auto value = parseUnsignedLiteralText(expr->args[0]->strValue);
                if (value == 0) error(expr, "Arena.create() size must be positive");
            } catch (...) {
                error(expr, "invalid Arena.create() size");
            }
        }
        return makeType("Arena");
    }

    if (expr->callee->kind == ExprKind::FieldAccess) {
        // Qualified runtime namespaces such as Stdin.readLine() have no value
        // symbol to infer. Only inspect the target for string methods when it is
        // an actual value expression.
        const auto* targetExpr = expr->callee->target.get();
        const bool inferableTarget = targetExpr->kind != ExprKind::Identifier || symbols.resolve(targetExpr->strValue);
        if (inferableTarget) {
            const auto target = inferExprType(targetExpr);
            if (target && target->name == "string" && !target->isArray && !target->isReference) {
                const std::string member = expr->callee->field;
                if (member == "startsWith" || member == "equals") {
                    if (expr->args.size() != 1) error(expr, "string comparison method takes one string argument");
                    checkExpr(expr->args[0].get(), makeType("string").get());
                    return makeType("bool");
                }
                if (member == "parseU64At") {
                    if (expr->args.size() != 1) error(expr, "string.parseU64At() takes one index argument");
                    checkExpr(expr->args[0].get(), makeType("usize").get());
                    return makeType("u64");
                }
            }
        }
    }

    if (expr->callee->kind == ExprKind::FieldAccess && expr->callee->target &&
        expr->callee->target->kind == ExprKind::Identifier) {
        const std::string ns = expr->callee->target->strValue;
        const std::string member = expr->callee->field;
        if (ns == "Game") {
            if (isWebTarget()) error(expr, "Game namespace requires a native target; browser games should use Web/WebGL APIs");
            const auto need = [&](std::size_t n, const std::string& what) { if (expr->args.size() != n) error(expr, what + " has wrong arity"); };
            const auto str = [&](std::size_t i) { checkExpr(expr->args[i].get(), makeType("string").get()); };
            const auto i32 = [&](std::size_t i) { checkExpr(expr->args[i].get(), makeType("i32").get()); };
            const auto u32 = [&](std::size_t i) { checkExpr(expr->args[i].get(), makeType("u32").get()); };
            const auto win = [&](std::size_t i) { checkExpr(expr->args[i].get(), makeType("GameWindow").get()); };
            const auto ren = [&](std::size_t i) { checkExpr(expr->args[i].get(), makeType("GameRenderer").get()); };
            const auto tex = [&](std::size_t i) { checkExpr(expr->args[i].get(), makeType("GameTexture").get()); };
            const auto aud = [&](std::size_t i) { checkExpr(expr->args[i].get(), makeType("GameAudio").get()); };
            auto rawU8 = [&](std::size_t i, bool mut) { auto t=makeType("u8"); t->isRawPointer=true; t->isMutable=mut; checkExpr(expr->args[i].get(),t.get()); if(unsafeDepth<=0) error(expr,"Game raw buffer operations require an unsafe block"); };
            if (member=="createWindow") { need(4,"Game.createWindow"); str(0); i32(1); i32(2); u32(3); return makeType("GameWindow"); }
            if (member=="destroyWindow") { need(1,"Game.destroyWindow"); win(0); return makeType("void"); }
            if (member=="poll") { need(1,"Game.poll"); win(0); return makeType("i32"); }
            if (member=="shouldClose") { need(1,"Game.shouldClose"); win(0); return makeType("bool"); }
            if (member=="requestClose") { need(1,"Game.requestClose"); win(0); return makeType("void"); }
            if (member=="setTitle") { need(2,"Game.setTitle"); win(0); str(1); return makeType("void"); }
            if (member=="width" || member=="height") { need(1,"Game."+member); win(0); return makeType("i32"); }
            if (member=="setVSync") { need(2,"Game.setVSync"); win(0); checkExpr(expr->args[1].get(),makeType("bool").get()); return makeType("bool"); }
            if (member=="makeGLContext") { need(1,"Game.makeGLContext"); win(0); return makeType("bool"); }
            if (member=="present") { need(1,"Game.present"); win(0); return makeType("void"); }
            if (member=="windowFlags") { need(4,"Game.windowFlags"); for(int i=0;i<4;++i) checkExpr(expr->args[i].get(),makeType("bool").get()); return makeType("u32"); }
            if (member=="rendererFlags") { need(2,"Game.rendererFlags"); checkExpr(expr->args[0].get(),makeType("bool").get()); checkExpr(expr->args[1].get(),makeType("bool").get()); return makeType("u32"); }
            if (member=="createRenderer") { need(2,"Game.createRenderer"); win(0); u32(1); return makeType("GameRenderer"); }
            if (member=="destroyRenderer") { need(1,"Game.destroyRenderer"); ren(0); return makeType("void"); }
            if (member=="setDrawColor") { need(5,"Game.setDrawColor"); ren(0); for(int i=1;i<5;++i) checkExpr(expr->args[i].get(),makeType("u8").get()); return makeType("bool"); }
            if (member=="clear") { need(1,"Game.clear"); ren(0); return makeType("bool"); }
            if (member=="drawLine") { need(5,"Game.drawLine"); ren(0); for(int i=1;i<5;++i) i32(i); return makeType("bool"); }
            if (member=="fillRect") { need(5,"Game.fillRect"); ren(0); for(int i=1;i<5;++i) i32(i); return makeType("bool"); }
            if (member=="presentRenderer") { need(1,"Game.presentRenderer"); ren(0); return makeType("void"); }
            if (member=="createTexture") { need(5,"Game.createTexture"); ren(0); u32(1); u32(2); i32(3); i32(4); return makeType("GameTexture"); }
            if (member=="updateTexture") { need(3,"Game.updateTexture"); tex(0); rawU8(1,false); i32(2); return makeType("bool"); }
            if (member=="copyTexture") { need(5,"Game.copyTexture"); ren(0); tex(1); i32(2); i32(3); i32(4); return makeType("bool"); }
            if (member=="destroyTexture") { need(1,"Game.destroyTexture"); tex(0); return makeType("void"); }
            if (member=="eventType" || member=="eventCode" || member=="eventX" || member=="eventY") { need(0,"Game."+member); return makeType("i32"); }
            if (member=="eventText") { need(0,"Game.eventText"); return makeType("string"); }
            if (member=="keyDown") { need(1,"Game.keyDown"); i32(0); return makeType("bool"); }
            if (member=="mouseButtonDown") { need(1,"Game.mouseButtonDown"); i32(0); return makeType("bool"); }
            if (member=="mouseX" || member=="mouseY") { need(0,"Game."+member); return makeType("i32"); }
            if (member=="controllerConnected") { need(1,"Game.controllerConnected"); i32(0); return makeType("bool"); }
            if (member=="controllerAxis") { need(2,"Game.controllerAxis"); i32(0); i32(1); return makeType("f32"); }
            if (member=="controllerButtonDown") { need(2,"Game.controllerButtonDown"); i32(0); i32(1); return makeType("bool"); }
            if (member=="audioOpen") { need(3,"Game.audioOpen"); i32(0); i32(1); i32(2); return makeType("GameAudio"); }
            if (member=="audioWrite") { need(3,"Game.audioWrite"); aud(0); rawU8(1,false); checkExpr(expr->args[2].get(),makeType("usize").get()); return makeType("isize"); }
            if (member=="audioQueued") { need(1,"Game.audioQueued"); aud(0); return makeType("usize"); }
            if (member=="audioPause") { need(2,"Game.audioPause"); aud(0); checkExpr(expr->args[1].get(),makeType("bool").get()); return makeType("void"); }
            if (member=="audioClose") { need(1,"Game.audioClose"); aud(0); return makeType("void"); }
            if (member=="timeNanos") { need(0,"Game.timeNanos"); return makeType("i64"); }
            if (member=="deltaSeconds") { need(0,"Game.deltaSeconds"); return makeType("f64"); }
            if (member=="sleepNanos") { need(1,"Game.sleepNanos"); checkExpr(expr->args[0].get(),makeType("i64").get()); return makeType("void"); }
            error(expr,"unknown Game method '"+member+"'");
        }
        if (ns == "Graphics") {
            if (isWebTarget()) error(expr, "Graphics namespace requires a native target; browser rendering uses Web APIs");
            const auto need = [&](std::size_t n, const std::string& what) { if (expr->args.size() != n) error(expr, what + " has wrong arity"); };
            const auto str = [&](std::size_t i) { checkExpr(expr->args[i].get(),makeType("string").get()); };
            const auto u32 = [&](std::size_t i) { checkExpr(expr->args[i].get(),makeType("u32").get()); };
            const auto i32 = [&](std::size_t i) { checkExpr(expr->args[i].get(),makeType("i32").get()); };
            const auto f32 = [&](std::size_t i) { checkExpr(expr->args[i].get(),makeType("f32").get()); };
            auto raw = [&](std::size_t i, const char* elem, bool mut) { auto t=makeType(elem); t->isRawPointer=true; t->isMutable=mut; checkExpr(expr->args[i].get(),t.get()); if(unsafeDepth<=0) error(expr,"Graphics raw pointer operation requires an unsafe block"); };
            if(member=="available"){need(1,"Graphics.available");str(0);return makeType("bool");}
            if(member=="backend"){need(0,"Graphics.backend");return makeType("string");}
            if(member=="loadProc"){need(2,"Graphics.loadProc");str(0);str(1);if(unsafeDepth<=0)error(expr,"Graphics.loadProc requires an unsafe block");auto t=makeType("u8");t->isRawPointer=true;return t;}
            if(member=="glClearColor"){need(4,"Graphics.glClearColor");for(int i=0;i<4;++i)f32(i);return makeType("void");}
            if(member=="glClear"||member=="glEnable"||member=="glDisable"||member=="glBindBuffer"||member=="glUseProgram"||member=="glDrawArrays"||member=="glBindVertexArray"||member=="glEnableVertexAttribArray"||member=="glDeleteShader"||member=="glDeleteProgram"){std::size_t n=(member=="glClear"||member=="glEnable"||member=="glDisable")?1:(member=="glBindBuffer"?2:(member=="glUseProgram"||member=="glDeleteShader"||member=="glDeleteProgram"?1:3));need(n,"Graphics."+member);for(std::size_t i=0;i<n;++i)u32(i);if(member=="glDrawArrays"){i32(1);i32(2);}return makeType("void");}
            if(member=="glViewport"){need(4,"Graphics.glViewport");for(int i=0;i<4;++i)i32(i);return makeType("void");}
            if(member=="glGenBuffers"||member=="glGenVertexArrays"){need(2,"Graphics."+member);i32(0);raw(1,"u32",true);return makeType("void");}
            if(member=="glBufferData"){need(4,"Graphics.glBufferData");u32(0);checkExpr(expr->args[1].get(),makeType("usize").get());raw(2,"u8",false);u32(3);return makeType("void");}
            if(member=="glCreateShader"){need(1,"Graphics.glCreateShader");u32(0);return makeType("u32");}
            if(member=="glShaderSource"){need(2,"Graphics.glShaderSource");u32(0);str(1);return makeType("void");}
            if(member=="glCompileShader"){need(1,"Graphics.glCompileShader");u32(0);return makeType("void");}
            if(member=="glShaderStatus"){need(1,"Graphics.glShaderStatus");u32(0);return makeType("bool");}
            if(member=="glShaderLog"){need(1,"Graphics.glShaderLog");u32(0);return makeType("Buffer");}
            if(member=="glCreateProgram"){need(0,"Graphics.glCreateProgram");return makeType("u32");}
            if(member=="glAttachShader"){need(2,"Graphics.glAttachShader");u32(0);u32(1);return makeType("void");}
            if(member=="glLinkProgram"){need(1,"Graphics.glLinkProgram");u32(0);return makeType("void");}
            if(member=="glProgramStatus"){need(1,"Graphics.glProgramStatus");u32(0);return makeType("bool");}
            if(member=="glProgramLog"){need(1,"Graphics.glProgramLog");u32(0);return makeType("Buffer");}
            if(member=="glVertexAttribPointer"){need(6,"Graphics.glVertexAttribPointer");i32(0);i32(1);u32(2);checkExpr(expr->args[3].get(),makeType("bool").get());i32(4);checkExpr(expr->args[5].get(),makeType("usize").get());return makeType("void");}
            if(member=="glGetError"){need(0,"Graphics.glGetError");return makeType("u32");}
            if(member=="glDeleteBuffers"||member=="glDeleteVertexArrays"){need(2,"Graphics."+member);i32(0);raw(1,"u32",false);return makeType("void");}
            error(expr,"unknown Graphics method '"+member+"'");
        }
        if (ns == "Mobile") {
            if (!isMobileTarget()) error(expr, "Mobile namespace requires an Android or iOS target");
            const auto need = [&](std::size_t n, const std::string& what) {
                if (expr->args.size() != n) error(expr, what + " takes " + std::to_string(n) + (n == 1 ? " argument" : " arguments"));
            };
            const auto str = [&](std::size_t i, const std::string& label) { checkExpr(expr->args[i].get(), makeType("string").get()); (void)label; };
            if (member == "log") { need(1, "Mobile.log()"); str(0, "message"); return makeType("void"); }
            if (member == "platform" || member == "osVersion" || member == "appDataPath" || member == "documentsPath" || member == "cachePath") { need(0, "Mobile." + member + "()"); return makeType("string"); }
            if (member == "isSimulator" || member == "cameraAvailable" || member == "locationAvailable" || member == "bluetoothAvailable") { need(0, "Mobile." + member + "()"); return makeType("bool"); }
            if (member == "screenWidth" || member == "screenHeight" || member == "safeAreaTop" || member == "safeAreaBottom" || member == "safeAreaLeft" || member == "safeAreaRight") { need(0, "Mobile." + member + "()"); return makeType("i32"); }
            if (member == "deviceScale") { need(0, "Mobile.deviceScale()"); return makeType("f64"); }
            if (member == "openUrl" || member == "clipboardSet") { need(1, "Mobile." + member + "()"); str(0, "value"); return makeType("bool"); }
            if (member == "clipboardGet") { need(0, "Mobile.clipboardGet()"); return makeType("Buffer"); }
            if (member == "vibrate") { need(1, "Mobile.vibrate()"); checkExpr(expr->args[0].get(), makeType("u32").get()); return makeType("bool"); }
            if (member == "requestPermission") { need(1, "Mobile.requestPermission()"); str(0, "permission"); return makeType("i32"); }
            error(expr, "unknown Mobile method '" + member + "'");
        }
        if (ns == "Web") {
            if (!isWebTarget()) error(expr, "Web namespace requires a wasm32 Web target; compile with --web");
            const auto requireArgs = [&](std::size_t n, const std::string& label) {
                if (expr->args.size() != n) error(expr, label + " takes " + std::to_string(n) + (n == 1 ? " argument" : " arguments"));
            };
            const auto checkStringAt = [&](std::size_t index, const std::string& label) {
                checkExpr(expr->args[index].get(), makeType("string").get());
                if (expr->args[index]->kind == ExprKind::StringLit &&
                    expr->args[index]->strValue.empty()) error(expr, label + " must not be empty");
            };
            const auto checkCallback = [&](std::size_t index, const std::string& label, const std::vector<std::string>& wanted) {
                checkStringAt(index, label);
                const auto* a = expr->args[index].get();
                if (a->kind != ExprKind::StringLit) return;
                auto it = functions.find(a->strValue);
                if (it == functions.end() || it->second->isExtern) error(expr, label + " names a Lanner function that does not exist");
                const auto* fn = it->second;
                if (fn->params.size() != wanted.size()) error(expr, label + " function has the wrong arity");
                for (std::size_t i = 0; i < wanted.size(); ++i) {
                    if (typeToString(fn->params[i].type.get()) != wanted[i]) error(expr, label + " function parameter " + std::to_string(i) + " must be " + wanted[i]);
                }
                if (typeToString(fn->returnType.get()) != "void") error(expr, label + " function must return void");
            };
            if (member == "log" || member == "warn" || member == "error") {
                requireArgs(1, "Web." + member + "()"); checkStringAt(0, "message"); return makeType("void");
            }
            if (member == "nowMs" || member == "random") {
                requireArgs(0, "Web." + member + "()"); return makeType("f64");
            }
            if (member == "setText" || member == "setHtml") {
                requireArgs(2, "Web." + member + "()"); checkStringAt(0, "selector"); checkStringAt(1, "text"); return makeType("i32");
            }
            if (member == "setAttribute") {
                requireArgs(3, "Web.setAttribute()"); checkStringAt(0, "selector"); checkStringAt(1, "name"); checkStringAt(2, "value"); return makeType("i32");
            }
            if (member == "addClass" || member == "removeClass") {
                requireArgs(2, "Web." + member + "()"); checkStringAt(0, "selector"); checkStringAt(1, "class"); return makeType("i32");
            }
            if (member == "remove" || member == "queryCount" || member == "focus") {
                requireArgs(1, "Web." + member + "()"); checkStringAt(0, "selector"); return makeType("i32");
            }
            if (member == "setTimeout") {
                requireArgs(2, "Web.setTimeout()"); checkCallback(0, "timeout callback", {}); checkExpr(expr->args[1].get(), makeType("u32").get()); return makeType("i32");
            }
            if (member == "clearTimeout" || member == "cancelAnimationFrame" || member == "removeEventListener") {
                requireArgs(1, "Web." + member + "()"); checkExpr(expr->args[0].get(), makeType("i32").get()); return makeType("void");
            }
            if (member == "requestAnimationFrame") {
                requireArgs(1, "Web.requestAnimationFrame()"); checkCallback(0, "animation-frame callback", {"f64"}); return makeType("i32");
            }
            if (member == "queueMicrotask") {
                requireArgs(1, "Web.queueMicrotask()"); checkCallback(0, "microtask callback", {}); return makeType("i32");
            }
            if (member == "addEventListener") {
                requireArgs(3, "Web.addEventListener()"); checkStringAt(0, "selector"); checkStringAt(1, "event"); checkCallback(2, "event callback", {}); return makeType("i32");
            }
            if (member == "fetchText") {
                requireArgs(2, "Web.fetchText()"); checkStringAt(0, "URL"); checkCallback(1, "fetch callback", {"i32", "*mut u8", "usize"}); return makeType("i32");
            }
            if (member == "freeBuffer") {
                requireArgs(1, "Web.freeBuffer()"); auto t = inferExprType(expr->args[0].get()); if (!t->isRawPointer) error(expr, "Web.freeBuffer() requires a raw pointer buffer"); return makeType("void");
            }
            error(expr, "unknown Web method '" + member + "'");
        }
        if (isWebTarget() && (ns == "Stdin" || ns == "Clock" || ns == "Thread" || ns == "Cpu")) {
            error(expr, ns + " runtime is not available in browser WebAssembly; use the Web namespace");
        }
        if (ns == "Stdin") {
            if (member == "hasInput") {
                if (!expr->args.empty()) error(expr, "Stdin.hasInput() takes no arguments");
                return makeType("bool");
            }
            if (member == "readLine") {
                if (!expr->args.empty()) error(expr, "Stdin.readLine() takes no arguments");
                return makeType("string");
            }
            error(expr, "unknown Stdin method '" + member + "'");
        }
        if (ns == "Clock") {
            if (member == "monotonicNanos") {
                if (!expr->args.empty()) error(expr, "Clock.monotonicNanos() takes no arguments");
                return makeType("u64");
            }
            if (member == "sleepNanos") {
                if (expr->args.size() != 1) error(expr, "Clock.sleepNanos() takes one argument");
                checkExpr(expr->args[0].get(), makeType("u64").get());
                return makeType("void");
            }
            if (member == "deadlineAfterNanos") {
                if (expr->args.size() != 1) error(expr, "Clock.deadlineAfterNanos() takes one argument");
                checkExpr(expr->args[0].get(), makeType("u64").get());
                return makeType("u64");
            }
            if (member == "expired") {
                if (expr->args.size() != 1) error(expr, "Clock.expired() takes one argument");
                checkExpr(expr->args[0].get(), makeType("u64").get());
                return makeType("bool");
            }
            if (member == "remainingNanos") {
                if (expr->args.size() != 1) error(expr, "Clock.remainingNanos() takes one argument");
                checkExpr(expr->args[0].get(), makeType("u64").get());
                return makeType("u64");
            }
            error(expr, "unknown Clock method '" + member + "'");
        }
        if (ns == "Cpu") {
            if (member == "hasAvx2" || member == "hasAvx512" || member == "hasSse42" || member == "hasBmi2" || member == "hasPopcnt") {
                if (!expr->args.empty()) error(expr, "CPU feature query takes no arguments");
                return makeType("bool");
            }
            if (member == "rdtsc") {
                if (!expr->args.empty()) error(expr, "Cpu.rdtsc() takes no arguments");
                return makeType("u64");
            }
            if (member == "popcount" || member == "ctz" || member == "clz" || member == "bswap") {
                if (expr->args.size() != 1) error(expr, "CPU integer intrinsic takes one argument");
                auto t = checkExpr(expr->args[0].get(), makeType("u64").get());
                if (!isInteger(t.get())) error(expr, "CPU integer intrinsic requires an integer");
                if (member == "popcount" || member == "ctz" || member == "clz") return makeType("u32");
                return t;
            }
            if (member == "pext" || member == "pdep") {
                if (expr->args.size() != 2) error(expr, "BMI2 intrinsic takes two arguments");
                checkExpr(expr->args[0].get(), makeType("u64").get());
                checkExpr(expr->args[1].get(), makeType("u64").get());
                return makeType("u64");
            }
            if (member == "loadV128" || member == "loadV256" || member == "loadV512") {
                if (expr->args.size() != 1) error(expr, "SIMD load takes one pointer/reference argument");
                auto ptr = inferExprType(expr->args[0].get());
                if (!ptr->isRawPointer && !ptr->isReference) error(expr, "SIMD load requires a pointer or reference");
                return makeType(member == "loadV128" ? "v128" : member == "loadV256" ? "v256" : "v512");
            }
            if (member == "zeroV128" || member == "zeroV256" || member == "zeroV512") {
                if (!expr->args.empty()) error(expr, member + " takes no arguments");
                return makeType(member == "zeroV128" ? "v128" : member == "zeroV256" ? "v256" : "v512");
            }
            if (member == "storeV128" || member == "storeV256" || member == "storeV512") {
                if (expr->args.size() != 2) error(expr, "SIMD store takes a vector and raw mutable pointer");
                auto vec = makeType(member == "storeV128" ? "v128" : member == "storeV256" ? "v256" : "v512");
                checkExpr(expr->args[0].get(), vec.get());
                auto ptr = inferExprType(expr->args[1].get());
                if ((!ptr->isRawPointer && !(ptr->isReference && ptr->isMutable)) || !ptr->isMutable) error(expr, "SIMD store requires a mutable pointer/reference");
                if (unsafeDepth <= 0) error(expr, member + " requires an unsafe block");
                return makeType("void");
            }
            const std::map<std::string, std::string> loadTypes = {
                {"loadI8x16", "i8x16"}, {"loadI16x8", "i16x8"}, {"loadI32x4", "i32x4"},
                {"loadI8x32", "i8x32"}, {"loadI16x16", "i16x16"}, {"loadI32x8", "i32x8"},
                {"loadI8x64", "i8x64"}, {"loadI16x32", "i16x32"}, {"loadI32x16", "i32x16"},
                {"loadI8x16Unaligned", "i8x16"}, {"loadI16x8Unaligned", "i16x8"}, {"loadI32x4Unaligned", "i32x4"},
                {"loadI8x32Unaligned", "i8x32"}, {"loadI16x16Unaligned", "i16x16"}, {"loadI32x8Unaligned", "i32x8"},
                {"loadI8x64Unaligned", "i8x64"}, {"loadI16x32Unaligned", "i16x32"}, {"loadI32x16Unaligned", "i32x16"}
            };
            if (auto it = loadTypes.find(member); it != loadTypes.end()) {
                if (expr->args.size() != 1) error(expr, "SIMD integer load takes one raw-pointer argument");
                auto ptr = inferExprType(expr->args[0].get());
                const bool addressable = ptr->isRawPointer || ptr->isReference;
                if (!addressable) error(expr, "SIMD integer load requires a pointer or reference");
                const std::string base = it->second.rfind("i8", 0) == 0 ? "i8" : it->second.rfind("i16", 0) == 0 ? "i16" : "i32";
                if (ptr->name != base) error(expr, "SIMD integer load pointer element type does not match vector type");
                if (unsafeDepth <= 0) error(expr, member + " requires an unsafe block");
                return makeType(it->second);
            }
            const std::map<std::string, std::string> storeTypes = {
                {"storeI8x16", "i8x16"}, {"storeI16x8", "i16x8"}, {"storeI32x4", "i32x4"},
                {"storeI8x32", "i8x32"}, {"storeI16x16", "i16x16"}, {"storeI32x8", "i32x8"},
                {"storeI8x64", "i8x64"}, {"storeI16x32", "i16x32"}, {"storeI32x16", "i32x16"},
                {"storeI8x16Unaligned", "i8x16"}, {"storeI16x8Unaligned", "i16x8"}, {"storeI32x4Unaligned", "i32x4"},
                {"storeI8x32Unaligned", "i8x32"}, {"storeI16x16Unaligned", "i16x16"}, {"storeI32x8Unaligned", "i32x8"},
                {"storeI8x64Unaligned", "i8x64"}, {"storeI16x32Unaligned", "i16x32"}, {"storeI32x16Unaligned", "i32x16"}
            };
            if (auto it = storeTypes.find(member); it != storeTypes.end()) {
                if (expr->args.size() != 2) error(expr, "SIMD integer store takes a vector and a raw mutable pointer");
                auto vec = makeType(it->second);
                checkExpr(expr->args[0].get(), vec.get());
                auto ptr = inferExprType(expr->args[1].get());
                const std::string base = it->second.rfind("i8", 0) == 0 ? "i8" : it->second.rfind("i16", 0) == 0 ? "i16" : "i32";
                if ((!ptr->isRawPointer && !(ptr->isReference && ptr->isMutable)) || !ptr->isMutable || ptr->name != base) error(expr, "SIMD integer store requires a matching mutable pointer/reference");
                if (unsafeDepth <= 0) error(expr, member + " requires an unsafe block");
                return makeType("void");
            }
            const std::map<std::string, std::string> zeroTypes = {
                {"zeroI8x16", "i8x16"}, {"zeroI16x8", "i16x8"}, {"zeroI32x4", "i32x4"},
                {"zeroI8x32", "i8x32"}, {"zeroI16x16", "i16x16"}, {"zeroI32x8", "i32x8"},
                {"zeroI8x64", "i8x64"}, {"zeroI16x32", "i16x32"}, {"zeroI32x16", "i32x16"}
            };
            if (auto it = zeroTypes.find(member); it != zeroTypes.end()) {
                if (!expr->args.empty()) error(expr, "SIMD zero constructor takes no arguments");
                return makeType(it->second);
            }
            if (member == "prefetchPtr") {
                if (expr->args.size() != 1) error(expr, "Cpu.prefetchPtr() takes one raw pointer");
                auto ptr = inferExprType(expr->args[0].get());
                if (!ptr->isRawPointer) error(expr, "Cpu.prefetchPtr() requires a raw pointer");
                if (unsafeDepth <= 0) error(expr, "Cpu.prefetchPtr() requires an unsafe block");
                return makeType("void");
            }
            if (member == "sxtLoI8x32" || member == "sxtHiI8x32") {
                if (expr->args.size() != 1) error(expr, member + " takes one i8x32 vector");
                checkExpr(expr->args[0].get(), makeType("i8x32").get());
                return makeType("i16x16");
            }
            if (member == "maddI16x16") {
                if (expr->args.size() != 2) error(expr, "Cpu.maddI16x16() takes two i16x16 vectors");
                checkExpr(expr->args[0].get(), makeType("i16x16").get());
                checkExpr(expr->args[1].get(), makeType("i16x16").get());
                return makeType("i32x8");
            }
            if (member == "sxtLoI8x64" || member == "sxtHiI8x64") {
                if (expr->args.size() != 1) error(expr, member + " takes one i8x64 vector");
                checkExpr(expr->args[0].get(), makeType("i8x64").get());
                return makeType("i16x32");
            }
            if (member == "maddI16x32") {
                if (expr->args.size() != 2) error(expr, "Cpu.maddI16x32() takes two i16x32 vectors");
                checkExpr(expr->args[0].get(), makeType("i16x32").get());
                checkExpr(expr->args[1].get(), makeType("i16x32").get());
                return makeType("i32x16");
            }
            if (member == "reduceAddI32x8" || member == "reduceAddI32x16") {
                if (expr->args.size() != 1) error(expr, member + " takes one vector");
                checkExpr(expr->args[0].get(), makeType(member == "reduceAddI32x8" ? "i32x8" : "i32x16").get());
                return makeType("i32");
            }
            error(expr, "unknown Cpu intrinsic '" + member + "'");
        }
        if (ns == "Thread") {
            if (member == "spawn") {
                if (expr->args.size() != 1 || expr->args[0]->kind != ExprKind::Identifier) {
                    error(expr, "Thread.spawn() requires one zero-argument function name");
                }
                auto it = functions.find(expr->args[0]->strValue);
                if (it == functions.end() || it->second->isExtern || !it->second->params.empty() || !isVoid(it->second->returnType.get())) {
                    error(expr, "Thread.spawn() target must be a Lanner function with signature () void");
                }
                return makeType("Thread");
            }
            if (member == "spawnCtx") {
                if (expr->args.size() != 2 || expr->args[0]->kind != ExprKind::Identifier) {
                    error(expr, "Thread.spawnCtx() requires a function name and raw context pointer");
                }
                auto it = functions.find(expr->args[0]->strValue);
                if (it == functions.end() || it->second->isExtern || it->second->params.size() != 1 || !it->second->returnType || !isVoid(it->second->returnType.get())) {
                    error(expr, "Thread.spawnCtx() target must be a Lanner function with signature (*mut void) void");
                }
                auto param = it->second->params[0].type.get();
                if (!param || !param->isRawPointer || !param->isMutable || param->name != "void") {
                    error(expr, "Thread.spawnCtx() target must accept *mut void");
                }
                auto ctx = inferExprType(expr->args[1].get());
                if (!ctx->isRawPointer || !ctx->isMutable || ctx->name != "void") {
                    error(expr, "Thread.spawnCtx() context must have type *mut void");
                }
                if (unsafeDepth <= 0) error(expr, "Thread.spawnCtx() requires an unsafe block because the context pointer is raw");
                return makeType("Thread");
            }
            if (member == "hardwareConcurrency") {
                if (!expr->args.empty()) error(expr, "Thread.hardwareConcurrency() takes no arguments");
                return makeType("usize");
            }
            if (member == "yield") {
                if (!expr->args.empty()) error(expr, "Thread.yield() takes no arguments");
                return makeType("void");
            }
            error(expr, "unknown Thread method '" + member + "'");
        }
        if (isWebTarget() && (ns == "Net" || ns == "Poller" || ns == "Sync" || ns == "Mutex" || ns == "RwLock" || ns == "Condvar" || ns == "Semaphore" || ns == "Process" || ns == "Http" || ns == "Json" || ns == "Buffer" || ns == "Tensor" || ns == "Grad" || ns == "Autograd" || ns == "Accel")) {
            error(expr, ns + " backend runtime is not available in browser WebAssembly");
        }
        if (ns == "Net") {
            const auto need = [&](std::size_t n, const std::string& what) { if (expr->args.size() != n) error(expr, what + " has wrong arity"); };
            const auto str = [&](std::size_t i, const char* what) { checkExpr(expr->args[i].get(), makeType("string").get()); (void)what; };
            const auto socket = [&]() { auto t = makeType("Socket"); return t; };
            if (member == "tcpConnect") { need(3, "Net.tcpConnect"); str(0, "host"); checkExpr(expr->args[1].get(), makeType("u16").get()); checkExpr(expr->args[2].get(), makeType("i32").get()); return socket(); }
            if (member == "tcpListen") { need(3, "Net.tcpListen"); str(0, "host"); checkExpr(expr->args[1].get(), makeType("u16").get()); checkExpr(expr->args[2].get(), makeType("i32").get()); return socket(); }
            if (member == "accept") { need(1, "Net.accept"); checkExpr(expr->args[0].get(), makeType("Socket").get()); return socket(); }
            if (member == "close") { need(1, "Net.close"); checkExpr(expr->args[0].get(), makeType("Socket").get()); return makeType("void"); }
            if (member == "send") { need(3, "Net.send"); checkExpr(expr->args[0].get(), makeType("Socket").get()); auto p=makeType("u8"); p->isRawPointer=true; checkExpr(expr->args[1].get(), p.get()); checkExpr(expr->args[2].get(), makeType("usize").get()); return makeType("isize"); }
            if (member == "recv") { need(3, "Net.recv"); checkExpr(expr->args[0].get(), makeType("Socket").get()); auto p=makeType("u8"); p->isRawPointer=true; p->isMutable=true; checkExpr(expr->args[1].get(), p.get()); checkExpr(expr->args[2].get(), makeType("usize").get()); return makeType("isize"); }
            if (member == "sendString") { need(2, "Net.sendString"); checkExpr(expr->args[0].get(), makeType("Socket").get()); str(1, "text"); return makeType("isize"); }
            if (member == "setNonblocking" || member == "tcpNoDelay") { need(2, "Net." + member); checkExpr(expr->args[0].get(), makeType("Socket").get()); checkExpr(expr->args[1].get(), makeType("bool").get()); return makeType("bool"); }
            if (member == "poll") { need(3, "Net.poll"); checkExpr(expr->args[0].get(), makeType("Socket").get()); checkExpr(expr->args[1].get(), makeType("i32").get()); checkExpr(expr->args[2].get(), makeType("i32").get()); return makeType("i32"); }
            if (member == "shutdown") { need(2, "Net.shutdown"); checkExpr(expr->args[0].get(), makeType("Socket").get()); checkExpr(expr->args[1].get(), makeType("i32").get()); return makeType("i32"); }
            if (member == "lastError") { need(0, "Net.lastError"); return makeType("i32"); }
            if (member == "errorString") { need(0, "Net.errorString"); return makeType("string"); }
            if (member == "udpOpen") { need(0, "Net.udpOpen"); return socket(); }
            if (member == "udpBind") { need(3, "Net.udpBind"); checkExpr(expr->args[0].get(), makeType("Socket").get()); str(1, "host"); checkExpr(expr->args[2].get(), makeType("u16").get()); return makeType("bool"); }
            if (member == "udpSendTo") { need(5, "Net.udpSendTo"); checkExpr(expr->args[0].get(), makeType("Socket").get()); str(1, "host"); checkExpr(expr->args[2].get(), makeType("u16").get()); auto p=makeType("u8"); p->isRawPointer=true; checkExpr(expr->args[3].get(), p.get()); checkExpr(expr->args[4].get(), makeType("usize").get()); return makeType("isize"); }
            if (member == "udpRecv") { need(3, "Net.udpRecv"); checkExpr(expr->args[0].get(), makeType("Socket").get()); auto p=makeType("u8"); p->isRawPointer=true; p->isMutable=true; checkExpr(expr->args[1].get(), p.get()); checkExpr(expr->args[2].get(), makeType("usize").get()); return makeType("isize"); }
            if (member == "localPort" || member == "peerPort") { need(1, "Net." + member); checkExpr(expr->args[0].get(), makeType("Socket").get()); return makeType("u16"); }
            error(expr, "unknown Net method '" + member + "'");
        }
        if (ns == "Poller") {
            const auto need = [&](std::size_t n, const std::string& what) { if (expr->args.size()!=n) error(expr, what+" has wrong arity"); };
            if (member == "create") { need(0, "Poller.create"); return makeType("Poller"); }
            if (member == "add") { need(3, "Poller.add"); checkExpr(expr->args[0].get(), makeType("Poller").get()); checkExpr(expr->args[1].get(), makeType("Socket").get()); checkExpr(expr->args[2].get(), makeType("i32").get()); return makeType("bool"); }
            if (member == "remove") { need(2, "Poller.remove"); checkExpr(expr->args[0].get(), makeType("Poller").get()); checkExpr(expr->args[1].get(), makeType("Socket").get()); return makeType("bool"); }
            if (member == "wait") { need(2, "Poller.wait"); checkExpr(expr->args[0].get(), makeType("Poller").get()); checkExpr(expr->args[1].get(), makeType("i32").get()); return makeType("i32"); }
            if (member == "count") { need(1, "Poller.count"); checkExpr(expr->args[0].get(), makeType("Poller").get()); return makeType("i32"); }
            if (member == "eventSocket") { need(2, "Poller.eventSocket"); checkExpr(expr->args[0].get(), makeType("Poller").get()); checkExpr(expr->args[1].get(), makeType("i32").get()); return makeType("Socket"); }
            if (member == "eventMask") { need(2, "Poller.eventMask"); checkExpr(expr->args[0].get(), makeType("Poller").get()); checkExpr(expr->args[1].get(), makeType("i32").get()); return makeType("i32"); }
            if (member == "readEvents" || member == "writeEvents" || member == "errorEvents") { need(0, "Poller." + member); return makeType("i32"); }
            if (member == "destroy") { need(1, "Poller.destroy"); checkExpr(expr->args[0].get(), makeType("Poller").get()); return makeType("void"); }
            error(expr, "unknown Poller method '" + member + "'");
        }
        if (ns == "Mutex" || ns == "RwLock" || ns == "Condvar" || ns == "Semaphore") {
            const std::string ty = ns;
            const auto need = [&](std::size_t n) { if (expr->args.size()!=n) error(expr, ns + "." + member + " has wrong arity"); };
            if (member == "create") { need(ns == "Semaphore" ? 1 : 0); if (ns=="Semaphore") checkExpr(expr->args[0].get(), makeType("u32").get()); return makeType(ty); }
            if (ns == "Mutex") {
                if (member=="lock" || member=="unlock" || member=="destroy") { need(1); checkExpr(expr->args[0].get(), makeType(ty).get()); return makeType("void"); }
                if (member=="tryLock") { need(1); checkExpr(expr->args[0].get(), makeType(ty).get()); return makeType("bool"); }
            }
            if (ns == "RwLock") {
                if (member=="readLock" || member=="writeLock" || member=="destroy") { need(1); checkExpr(expr->args[0].get(), makeType(ty).get()); return makeType("void"); }
                if (member=="tryReadLock" || member=="tryWriteLock") { need(1); checkExpr(expr->args[0].get(), makeType(ty).get()); return makeType("bool"); }
                if (member=="unlock") { need(2); checkExpr(expr->args[0].get(), makeType(ty).get()); checkExpr(expr->args[1].get(), makeType("bool").get()); return makeType("void"); }
            }
            if (ns == "Condvar") {
                if (member=="wait") { need(3); checkExpr(expr->args[0].get(), makeType(ty).get()); checkExpr(expr->args[1].get(), makeType("Mutex").get()); checkExpr(expr->args[2].get(), makeType("i32").get()); return makeType("bool"); }
                if (member=="signal" || member=="broadcast" || member=="destroy") { need(1); checkExpr(expr->args[0].get(), makeType(ty).get()); return makeType("void"); }
            }
            if (ns == "Semaphore") {
                if (member=="wait") { need(2); checkExpr(expr->args[0].get(), makeType(ty).get()); checkExpr(expr->args[1].get(), makeType("i32").get()); return makeType("bool"); }
                if (member=="tryWait" || member=="post" || member=="destroy") { need(1); checkExpr(expr->args[0].get(), makeType(ty).get()); return member=="tryWait"?makeType("bool"):makeType("void"); }
            }
            error(expr, "unknown " + ns + " method '" + member + "'");
        }
        if (ns == "Tensor") {
            const auto need = [&](std::size_t n, const std::string& what){ if (expr->args.size() != n) error(expr, what + " has wrong arity"); };
            const auto usize = [&](std::size_t i){ checkExpr(expr->args[i].get(), makeType("usize").get()); };
            const auto f64 = [&](std::size_t i){ checkExpr(expr->args[i].get(), makeType("f64").get()); };
            const auto tensor = [&](std::size_t i){ checkExpr(expr->args[i].get(), makeType("Tensor").get()); };
            const auto raw = [&](std::size_t i, const char* element, bool mut){ auto t=makeType(element); t->isRawPointer=true; t->isMutable=mut; checkExpr(expr->args[i].get(),t.get()); };
            if (member=="zeros1" || member=="zeros2" || member=="zeros3" || member=="zeros4" || member=="ones1" || member=="ones2" || member=="ones3" || member=="ones4") {
                const int rank = member.back()-'0'; need((std::size_t)rank, "Tensor."+member); for(int i=0;i<rank;++i) usize((std::size_t)i); return makeType("Tensor");
            }
            if (member=="zerosF32" || member=="onesF32" || member=="zerosF64" || member=="onesF64") { need(1, "Tensor."+member); usize(0); return makeType("Tensor"); }
            if (member=="from1F32" || member=="from1F64") { need(2, "Tensor."+member); raw(0, (member.size() >= 3 && member.compare(member.size()-3, 3, "F64") == 0)?"f64":"f32", false); usize(1); if (unsafeDepth<=0) error(expr, "Tensor."+member+" requires an unsafe block"); return makeType("Tensor"); }
            if (member=="from2F32" || member=="from2F64") { need(3, "Tensor."+member); raw(0, (member.size() >= 3 && member.compare(member.size()-3, 3, "F64") == 0)?"f64":"f32", false); usize(1); usize(2); if (unsafeDepth<=0) error(expr, "Tensor."+member+" requires an unsafe block"); return makeType("Tensor"); }
            if (member=="clone") { need(1,"Tensor.clone"); tensor(0); return makeType("Tensor"); }
            if (member=="free") { need(1,"Tensor.free"); tensor(0); return makeType("void"); }
            if (member=="rank" || member=="len" || member=="dim" || member=="stride") { need(member=="dim"||member=="stride" ? 2 : 1, "Tensor."+member); tensor(0); if(member=="dim"||member=="stride") usize(1); return makeType("usize"); }
            if (member=="dtype" || member=="isContiguous") { need(1,"Tensor."+member); tensor(0); return makeType(member=="dtype"?"u32":"bool"); }
            if (member=="dataF32" || member=="dataF64") { need(1,"Tensor."+member); tensor(0); if(unsafeDepth<=0) error(expr,"Tensor."+member+" requires an unsafe block"); auto t=makeType((member.size() >= 3 && member.compare(member.size()-3, 3, "F64") == 0)?"f64":"f32"); t->isRawPointer=true; t->isMutable=true; return t; }
            if (member=="get1" || member=="get2" || member=="get3") { const auto n=(std::size_t)(member.back()-'0'); need(1+n,"Tensor."+member); tensor(0); for(std::size_t i=0;i<n;++i) usize(1+i); return makeType("f64"); }
            if (member=="set1" || member=="set2" || member=="set3") { const auto n=(std::size_t)(member.back()-'0'); need(2+n,"Tensor."+member); tensor(0); for(std::size_t i=0;i<n;++i) usize(1+i); f64(1+n); return makeType("void"); }
            if (member=="add" || member=="sub" || member=="mul" || member=="div" || member=="matmul") { need(2,"Tensor."+member); tensor(0); tensor(1); return makeType("Tensor"); }
            if (member=="scale") { need(2,"Tensor.scale"); tensor(0); f64(1); return makeType("Tensor"); }
            if (member=="relu" || member=="sigmoid" || member=="tanh" || member=="softmax") { need(member=="softmax"?2:1,"Tensor."+member); tensor(0); if(member=="softmax") usize(1); return makeType("Tensor"); }
            if (member=="sum" || member=="mean" || member=="l2Norm") { need(1,"Tensor."+member); tensor(0); return makeType("f64"); }
            if (member=="dot") { need(2,"Tensor.dot"); tensor(0); tensor(1); return makeType("f64"); }
            if (member=="argmax") { need(2,"Tensor.argmax"); tensor(0); usize(1); return makeType("usize"); }
            if (member=="reshape2" || member=="reshape3" || member=="reshape4") { const auto n=(std::size_t)(member.back()-'0'); need(1+n,"Tensor."+member); tensor(0); for(std::size_t i=0;i<n;++i) usize(1+i); return makeType("Tensor"); }
            if (member=="transpose2") { need(1,"Tensor.transpose2"); tensor(0); return makeType("Tensor"); }
            if (member=="slice") { need(5,"Tensor.slice"); tensor(0); usize(1); usize(2); usize(3); usize(4); return makeType("Tensor"); }
            if (member=="contiguous") { need(1,"Tensor.contiguous"); tensor(0); return makeType("Tensor"); }
            if (member=="fill") { need(2,"Tensor.fill"); tensor(0); f64(1); return makeType("void"); }
            if (member=="conv2d") { need(4,"Tensor.conv2d"); tensor(0); tensor(1); usize(2); usize(3); return makeType("Tensor"); }
            error(expr,"unknown Tensor method '"+member+"'");
        }
        if (ns == "Grad") {
            const auto need = [&](std::size_t n, const std::string& what){ if (expr->args.size()!=n) error(expr, what+" has wrong arity"); };
            if(member=="create"){ need(0,"Grad.create"); return makeType("GradTape"); }
            if(member=="watch"){ need(2,"Grad.watch"); checkExpr(expr->args[0].get(),makeType("GradTape").get()); checkExpr(expr->args[1].get(),makeType("Tensor").get()); return makeType("void"); }
            const auto tape=[&](std::size_t i){checkExpr(expr->args[i].get(),makeType("GradTape").get());};
            const auto ten=[&](std::size_t i){checkExpr(expr->args[i].get(),makeType("Tensor").get());};
            if(member=="add"||member=="mul"||member=="matmul"){need(3,"Grad."+member);tape(0);ten(1);ten(2);return makeType("Tensor");}
            if(member=="relu"||member=="tanh"||member=="sum"){need(2,"Grad."+member);tape(0);ten(1);return makeType("Tensor");}
            if(member=="scale"){need(3,"Grad.scale");tape(0);ten(1);checkExpr(expr->args[2].get(),makeType("f64").get());return makeType("Tensor");}
            if(member=="backward"){need(2,"Grad.backward");tape(0);ten(1);return makeType("void");}
            if(member=="grad"){need(2,"Grad.grad");tape(0);ten(1);return makeType("Tensor");}
            if(member=="free"){need(1,"Grad.free");tape(0);return makeType("void");}
            error(expr,"unknown Grad method '"+member+"'");
        }
        if (ns == "Accel") {
            if(member=="cudaAvailable"||member=="rocmAvailable"||member=="metalAvailable"||member=="blasAvailable"){ if(!expr->args.empty()) error(expr,"Accel."+member+" takes no arguments"); return makeType("bool"); }
            if(member=="backend"){ if(!expr->args.empty()) error(expr,"Accel.backend takes no arguments"); return makeType("string"); }
            error(expr,"unknown Accel method '"+member+"'");
        }
        if (ns == "Buffer") {
            const auto need = [&](std::size_t n, const std::string& what){if(expr->args.size()!=n)error(expr,what+" has wrong arity");};
            if (member=="new") { need(1,"Buffer.new"); checkExpr(expr->args[0].get(),makeType("usize").get()); return makeType("Buffer"); }
            if (member=="fromString") { need(1,"Buffer.fromString"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("Buffer"); }
            error(expr,"unknown Buffer method '"+member+"'");
        }
        if (ns == "Args") {
            const auto need = [&](std::size_t n, const std::string& what){ if(expr->args.size()!=n) error(expr,what+" has wrong arity"); };
            if (member=="count") { need(0,"Args.count"); return makeType("usize"); }
            if (member=="at") { need(1,"Args.at"); checkExpr(expr->args[0].get(),makeType("usize").get()); return makeType("string"); }
            error(expr,"unknown Args method '"+member+"'");
        }
        if (ns == "Env") {
            const auto need = [&](std::size_t n, const std::string& what){ if(expr->args.size()!=n) error(expr,what+" has wrong arity"); };
            if (member=="get" || member=="has") { need(1,"Env."+member); checkExpr(expr->args[0].get(),makeType("string").get()); return member=="get"?makeType("string"):makeType("bool"); }
            if (member=="set") { need(2,"Env.set"); checkExpr(expr->args[0].get(),makeType("string").get()); checkExpr(expr->args[1].get(),makeType("string").get()); return makeType("bool"); }
            if (member=="unset") { need(1,"Env.unset"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("bool"); }
            error(expr,"unknown Env method '"+member+"'");
        }
        if (ns == "FS") {
            const auto need = [&](std::size_t n, const std::string& what){ if(expr->args.size()!=n) error(expr,what+" has wrong arity"); };
            const auto str = [&](std::size_t i){ checkExpr(expr->args[i].get(),makeType("string").get()); };
            if (member=="exists"||member=="isFile"||member=="isDir") { need(1,"FS."+member); str(0); return makeType("bool"); }
            if (member=="fileSize") { need(1,"FS.fileSize"); str(0); return makeType("i64"); }
            if (member=="read") { need(1,"FS.read"); str(0); return makeType("Buffer"); }
            if (member=="write"||member=="append") { need(2,"FS."+member); str(0); checkExpr(expr->args[1].get(),makeType("string").get()); return makeType("bool"); }
            if (member=="writeBuffer") { need(2,"FS.writeBuffer"); str(0); checkExpr(expr->args[1].get(),makeType("Buffer").get()); return makeType("bool"); }
            if (member=="remove"||member=="mkdir"||member=="rmdir") { need(1,"FS."+member); str(0); return makeType("bool"); }
            if (member=="rename"||member=="copy") { need(2,"FS."+member); str(0); str(1); return makeType("bool"); }
            if (member=="cwd") { need(0,"FS.cwd"); return makeType("string"); }
            if (member=="chdir") { need(1,"FS.chdir"); str(0); return makeType("bool"); }
            if (member=="list") { need(1,"FS.list"); str(0); return makeType("Buffer"); }
            error(expr,"unknown FS method '"+member+"'");
        }
        if (ns == "Path") {
            const auto need = [&](std::size_t n, const std::string& what){ if(expr->args.size()!=n) error(expr,what+" has wrong arity"); };
            const auto str = [&](std::size_t i){ checkExpr(expr->args[i].get(),makeType("string").get()); };
            if (member=="join") { need(2,"Path.join"); str(0); str(1); return makeType("string"); }
            if (member=="basename"||member=="dirname"||member=="extension"||member=="stem"||member=="normalize") { need(1,"Path."+member); str(0); return makeType("string"); }
            if (member=="isAbsolute") { need(1,"Path.isAbsolute"); str(0); return makeType("bool"); }
            if (member=="absolute") { need(1,"Path.absolute"); str(0); return makeType("string"); }
            error(expr,"unknown Path method '"+member+"'");
        }
        if (ns == "String") {
            if (member=="parseInt") { if (expr->args.size()!=1) error(expr,"String.parseInt takes one string"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("i64"); }
            if (member=="parseFloat") { if (expr->args.size()!=1) error(expr,"String.parseFloat takes one string"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("f64"); }
            error(expr,"unknown String method '"+member+"'");
        }
        if (ns == "Regex") {
            const auto need = [&](std::size_t n, const std::string& what){ if(expr->args.size()!=n) error(expr,what+" has wrong arity"); };
            if (member=="compile") { need(1,"Regex.compile"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("Regex"); }
            if (member=="isMatch") { need(2,"Regex.isMatch"); checkExpr(expr->args[0].get(),makeType("Regex").get()); checkExpr(expr->args[1].get(),makeType("string").get()); return makeType("bool"); }
            if (member=="find") { need(2,"Regex.find"); checkExpr(expr->args[0].get(),makeType("Regex").get()); checkExpr(expr->args[1].get(),makeType("string").get()); return makeType("i64"); }
            if (member=="free") { need(1,"Regex.free"); checkExpr(expr->args[0].get(),makeType("Regex").get()); return makeType("void"); }
            error(expr,"unknown Regex method '"+member+"'");
        }
        if (ns == "Shell") {
            const auto need = [&](std::size_t n, const std::string& what){ if(expr->args.size()!=n) error(expr,what+" has wrong arity"); };
            if (member=="run") { need(1,"Shell.run"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("i32"); }
            if (member=="output") { need(1,"Shell.output"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("Buffer"); }
            if (member=="which") { need(1,"Shell.which"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("string"); }
            error(expr,"unknown Shell method '"+member+"'");
        }
        if (ns == "Process") {
            const auto need = [&](std::size_t n, const std::string& what){if(expr->args.size()!=n)error(expr,what+" has wrong arity");};
            if (member=="run") { need(1,"Process.run"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("i32"); }
            if (member=="spawn") { need(1,"Process.spawn"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("Process"); }
            if (member=="wait") { need(1,"Process.wait"); checkExpr(expr->args[0].get(),makeType("Process").get()); return makeType("i32"); }
            if (member=="argCount") { need(0,"Process.argCount"); return makeType("usize"); }
            if (member=="arg") { need(1,"Process.arg"); checkExpr(expr->args[0].get(),makeType("usize").get()); return makeType("string"); }
            if (member=="output") { need(1,"Process.output"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("Buffer"); }
            if (member=="pid") { need(1,"Process.pid"); checkExpr(expr->args[0].get(),makeType("Process").get()); return makeType("u64"); }
            if (member=="terminate") { need(1,"Process.terminate"); checkExpr(expr->args[0].get(),makeType("Process").get()); return makeType("bool"); }
            if (member=="setEnv") { need(2,"Process.setEnv"); checkExpr(expr->args[0].get(),makeType("string").get()); checkExpr(expr->args[1].get(),makeType("string").get()); return makeType("bool"); }
            error(expr,"unknown Process method '"+member+"'");
        }
        if (ns == "Http") {
            if (member=="get") { if(expr->args.size()!=2) error(expr,"Http.get requires url and timeout_ms"); checkExpr(expr->args[0].get(),makeType("string").get()); checkExpr(expr->args[1].get(),makeType("i32").get()); return makeType("Buffer"); }
            if (member=="post") { if(expr->args.size()!=3) error(expr,"Http.post requires url, body, and timeout_ms"); checkExpr(expr->args[0].get(),makeType("string").get()); checkExpr(expr->args[1].get(),makeType("string").get()); checkExpr(expr->args[2].get(),makeType("i32").get()); return makeType("Buffer"); }
            if (member=="status") { if(!expr->args.empty()) error(expr,"Http.status takes no arguments"); return makeType("i32"); }
            error(expr,"unknown Http method '"+member+"'");
        }
        if (ns == "Json") {
            if (member=="validate") { if(expr->args.size()!=1) error(expr,"Json.validate takes one string"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("bool"); }
            if (member=="quote") { if(expr->args.size()!=1) error(expr,"Json.quote takes one string"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("Buffer"); }
            if (member=="int") { if(expr->args.size()!=1) error(expr,"Json.int takes one i64"); checkExpr(expr->args[0].get(),makeType("i64").get()); return makeType("Buffer"); }
            if (member=="float") { if(expr->args.size()!=1) error(expr,"Json.float takes one f64"); checkExpr(expr->args[0].get(),makeType("f64").get()); return makeType("Buffer"); }
            if (member=="bool") { if(expr->args.size()!=1) error(expr,"Json.bool takes one bool"); checkExpr(expr->args[0].get(),makeType("bool").get()); return makeType("Buffer"); }
            if (member=="nullValue") { if(!expr->args.empty()) error(expr,"Json.nullValue takes no arguments"); return makeType("Buffer"); }
            error(expr,"unknown Json method '"+member+"'");
        }
    }

    if (expr->callee->kind == ExprKind::FieldAccess && expr->callee->target &&
        expr->callee->target->kind == ExprKind::Identifier &&
        expr->callee->target->strValue == "Atomic") {
        const auto member = expr->callee->field;
        if (member == "new") {
            if (expr->args.size() != 1 || !expected || !isAtomic(expected)) {
                // Contextual Atomic.new(T) needs the surrounding atomic type.
                error(expr, "Atomic.new() requires an Atomic[T] expected type");
            }
            checkExpr(expr->args[0].get(), expected->generics[0].get());
            return cloneType(expected);
        }
    }

    if (expr->callee->kind == ExprKind::Identifier) {
        if (auto* calleeSym = symbols.resolve(expr->callee->strValue); calleeSym && calleeSym->type && calleeSym->type->name == "fn") {
            const auto* fnType = calleeSym->type;
            if (fnType->isUnsafeFunction && unsafeDepth <= 0) {
                error(expr, "calling an unsafe function pointer requires an unsafe block");
            }
            const std::size_t arity = fnType->generics.size() - 1;
            if (expr->args.size() != arity) error(expr, "function pointer expects " + std::to_string(arity) + " arguments, got " + std::to_string(expr->args.size()));
            for (std::size_t i = 0; i < arity; ++i) checkExpr(expr->args[i].get(), fnType->generics[i].get());
            return cloneType(fnType->generics.back().get());
        }
        auto it = functions.find(expr->callee->strValue);
        if (it == functions.end()) error(expr, "unknown function '" + expr->callee->strValue + "'");
        auto* fn = it->second;
        if (fn->isUnsafe && unsafeDepth <= 0) {
            error(expr, "calling unsafe function '" + fn->name + "' requires an unsafe block");
        }
        if (expr->args.size() != fn->params.size()) {
            error(expr, "function '" + fn->name + "' expects " + std::to_string(fn->params.size()) +
                          " arguments, got " + std::to_string(expr->args.size()));
        }
        const auto argumentMark = argumentBorrows_.size();
        for (std::size_t i = 0; i < expr->args.size(); ++i) {
            // Two-phase: an argument's reference is only reserved while later arguments are evaluated and
            // is used at the call. Copies of the owner taken in later arguments finish before the call, so
            // they are sound and are accepted (`f(&mut x, x.len)`). Borrows created in later arguments are
            // checked below against the borrows that are still held.
            auto argumentType = checkExpr(expr->args[i].get(), fn->params[i].type.get());
            if ((argumentType->isReference || isView(argumentType.get())) && !argumentType->origin.binding.empty()) {
                // A reference argument holds its owner for the rest of this call. Two arguments that
                // conflict on overlapping places are rejected, as in f(&mut x, &mut x) and f(&mut x, &x).
                const auto owner = argumentType->origin.binding;
                // A borrow written in the argument list is `&x` or `&mut x`, a unary expression whose operand
                // is `value`. Its place distinguishes disjoint fields and literal indices.
                const Expr* argument = expr->args[i].get();
                const bool isBorrowExpression = argument->kind == ExprKind::UnaryOp &&
                                                (argument->op == "&" || argument->op == "&mut");
                const auto place = isBorrowExpression ? borrowPlace(argument->value.get()) : std::string{};
                // The loan is exclusive when the caller writes `&mut x`, or when an exclusive reference is passed
                // to an exclusive parameter. An exclusive reference passed to a shared parameter is a shared
                // reborrow, because the callee cannot write through it.
                const bool paramIsExclusive = fn->params[i].type->isMutable || isExclusiveView(fn->params[i].type.get());
                const bool writtenBorrow = argument->kind == ExprKind::UnaryOp && argument->op == "&mut";
                const auto mode = (writtenBorrow || (paramIsExclusive &&
                                  (argumentType->isMutable || isExclusiveView(argumentType.get()))))
                                      ? lanner::memory::BorrowMode::Exclusive
                                      : lanner::memory::BorrowMode::Shared;
                argumentBorrows_.push_back({owner, mode, place});
                // A call argument accesses the owner like any other borrow. Record it as a borrow event so the
                // ownership liveness pass decides the conflict with a live `let` holder (`m = &mut x` used
                // after `f(&x)` conflicts; a holder that is already finished does not).
                // Only an explicit `&x` / `&mut x` argument is a new access. A reference passed through
                // (`f(param)`, a reborrow) reuses a borrow that the caller already holds, and it may be the
                // last use of a holder that is still in the same argument list.
                const bool explicitBorrowArgument = expr->args[i]->kind == ExprKind::UnaryOp &&
                                                    (expr->args[i]->op == "&" || expr->args[i]->op == "&mut");
                if (auto* ownerSym = symbols.resolve(owner); ownerSym && explicitBorrowArgument) {
                    recordBorrowAccess(ownerSym,
                                       mode == lanner::memory::BorrowMode::Exclusive
                                           ? lanner::sema::BorrowCfgEventKind::ExclusiveAccess
                                           : lanner::sema::BorrowCfgEventKind::SharedAccess,
                                       expr->args[i].get(), place);
                }
            }
            if (!fn->params[i].type->isReference && !isView(fn->params[i].type.get())) {
                rejectBorrowedOwnerProjection(expr->args[i].get(), argumentType.get(), "owning function argument");
            }
            if (!fn->params[i].type->isReference && !isView(fn->params[i].type.get()) &&
                hasShortLivedNestedOrigin(argumentType.get())) {
                // The callee receives ownership, so any nested view/reference or
                // arena-backed storage would otherwise be able to outlive its source.
                // Until function signatures carry a precise provenance contract, reject
                // this conservatively with the origin named in the diagnostic.
                error(expr, "can't pass a reference to " + shortLivedOriginDescription(argumentType.get()) +
                            " to an owning parameter");
            }
            // Passing an owned non-copy value transfers ownership into the call.
            if (expr->args[i]->kind == ExprKind::Identifier && !fn->params[i].type->isReference && !isView(fn->params[i].type.get())) {
                rejectStaticMove(expr->args[i].get());
                // Comptime constants never carry a Symbol::type (they have no storage) and are always
                // copyable; without this guard the first by-value use marked the shared constant as
                // moved and every later use in the program was rejected.
                if (auto* src = symbols.resolve(expr->args[i]->strValue); src && !src->isComptime && !isCopyType(src->type)) {
                    rejectMoveWhileBorrowed(src, expr->args[i].get(), "owning function argument");
                    markOwnershipMoved(src, expr->args[i].get());
                }
            }
        }
        // The borrows held by this call's arguments are checked at the call, when they are all live together.
        // A borrow created and finished while a later argument is evaluated (for example a nested call that
        // returns a plain value) is not held here, and it never conflicts. Borrows still held here conflict
        // only if they overlap and at least one is exclusive: `f(&mut x, &mut x)`, `f(&mut x, &x)`.
        for (std::size_t a = argumentMark; a < argumentBorrows_.size(); ++a) {
            for (std::size_t b = a + 1; b < argumentBorrows_.size(); ++b) {
                const auto& first = argumentBorrows_[a];
                const auto& second = argumentBorrows_[b];
                if (first.owner == second.owner && lanner::memory::placesOverlap(first.place, second.place) &&
                    (first.mode == lanner::memory::BorrowMode::Exclusive ||
                     second.mode == lanner::memory::BorrowMode::Exclusive)) {
                    error(expr, "'" + first.owner + "' can't be passed twice in one call when one use is mutable. Pass separate values instead.");
                }
            }
        }
        // The call's arguments are complete, so their borrows end here. A returned borrow is tracked separately.
        argumentBorrows_.resize(argumentMark);
        auto result = cloneType(fn->returnType.get());
        const auto returnBorrow = functionReturnBorrowParam.find(fn->name);
        if (returnBorrow != functionReturnBorrowParam.end() &&
            (result->isReference || isView(result.get()))) {
            const auto index = returnBorrow->second;
            if (index >= expr->args.size()) error(expr, "internal error: invalid borrow-return parameter index");
            auto argumentType = inferExprType(expr->args[index].get());
            result->origin = argumentType->origin;
            if (!result->origin.valid()) {
                const auto ownerName = borrowRoot(expr->args[index].get());
                if (!ownerName.empty()) {
                    if (auto* owner = symbols.resolve(ownerName)) result->origin = inferOrigin(owner, ownerName);
                }
            }
            if (!result->origin.valid()) {
                error(expr, "cannot determine the storage origin of a returned reference/view");
            }
        }
        if (expected && !compatible(result.get(), expected)) error(expr, "expected " + typeToString(expected) + ", got " + typeToString(result.get()));
        return result;
    }

    if (expr->callee->kind == ExprKind::FieldAccess) {
        auto* field = expr->callee.get();
        auto target = inferExprType(field->target.get());
        if (target->name == "Buffer") {
            const auto& member = field->field;
            if (member == "len") { if (!expr->args.empty()) error(expr, "Buffer.len() takes no arguments"); return makeType("usize"); }
            if (member == "data") { if (!expr->args.empty()) error(expr, "Buffer.data() takes no arguments"); auto p=makeType("u8"); p->isRawPointer=true; p->isMutable=true; return p; }
            if (member == "cstr") { if (!expr->args.empty()) error(expr, "Buffer.cstr() takes no arguments"); return makeType("string"); }
            if (member == "free") { if (!expr->args.empty()) error(expr, "Buffer.free() takes no arguments"); return makeType("void"); }
            if (member == "appendString") { if (expr->args.size()!=1) error(expr, "Buffer.appendString takes one string"); checkExpr(expr->args[0].get(), makeType("string").get()); return makeType("bool"); }
            if (member == "appendBuffer") { if (expr->args.size()!=1) error(expr, "Buffer.appendBuffer takes one Buffer"); checkExpr(expr->args[0].get(), makeType("Buffer").get()); return makeType("bool"); }
            error(expr, "unknown Buffer method '" + member + "'");
        }
        if (target->isRawPointer) {
            if (unsafeDepth <= 0) error(expr, "raw pointer arithmetic requires an unsafe block");
            if (field->field != "add" && field->field != "sub" && field->field != "offset") {
                error(expr, "unknown raw pointer method '" + field->field + "'");
            }
            if (expr->args.size() != 1) error(expr, "raw pointer arithmetic takes exactly one offset");
            checkExpr(expr->args[0].get(), makeType("isize").get());
            return cloneType(target.get());
        }
        if (isAtomic(target.get())) {
            const std::string member = field->field;
            const auto checkOrder = [&](std::size_t index, const char* context) {
                if (index >= expr->args.size()) return std::string("seq_cst");
                if (expr->args[index]->kind != ExprKind::StringLit) error(expr, std::string(context) + " memory order must be a string literal");
                const auto order = expr->args[index]->strValue;
                if (order != "relaxed" && order != "acquire" && order != "release" && order != "acq_rel" && order != "seq_cst") error(expr, "invalid atomic memory order '" + order + "'");
                return order;
            };
            if (member == "load") {
                if (expr->args.size() > 1) error(expr, "Atomic.load() takes an optional memory-order string");
                const auto order = checkOrder(0, "Atomic.load");
                if (order == "release" || order == "acq_rel") error(expr, "Atomic.load cannot use release ordering");
                return cloneType(target->generics[0].get());
            }
            if (member == "store") { if (expr->args.size() < 1 || expr->args.size() > 2) error(expr, "Atomic.store() takes a value and optional memory-order string"); checkExpr(expr->args[0].get(), target->generics[0].get()); const auto order=checkOrder(1,"Atomic.store"); if (order=="acquire" || order=="acq_rel") error(expr,"Atomic.store cannot use acquire-only ordering"); return makeType("void"); }
            if (member == "fetchAdd" || member == "fetchSub") { if (expr->args.size() < 1 || expr->args.size() > 2) error(expr, "atomic fetch operation takes a value and optional memory-order string"); checkExpr(expr->args[0].get(), target->generics[0].get()); checkOrder(1,"atomic fetch"); return cloneType(target->generics[0].get()); }
            if (member == "compareExchange") { if (expr->args.size() < 2 || expr->args.size() > 3) error(expr, "Atomic.compareExchange() takes expected, desired, and optional memory-order string"); checkExpr(expr->args[0].get(), target->generics[0].get()); checkExpr(expr->args[1].get(), target->generics[0].get()); checkOrder(2,"Atomic.compareExchange"); return makeType("bool"); }
            error(expr, "unknown Atomic method '" + member + "'");
        }
        if (target->name == "Thread" && !target->isArray && !target->isReference) {
            if (field->field == "join" || field->field == "detach") {
                if (!expr->args.empty()) error(expr, "Thread handle method takes no arguments");
                return makeType("void");
            }
        }
        if (target->name == "GradTape" && !target->isArray && !target->isReference) {
            if (field->field == "free") { if (!expr->args.empty()) error(expr, "GradTape.free() takes no arguments"); return makeType("void"); }
            error(expr, "unknown GradTape method '" + field->field + "'");
        }
        if (target->name == "Tensor" && !target->isArray && !target->isReference) {
            const std::string member = field->field;
            const auto need = [&](std::size_t n, const std::string& what){ if (expr->args.size() != n) error(expr, what + " has wrong arity"); };
            const auto usize = [&](std::size_t i){ checkExpr(expr->args[i].get(), makeType("usize").get()); };
            const auto f64 = [&](std::size_t i){ checkExpr(expr->args[i].get(), makeType("f64").get()); };
            const auto tensor = [&](std::size_t i){ checkExpr(expr->args[i].get(), makeType("Tensor").get()); };
            if (member == "clone" || member == "contiguous") { need(0, "Tensor." + member); return makeType("Tensor"); }
            if (member == "free") { need(0, "Tensor.free"); return makeType("void"); }
            if (member == "rank" || member == "len") { need(0, "Tensor." + member); return makeType("usize"); }
            if (member == "dim" || member == "stride") { need(1, "Tensor." + member); usize(0); return makeType("usize"); }
            if (member == "dtype" || member == "isContiguous") { need(0, "Tensor." + member); return makeType(member == "dtype" ? "u32" : "bool"); }
            if (member == "dataF32" || member == "dataF64") {
                need(0, "Tensor." + member);
                if (unsafeDepth <= 0) error(expr, "Tensor." + member + " requires an unsafe block");
                auto t = makeType(member == "dataF64" ? "f64" : "f32"); t->isRawPointer = true; t->isMutable = true; return t;
            }
            if (member == "get1" || member == "get2" || member == "get3") { const auto n=(std::size_t)(member.back()-'0'); need(n,"Tensor."+member); for(std::size_t i=0;i<n;++i) usize(i); return makeType("f64"); }
            if (member == "set1" || member == "set2" || member == "set3") { const auto n=(std::size_t)(member.back()-'0'); need(n+1,"Tensor."+member); for(std::size_t i=0;i<n;++i) usize(i); f64(n); return makeType("void"); }
            if (member == "add" || member == "sub" || member == "mul" || member == "div" || member == "matmul") { need(1,"Tensor."+member); tensor(0); return makeType("Tensor"); }
            if (member == "scale") { need(1,"Tensor.scale"); f64(0); return makeType("Tensor"); }
            if (member == "relu" || member == "sigmoid" || member == "tanh") { need(0,"Tensor."+member); return makeType("Tensor"); }
            if (member == "softmax") { need(1,"Tensor.softmax"); usize(0); return makeType("Tensor"); }
            if (member == "sum" || member == "mean" || member == "l2Norm") { need(0,"Tensor."+member); return makeType("f64"); }
            if (member == "dot") { need(1,"Tensor.dot"); tensor(0); return makeType("f64"); }
            if (member == "argmax") { need(1,"Tensor.argmax"); usize(0); return makeType("usize"); }
            if (member == "reshape2" || member == "reshape3" || member == "reshape4") { const auto n=(std::size_t)(member.back()-'0'); need(n,"Tensor."+member); for(std::size_t i=0;i<n;++i) usize(i); return makeType("Tensor"); }
            if (member == "transpose2") { need(0,"Tensor.transpose2"); return makeType("Tensor"); }
            if (member == "slice") { need(4,"Tensor.slice"); usize(0); usize(1); usize(2); usize(3); return makeType("Tensor"); }
            if (member == "fill") { need(1,"Tensor.fill"); f64(0); return makeType("void"); }
            if (member == "conv2d") { need(3,"Tensor.conv2d"); tensor(0); usize(1); usize(2); return makeType("Tensor"); }
            error(expr,"unknown Tensor method '" + member + "'");
        }
        if (isVector(target.get())) {
            if (field->field == "extractU64" || field->field == "extractI8" || field->field == "extractI16" || field->field == "extractI32") {
                if (expr->args.size()!=1) error(expr, "vector extract() takes one lane argument");
                checkExpr(expr->args[0].get(), makeType("u32").get());
                if (field->field == "extractU64") return makeType("u64");
                if (field->field == "extractI8") return makeType("i8");
                if (field->field == "extractI16") return makeType("i16");
                return makeType("i32");
            }
            if (field->field == "add" || field->field == "sub" || field->field == "and" || field->field == "or" || field->field == "xor" || field->field == "mul") {
                if (expr->args.size()!=1) error(expr, "vector arithmetic takes one vector argument");
                checkExpr(expr->args[0].get(), target.get());
                return cloneType(target.get());
            }
        }
        const bool targetWasMutableReference = target->isReference && target->isMutable;
        if (target->isReference) target->isReference = false;

        if (isView(target.get()) && field->field == "len") {
            if (!expr->args.empty()) error(expr, "len() takes no arguments");
            return makeType("usize");
        }
        if (target->name == "string" && !target->isArray) {
            const std::string member = field->field;
            if (member == "len") { if (!expr->args.empty()) error(expr,"len() takes no arguments"); return makeType("usize"); }
            if (member == "contains" || member == "startsWith" || member == "endsWith") { if (expr->args.size()!=1) error(expr,member+"() takes one string"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("bool"); }
            if (member == "find") { if (expr->args.size()!=1) error(expr,"find() takes one string"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("i64"); }
            if (member == "equalsIgnoreCase") { if (expr->args.size()!=1) error(expr,"equalsIgnoreCase() takes one string"); checkExpr(expr->args[0].get(),makeType("string").get()); return makeType("bool"); }
        }
        if (target->isArray) {
            // Lanner 4.0.0: a field chain rooted at a variable (`lx.tokens`, `ps.lx.pool`) can be
            // mutated in place through an owned local or a `&mut` reference to the struct.
            const auto fieldChainRoot = [](const Expr* e) -> const Expr* {
                while (e && e->kind == ExprKind::FieldAccess) e = e->target.get();
                return e && e->kind == ExprKind::Identifier ? e : nullptr;
            };
            const auto allowFieldChainMutation = [&](const Expr* targetExpr, const char* verb) -> bool {
                if (targetExpr->kind != ExprKind::FieldAccess) return false;
                const Expr* root = fieldChainRoot(targetExpr);
                if (!root) return false;
                auto* owner = symbols.resolve(root->strValue);
                if (!owner) return false;
                if (owner->type && owner->type->isReference) {
                    if (!owner->type->isMutable) error(expr, std::string(verb) + "() through an immutable reference; take '&mut'");
                    return true;
                }
                if (owner->isConst) error(expr, std::string("cannot ") + verb + " into a field of a const value");
                if (owner->memory.isMoved()) error(expr, std::string("cannot ") + verb + " into a field of a moved value");
                if (owner->memory.hasAnyBorrow()) error(expr, std::string("cannot ") + verb + " while the value has an active borrow/view");
                return true;
            };
            // Ergonomic dynamic-array constructors:
            //   []T.new()
            //   []T.with_capacity(n)
            // The receiver is intentionally restricted to the typed-empty array
            // literal so the type itself is the source of the element type.
            if (field->field == "new" || field->field == "with_capacity") {
                if (field->target->kind != ExprKind::ArrayLit ||
                    !field->target->args.empty() ||
                    field->target->elementTypeName.empty() ||
                    target->fixedArraySize) {
                    error(expr, "array." + field->field + "() is only available as []T." + field->field + "()");
                }
                if (field->field == "new") {
                    if (!expr->args.empty()) error(expr, "[]T.new() takes no arguments");
                } else {
                    if (expr->args.size() != 1) error(expr, "[]T.with_capacity() takes exactly one argument");
                    checkExpr(expr->args[0].get(), makeType("usize").get());
                }
                return cloneType(target.get());
            }
            if (field->field == "isEmpty") {
                if (!expr->args.empty()) error(expr, "isEmpty() takes no arguments");
                return makeType("bool");
            }
            if (field->field == "len") {
                if (!expr->args.empty()) error(expr, "len() takes no arguments");
                return makeType("usize");
            }
            if (field->field == "capacity") {
                if (!expr->args.empty()) error(expr, "capacity() takes no arguments");
                return makeType("usize");
            }
            if (field->field == "reserve") {
                if (target->fixedArraySize) error(expr, "fixed arrays have no reserve()");
                if (expr->args.size() != 1) error(expr, "reserve() takes exactly one argument");
                if (field->target->kind == ExprKind::Identifier) {
                    if (!targetWasMutableReference) {
                        if (auto* owner = symbols.resolve(field->target->strValue)) {
                            if (owner->isConst) error(expr, "cannot reserve into const array");
                            if (owner->memory.isMoved()) error(expr, "cannot reserve moved array");
                            if (owner->memory.hasAnyBorrow()) error(expr, "cannot reserve while the array has an active borrow/view");
                        }
                    }
                } else if (!targetWasMutableReference && !allowFieldChainMutation(field->target.get(), "reserve")) {
                    error(expr, "reserve() requires an owned array, a field of an owned/&mut struct, or &mut []T");
                }
                checkExpr(expr->args[0].get(), makeType("usize").get());
                return makeType("void");
            }
            if (field->field == "pop") {
                // Lanner 4.0.0: removes and returns the last element; traps on an empty array.
                if (target->fixedArraySize) error(expr, "fixed arrays have no pop()");
                if (!expr->args.empty()) error(expr, "pop() takes no arguments");
                auto elem = cloneType(target.get());
                elem->isArray = false;
                elem->fixedArraySize.reset();
                elem->origin = {};
                elem->isReference = false;
                elem->isMutable = false;
                if (!isCopyType(elem.get())) error(expr, "pop() is available for arrays of copy element types (integers, floats, bool, char)");
                if (field->target->kind == ExprKind::Identifier) {
                    if (!targetWasMutableReference) {
                        if (auto* owner = symbols.resolve(field->target->strValue)) {
                            if (owner->isConst) error(expr, "cannot pop from const array");
                            if (owner->memory.isMoved()) error(expr, "cannot pop from moved array");
                            if (owner->memory.hasAnyBorrow()) error(expr, "cannot pop while the array has an active borrow/view");
                        }
                    }
                } else if (!targetWasMutableReference && !allowFieldChainMutation(field->target.get(), "pop")) {
                    error(expr, "pop() requires an owned array, a field of an owned/&mut struct, or &mut []T");
                }
                return elem;
            }
            if (field->field == "push") {
                if (target->fixedArraySize) error(expr, "fixed arrays have no push(); use an index assignment");
                if (expr->args.size() != 1) error(expr, "push() takes exactly one argument");

                // Mutating a dynamic array requires exclusive access. A direct local
                // is mutable unless it is const/borrowed; a &mut []T target is the
                // explicit escape hatch for helper functions.
                if (field->target->kind == ExprKind::Identifier) {
                    if (!targetWasMutableReference) {
                        if (auto* owner = symbols.resolve(field->target->strValue)) {
                            if (owner->isConst) error(expr, "cannot push into const array");
                            if (owner->memory.isMoved()) error(expr, "cannot push into moved array");
                            if (owner->memory.hasAnyBorrow()) error(expr, "can't add to this array while a view of it is still in use. Finish using the view first.");
                        }
                    }
                } else if (targetWasMutableReference) {
                    // Allowed through an explicit &mut reference.
                } else if (allowFieldChainMutation(field->target.get(), "push")) {
                    // Allowed through a field chain rooted at an owned local or a &mut struct.
                } else {
                    error(expr, "push() requires an owned array, a field of an owned/&mut struct, or &mut []T");
                }

                auto elem = cloneType(target.get());
                elem->isArray = false;
                elem->fixedArraySize.reset();
                elem->origin = {};
                elem->isReference = false;
                elem->isMutable = false;
                checkExpr(expr->args[0].get(), elem.get());
                rejectBorrowedOwnerProjection(expr->args[0].get(), elem.get(), "push()");
                // push() stores the value inside the owning array, so an owned
                // identifier passed as the element is moved into the collection.
                if (expr->args[0]->kind == ExprKind::Identifier && !isCopyType(elem.get())) {
                    if (auto* source = symbols.resolve(expr->args[0]->strValue)) {
                        rejectMoveWhileBorrowed(source, expr->args[0].get(), "push()");
                        markOwnershipMoved(source, expr->args[0].get());
                    }
                }
                if (field->target->kind == ExprKind::Identifier) {
                    if (auto* destination = symbols.resolve(field->target->strValue)) {
                        mergeNestedOrigins(destination->type, expr->args[0]->checkedType.get());
                    }
                }
                return makeType("void");
            }
        }
        error(expr, "unknown member call '" + field->field + "'");
    }

    error(expr, "only direct functions and built-in collection methods can be called");
}

std::unique_ptr<TypeNode> TypeChecker::checkFieldAccess(const Expr* expr) {
    if (expr->target->kind == ExprKind::Identifier) {
        const std::string& targetName = expr->target->strValue;
        if (!symbols.resolve(targetName)) {
            if (enums.count(targetName)) {
                for (const auto& v : enums.at(targetName)->variants) {
                    if (v.name == expr->field) return makeType(targetName);
                }
                error(expr, "enum '" + targetName + "' has no variant '" + expr->field + "'");
            }
            // Type-qualified constants are intentionally allowed for nominal types.
            // This keeps older error-code style APIs such as Error.NotFound valid,
            // while real enums receive full variant validation above.
            if (structs.count(targetName)) return makeType(targetName);
        }
    }

    std::unique_ptr<TypeNode> target;
    if (expr->target->kind == ExprKind::Identifier) {
        auto* owner = symbols.resolve(expr->target->strValue);
        if (!owner) error(expr, "unknown value '" + expr->target->strValue + "'");
        if (owner->memory.isMoved()) error(expr, "'" + expr->target->strValue + "' was already moved, so it can't be used here");
        const std::string place = borrowPlace(expr);
        recordBorrowAccess(owner, lanner::sema::BorrowCfgEventKind::SharedAccess, expr, place);
        if (!lanner::memory::mayAccess(owner->memory, lanner::memory::BorrowMode::Shared, place)) {
            error(expr, "cannot access '" + place + "' while a conflicting mutable borrow is active");
        }
        target = cloneType(owner->type);
    } else {
        target = inferExprType(expr->target.get());
    }
    if (target->isReference) target->isReference = false;
    if (target->isArray || isView(target.get())) error(expr, "collection values expose methods through calls, not fields");

    auto it = structs.find(target->name);
    if (it == structs.end()) error(expr, "type '" + typeToString(target.get()) + "' has no field '" + expr->field + "'");
    for (const auto& f : it->second->fields) {
        if (f.name == expr->field) return cloneType(f.type.get());
    }
    error(expr, "struct '" + target->name + "' has no field '" + expr->field + "'");
}

// `name[b: e]` with an identifier lower bound parses as a struct literal because it shares
// the `Name[field: value]` syntax. When no struct of that name exists but a binding of that
// name holds an array or View, the source is really a slice expression: rewrite the node in
// place into `name[b: e]` so the slice rules (usize bounds, range checks) apply and the
// diagnostic is an index-type error instead of a bogus "unknown struct".
bool TypeChecker::reinterpretStructLitAsSlice(const Expr* expr) {
    if (expr->kind != ExprKind::StructLit || expr->fields.size() != 1) return false;
    Symbol* source = symbols.resolve(expr->structName);
    if (!source || !source->type || source->memory.isMoved()) return false;
    if (!source->type->isArray && !isView(source->type)) return false;
    auto* mutableExpr = const_cast<Expr*>(expr);
    auto lower = std::make_unique<Expr>();
    lower->kind = ExprKind::Identifier;
    lower->line = expr->line;
    lower->column = expr->column;
    lower->strValue = expr->fields.front().first;
    mutableExpr->target = std::make_unique<Expr>();
    mutableExpr->target->kind = ExprKind::Identifier;
    mutableExpr->target->line = expr->line;
    mutableExpr->target->column = expr->column;
    mutableExpr->target->strValue = expr->structName;
    mutableExpr->args.push_back(std::move(lower));
    mutableExpr->args.push_back(std::move(mutableExpr->fields.front().second));
    mutableExpr->fields.clear();
    mutableExpr->structName.clear();
    mutableExpr->kind = ExprKind::Slice;
    return true;
}

std::unique_ptr<TypeNode> TypeChecker::checkStructLiteral(const Expr* expr) {
    auto it = structs.find(expr->structName);
    if (it == structs.end()) {
        if (reinterpretStructLitAsSlice(expr)) return checkExpr(expr, nullptr);
        error(expr, "unknown struct '" + expr->structName + "'");
    }

    std::map<std::string, const Expr*> supplied;
    for (const auto& f : expr->fields) {
        if (!supplied.emplace(f.first, f.second.get()).second) error(expr, "field '" + f.first + "' is specified more than once");
    }
    auto result = makeType(expr->structName);
    for (const auto& f : it->second->fields) {
        auto fit = supplied.find(f.name);
        if (fit == supplied.end()) error(expr, "missing field '" + f.name + "' in struct literal");
        auto fieldType = checkExpr(fit->second, f.type.get());
        mergeNestedOrigins(result.get(), fieldType.get());
        appendOriginsAtProjection(result.get(), f.name, fieldType.get());
        rejectBorrowedOwnerProjection(fit->second, f.type.get(), "struct literal");
        // Struct construction transfers ownership of owned field values.
        if (fit->second->kind == ExprKind::Identifier && !isCopyType(f.type.get())) {
            if (auto* source = symbols.resolve(fit->second->strValue)) {
                rejectMoveWhileBorrowed(source, fit->second, "struct literal");
                markOwnershipMoved(source, fit->second);
            }
        }
    }
    if (supplied.size() != it->second->fields.size()) error(expr, "unknown field in struct literal");
    result->nestedOriginsProjectionComplete = true;
    refreshFlatNestedOrigins(result.get());

    return result;
}

std::unique_ptr<TypeNode> TypeChecker::checkIsMatch(const Expr* expr) {
    auto result = inferExprType(expr->left.get());
    if (expr->matchKind == "Some") {
        if (!result->isOptional) error(expr, "'is Some' requires an Optional value");
        return makeType("bool");
    }
    if (!isResult(result.get())) error(expr, "'is Ok/Err' requires a Result value");
    if (expr->matchKind != "Ok" && expr->matchKind != "Err") error(expr, "unknown Result match kind");
    return makeType("bool");
}

std::unique_ptr<TypeNode> TypeChecker::checkResultLiteral(const Expr* expr, const TypeNode* expected) {
    if (!expected || !isResult(expected)) error(expr, "Ok(...) and Err(...) require a Result context");
    const bool ok = expr->kind == ExprKind::OkLit;
    const auto* payloadType = expected->generics[ok ? 0 : 1].get();
    auto payloadChecked = checkExpr(expr->value.get(), payloadType);
    auto resultType = cloneType(expected);
    mergeNestedOrigins(resultType.get(), payloadChecked.get());
    rejectBorrowedOwnerProjection(expr->value.get(), payloadType, ok ? "Ok(...)" : "Err(...)");

    // Constructing a Result consumes an owned non-copy payload just like a normal
    // function call or assignment. Without this, `return Ok(moves)` would leave the
    // source local alive and the backend could later clean it twice.
    if (expr->value->kind == ExprKind::Identifier && !isCopyType(payloadType)) {
        if (auto* source = symbols.resolve(expr->value->strValue)) {
            rejectMoveWhileBorrowed(source, expr->value.get(), "Result construction");
            markOwnershipMoved(source, expr->value.get());
        }
    }
    return resultType;
}

std::unique_ptr<TypeNode> TypeChecker::checkCast(const Expr* expr) {
    validateType(expr->castType.get(), expr->line);
    auto source = inferExprType(expr->value.get());
    const auto* dest = expr->castType.get();
    if ((source->isRawPointer || dest->isRawPointer) && unsafeDepth <= 0) {
        error(expr, "raw-pointer casts require an unsafe block");
    }
    const bool sourceFunctionPointer = source->name == "fn" && !source->isArray && !source->isReference && !source->isRawPointer;
    const bool destFunctionPointer = dest->name == "fn" && !dest->isArray && !dest->isReference && !dest->isRawPointer;
    if ((source->isRawPointer && dest->isRawPointer) ||
        (source->isRawPointer && isInteger(dest)) ||
        (isInteger(source.get()) && dest->isRawPointer) ||
        (sourceFunctionPointer && (dest->isRawPointer || isInteger(dest))) ||
        (destFunctionPointer && (source->isRawPointer || isInteger(source.get()))) ||
        (sourceFunctionPointer && destFunctionPointer) ||
        (source->isRawPointer && dest->name == "string" && !dest->isArray && !dest->isOptional && !dest->isReference) ||
        (source->name == "string" && !source->isArray && !source->isOptional && !source->isReference && dest->isRawPointer) ||
        (isNumeric(source.get()) && isNumeric(dest)) ||
        (isBoolean(source.get()) && isInteger(dest)) ||
        (isInteger(source.get()) && isBoolean(dest)) ||
        (isBoolean(source.get()) && isBoolean(dest))) {
        return cloneType(dest);
    }
    error(expr, "cannot cast " + typeToString(source.get()) + " to " + typeToString(dest));
}

std::unique_ptr<TypeNode> TypeChecker::checkLValue(const Expr* expr) {
    if (!expr) throw std::runtime_error("invalid assignment target");
    switch (expr->kind) {
        case ExprKind::Identifier: {
            auto* sym = symbols.resolve(expr->strValue);
            if (!sym) error(expr, "unknown assignment target '" + expr->strValue + "'");
            if (sym->isConst) error(expr, "cannot assign to const '" + expr->strValue + "'");
            if (sym->memory.isMoved()) error(expr, "cannot assign to moved value '" + expr->strValue + "'");
            recordBorrowAccess(sym, lanner::sema::BorrowCfgEventKind::ExclusiveAccess, expr, sym->name);
            if (sym->memory.hasAnyBorrow()) error(expr, "cannot modify '" + expr->strValue + "' while it is borrowed");

            // An identifier bound to &mut T denotes the borrowed T for lvalue
            // assignment. The reference binding itself is not rebound; the store
            // must land in the pointee. This also keeps `v = value` consistent with
            // field/index mutation through the same exclusive reference.
            auto target = cloneType(sym->type);
            if (target->isReference) {
                if (!target->isMutable) error(expr, "can't change this value through a read-only reference. Take the reference as mutable (&mut) to allow changes.");
                target->isReference = false;
                target->isMutable = false;
                target->origin = {};
                target->nestedOrigins.clear();
            }
            return target;
        }
        case ExprKind::FieldAccess: {
            ProjectionBaseGuard projectionBase(ownershipProjectionBaseDepth);
            std::unique_ptr<TypeNode> target;
            if (expr->target->kind == ExprKind::Identifier) {
                auto* owner = symbols.resolve(expr->target->strValue);
                if (!owner) error(expr, "unknown assignment owner '" + expr->target->strValue + "'");
                if (owner->memory.isMoved()) error(expr, "cannot modify a moved value");
                const auto place = borrowPlace(expr);
                recordBorrowAccess(owner, lanner::sema::BorrowCfgEventKind::ExclusiveAccess, expr, place);
                if (!lanner::memory::mayAccess(owner->memory, lanner::memory::BorrowMode::Exclusive, place)) {
                    error(expr, "cannot modify '" + place + "' while a conflicting borrow is active");
                }
                target = cloneType(owner->type);
            } else {
                target = inferExprType(expr->target.get());
            }
            if (target->isReference && !target->isMutable) error(expr, "can't change this value through a read-only reference. Take the reference as mutable (&mut) to allow changes.");
            auto fieldType = checkFieldAccess(expr);
            const_cast<Expr*>(expr)->checkedType = cloneType(fieldType.get());
            return fieldType;
        }
        case ExprKind::UnaryOp: {
            if (expr->op != "*") error(expr, "expression is not assignable");
            if (unsafeDepth <= 0) error(expr, "raw-pointer dereference requires an unsafe block");
            auto p = inferExprType(expr->value.get());
            if (!p->isRawPointer || !p->isMutable) error(expr, "cannot assign through a const raw pointer");
            auto pointee = cloneType(p.get());
            pointee->isRawPointer = false;
            pointee->isMutable = false;
            return pointee;
        }
        case ExprKind::Index: {
            auto target = inferExprType(expr->target.get());
            if (target->isRawPointer) {
                if (unsafeDepth <= 0) error(expr, "raw pointer indexing requires an unsafe block");
                if (!target->isMutable) error(expr, "cannot modify through a const raw pointer");
                if (target->name == "void") error(expr, "cannot index a void raw pointer");
                if (expr->args.size() != 1) error(expr, "raw pointer indexing requires one index");
                auto index = inferExprType(expr->args[0].get());
                if (!isInteger(index.get())) error(expr, "raw pointer index must be an integer");
                auto pointee = cloneType(target.get());
                pointee->isRawPointer = false; pointee->isMutable = false;
                return pointee;
            }
            if (target->name == "View") error(expr, "can't change this View: it is read-only. Use EditView to allow changes.");
            if (target->isReference) {
                if (!target->isMutable) error(expr, "can't change this value through a read-only reference. Take the reference as mutable (&mut) to allow changes.");
            } else if (target->name != "EditView") {
                const auto root = borrowRoot(expr->target.get());
                if (!root.empty()) {
                    if (auto* owner = symbols.resolve(root)) {
                        const auto place = borrowPlace(expr);
                        recordBorrowAccess(owner, lanner::sema::BorrowCfgEventKind::ExclusiveAccess, expr, place);
                        if (!lanner::memory::mayAccess(owner->memory, lanner::memory::BorrowMode::Exclusive, place)) {
                            error(expr, "cannot modify '" + place + "' while a conflicting borrow is active");
                        }
                    }
                }
            }
            return checkExpr(expr, nullptr);
        }
        default:
            error(expr, "expression is not assignable");
    }
}

void TypeChecker::checkStmt(const Stmt* stmt) {
    const FlowOutcomes outcomes = checkStmtFlow(stmt);
    if (outcomes.fallsThrough) {
        if (outcomes.fallthrough) restoreOwnership(*outcomes.fallthrough);
        return;
    }
    if (outcomes.returns) restoreOwnership(*outcomes.returns);
    else if (outcomes.breaks) restoreOwnership(*outcomes.breaks);
    else if (outcomes.continues) restoreOwnership(*outcomes.continues);
}

TypeChecker::FlowOutcomes TypeChecker::checkStmtFlow(const Stmt* stmt) {
    FlowOutcomes outcomes;
    if (!stmt) {
        outcomes.fallsThrough = true;
        outcomes.fallthrough = snapshotOwnership();
        return outcomes;
    }
    if (++stmtFlowDepth > 1024) {
        --stmtFlowDepth;
        throw std::runtime_error("Type error at " + std::to_string(stmt->line) + ":" +
                                 std::to_string(stmt->column) + ": statement nesting is too deep");
    }
    struct StmtFlowRollback { int& d; ~StmtFlowRollback() { --d; } } stmtFlowRollback{stmtFlowDepth};
    // Loop nesting is bounded explicitly, shared with the native checker (v12: 12, lifted
    // from 9 with the native's loop-analysis memo active; the native keeps a bounded-work
    // budget as its fail-closed backstop).
    const bool isLoopStmt = stmt->kind == StmtKind::While || stmt->kind == StmtKind::For;
    if (isLoopStmt && loopFlowDepth >= 12) {
        throw std::runtime_error("Type error at " + std::to_string(stmt->line) + ":" +
                                 std::to_string(stmt->column) + ": loop nesting is too deep (limit 12)");
    }
    if (isLoopStmt) ++loopFlowDepth;
    struct LoopFlowRollback { int& d; bool active; ~LoopFlowRollback() { if (active) --d; } } loopFlowRollback{loopFlowDepth, isLoopStmt};

    const Stmt* previousOwnershipTraceStmt = currentOwnershipTraceStmt;
    const Stmt* previousBorrowTraceStmt = currentBorrowTraceStmt;
    currentOwnershipTraceStmt = stmt;
    currentBorrowTraceStmt = stmt;
    struct OwnershipTraceScope {
        const Stmt*& ownershipCurrent;
        const Stmt* previousOwnership;
        const Stmt*& borrowCurrent;
        const Stmt* previousBorrow;
        ~OwnershipTraceScope() {
            ownershipCurrent = previousOwnership;
            borrowCurrent = previousBorrow;
        }
    } ownershipTraceScope{currentOwnershipTraceStmt, previousOwnershipTraceStmt,
                          currentBorrowTraceStmt, previousBorrowTraceStmt};

    bool explicitFlow = false;
    switch (stmt->kind) {
        case StmtKind::UnsafeBlock: {
            ++unsafeDepth;
            try {
                outcomes = checkBlockFlow(stmt->body);
                --unsafeDepth;
            } catch (...) {
                --unsafeDepth;
                throw;
            }
            explicitFlow = true;
            break;
        }

        case StmtKind::ExprStmt:
            inferExprType(stmt->expr.get());
            // `trap()` lowers to `llvm.trap` followed by `unreachable`; it has
            // no runtime fallthrough edge. Preserving that fact here is
            // important for guarded ownership transfers whose matching path
            // traps while the tag-mismatch path continues with the source owner.
            if (stmt->expr && stmt->expr->kind == ExprKind::Call &&
                stmt->expr->callee && stmt->expr->callee->kind == ExprKind::Identifier &&
                stmt->expr->callee->strValue == "trap") {
                outcomes.fallsThrough = false;
                explicitFlow = true;
            }
            break;

        case StmtKind::Assign:
        case StmtKind::ConstAssign: {
            const Expr* targetExpr = stmt->expr ? stmt->expr.get() : nullptr;
            Symbol* existing = nullptr;
            if (!targetExpr && !stmt->assignTarget.empty()) {
                // Plain assignment updates the nearest visible binding. A new local is
                // created only when no visible binding exists. This avoids accidental
                // shadowing inside if/while/for scopes and matches ordinary language intuition.
                existing = stmt->declaredType ? symbols.currentScope()->resolveLocal(stmt->assignTarget)
                                              : symbols.resolve(stmt->assignTarget);
            }

            // Replacing an owned value while a view or reference into it is still live would leave that
            // view pointing at freed or reused memory. Same rule as push()/pop(): the owner must have no
            // active borrow when it is reassigned.
            if (existing && !stmt->declaredType && existing->type && !existing->type->isReference &&
                existing->memory.hasAnyBorrow()) {
                error(stmt->assignValue.get(), "can't replace this value while a view or reference to it is still in use. Finish using that view first.");
            }
            std::unique_ptr<TypeNode> targetType;
            // `name = value` is a pointee write when `name` is an existing
            // mutable reference. Keep that distinct from replacing/reinitializing
            // the local reference binding itself; the latter needs an explicit
            // typed declaration in the current syntax.
            bool assignmentThroughReference = false;
            if (targetExpr) targetType = checkLValue(targetExpr);
            else if (existing && existing->isConst) {
                throw std::runtime_error("Assignment at line " + std::to_string(stmt->line) +
                                         " modifies const '" + stmt->assignTarget + "'");
            } else if (existing && existing->type && existing->type->isReference && !stmt->declaredType) {
                // A plain identifier assignment to &mut T mutates the pointee; it
                // never rebinds the reference itself. Reuse the same transparent
                // lvalue rule as checkLValue(identifier), and preserve that fact
                // through the state update below.
                assignmentThroughReference = true;
                targetType = cloneType(existing->type);
                if (!targetType->isMutable) {
                    throw std::runtime_error("Assignment at line " + std::to_string(stmt->line) +
                                             " modifies through a read-only reference '" + stmt->assignTarget + "'");
                }
                targetType->isReference = false;
                targetType->isMutable = false;
                targetType->origin = {};
                targetType->nestedOrigins.clear();
            }

            // A write through a `&mut` holder is an exclusive access to the holder's owner, made through the
            // holder. The holder keeps its own borrow records (memory.borrow / alternateBorrows), so attribute
            // the write to each of them. That keeps the borrow live up to this statement: a shared access
            // earlier while the holder is still used later is a conflict (`*m = 2` is a use of `m`).
            if (assignmentThroughReference && existing) {
                std::vector<lanner::memory::BorrowRecord> holderRecords;
                if (existing->memory.borrow) holderRecords.push_back(*existing->memory.borrow);
                holderRecords.insert(holderRecords.end(), existing->memory.alternateBorrows.begin(),
                                     existing->memory.alternateBorrows.end());
                for (const auto& record : holderRecords) {
                    auto* pointeeOwner = symbols.resolve(record.ownerBinding);
                    if (!pointeeOwner) continue;
                    lanner::sema::BorrowCfgEvent event;
                    event.kind = lanner::sema::BorrowCfgEventKind::ExclusiveAccess;
                    event.ownerBindingId = pointeeOwner->bindingId;
                    event.ownerName = pointeeOwner->name;
                    event.place = record.place;
                    event.throughBorrowerTokenId = record.borrowerTokenId;
                    event.line = stmt->line;
                    event.sourceExpression = stmt->assignValue.get();
                    recordBorrowEvent(std::move(event));
                }
            }
            // A plain `name = value` that writes an owner's storage directly needs the same exclusive-access
            // check as any other lvalue. Writing through a reference binding (assignmentThroughReference) writes
            // the borrowed pointee, and that conflict is checked at the borrow itself.
            if (!targetExpr && existing && !assignmentThroughReference && !isView(existing->type)) {
                recordBorrowAccess(existing, lanner::sema::BorrowCfgEventKind::Rebind,
                                   nullptr, existing->name);
                // Shared borrows (&T, View) observe the same storage, so a whole-value rebind is safe while
                // they are live. Only an exclusive borrow (&mut, EditView) excludes every other access.
                if (existing->memory.hasExclusiveBorrow()) {
                    throw std::runtime_error("cannot modify '" + stmt->assignTarget + "' at line " +
                                             std::to_string(stmt->line) + " while it is mutably borrowed");
                }
            }

            std::unique_ptr<TypeNode> rhs;
            if (stmt->declaredType) {
                validateType(stmt->declaredType.get(), stmt->line);
                rhs = checkExpr(stmt->assignValue.get(), stmt->declaredType.get());
            } else if (targetType) {
                rhs = checkExpr(stmt->assignValue.get(), targetType.get());
            } else if (existing) {
                teachLiteralDefault(stmt->assignTarget, existing->type, stmt->assignValue.get());
                rhs = checkExpr(stmt->assignValue.get(), existing->type);
            } else {
                rhs = inferExprType(stmt->assignValue.get());
            }

            if (targetExpr) {
                if (!compatible(rhs.get(), targetType.get())) {
                    throw std::runtime_error("Assignment at line " + std::to_string(stmt->line) +
                                             " has incompatible target and value types");
                }
                // Assignment into a field/index transfers ownership of an owned
                // identifier into the destination slot. The destination expression
                // itself is not a local binding, but the source still must be marked moved.
                rejectBorrowedOwnerProjection(stmt->assignValue.get(), rhs.get(), "assignment");
                rejectStaticMove(stmt->assignValue.get());
                if (stmt->assignValue->kind == ExprKind::Identifier &&
                    !rhs->isReference && !isView(rhs.get()) && !isCopyType(rhs.get())) {
                    if (auto* source = symbols.resolve(stmt->assignValue->strValue)) {
                        rejectMoveWhileBorrowed(source, stmt->assignValue.get(), "assignment");
                        markOwnershipMoved(source, stmt->assignValue.get());
                    }
                }
                const std::string destinationRoot = borrowRoot(stmt->expr.get());
                if (!destinationRoot.empty()) {
                    if (auto* destination = symbols.resolve(destinationRoot)) {
                        if (const auto destinationDepth = scopeDepthOfBinding(destination)) {
                            rejectScopedBorrowEscape(rhs.get(), *destinationDepth, stmt->assignValue.get(), "field assignment");
                        }
                        const std::string destinationPlace = borrowPlace(stmt->expr.get());
                        const std::string rootPrefix = destination->name + ".";
                        if (destination->type && destinationPlace.compare(0, rootPrefix.size(), rootPrefix) == 0 &&
                            destinationPlace.find('[') == std::string::npos &&
                            destinationPlace.find(':') == std::string::npos) {
                            replaceNestedOriginsAtProjection(destination->type,
                                destinationPlace.substr(rootPrefix.size()), rhs.get());
                        } else {
                            mergeNestedOrigins(destination->type, rhs.get());
                        }
                        if (destination->type && !destination->type->isReference &&
                            !isView(destination->type) && stmt->expr->kind == ExprKind::FieldAccess) {
                            const auto destinationPath = namedOwnershipPath(destination, stmt->expr.get());
                            if (destinationPath && !destinationPath->empty()) {
                                lanner::memory::OwnershipState ancestorState =
                                    lanner::memory::OwnershipState::Live;
                                if (!lanner::sema::initializeOwnershipPlace(
                                        immediateOwnershipPlaces, destination->bindingId,
                                        *destinationPath, &ancestorState)) {
                                    error(stmt->expr.get(), "cannot assign into a field of a moved value");
                                }
                                recordOwnershipEvent(destination, OwnershipTraceKind::Initialize,
                                                     stmt->line, stmt->expr.get());
                                // The projection expression identifies the place, but
                                // initialization occurs after RHS evaluation. Keep this
                                // event on the statement node instead of attaching it to
                                // the lvalue's AST traversal edge.
                                ownershipTrace[currentOwnershipTraceStmt].back().sourceExpression = nullptr;
                            }
                        }
                    }
                }
                break;
            }

            if (existing && !compatible(rhs.get(), targetType ? targetType.get() : existing->type)) {
                throw std::runtime_error("Assignment at line " + std::to_string(stmt->line) +
                                         " changes type of '" + stmt->assignTarget + "'");
            }

            if (assignmentThroughReference) {
                // We can replace a whole pointee only when its stored value does
                // not carry nested borrow tokens that this bounded analysis cannot
                // reattach to the destination place. Owned aggregates without such
                // origins are supported; the LLVM backend drops the previous value
                // before storing the replacement.
                if (targetType && (targetType->isReference || isView(targetType.get()) ||
                                   !targetType->nestedOrigins.empty())) {
                    throw std::runtime_error("assignment through a reference to a reference/view-bearing value is unsupported at line " +
                                             std::to_string(stmt->line));
                }
                if (rhs->isReference || isView(rhs.get()) || !rhs->nestedOrigins.empty()) {
                    throw std::runtime_error("assignment through a reference cannot store a reference/view-bearing value at line " +
                                             std::to_string(stmt->line));
                }
                rejectBorrowedOwnerProjection(stmt->assignValue.get(), rhs.get(), "assignment");
                if (stmt->assignValue->kind == ExprKind::Identifier && !isCopyType(rhs.get())) {
                    if (auto* source = symbols.resolve(stmt->assignValue->strValue)) {
                        rejectMoveWhileBorrowed(source, stmt->assignValue.get(), "assignment");
                        markOwnershipMoved(source, stmt->assignValue.get());
                    }
                }
                // A reference's origin identifies the storage whose contents were
                // replaced. Preserve the new nested lifetime metadata there instead
                // of accidentally changing the reference symbol's own type.
                if (existing->type && existing->type->origin.valid()) {
                    if (auto* destination = symbols.resolve(existing->type->origin.binding)) {
                        mergeNestedOrigins(destination->type, rhs.get());
                    }
                }
                break;
            }

            const std::size_t destinationDepth = existing
                ? scopeDepthOfBinding(existing).value_or(symbols.depth() - 1)
                : symbols.depth() - 1;
            rejectScopedBorrowEscape(rhs.get(), destinationDepth, stmt->assignValue.get(), "assignment");
            rejectBorrowedOwnerProjection(stmt->assignValue.get(), rhs.get(), "assignment");
            if (stmt->assignValue->kind == ExprKind::Identifier && !rhs->isReference && !isView(rhs.get())) {
                if (auto* src = symbols.resolve(stmt->assignValue->strValue)) {
                    if (src->name == stmt->assignTarget) {
                        if (!isCopyType(rhs.get())) {
                            throw std::runtime_error("Assignment at line " + std::to_string(stmt->line) +
                                                     " moves a value into itself");
                        }
                            } else if (!isCopyType(rhs.get())) {
                        rejectMoveWhileBorrowed(src, stmt->assignValue.get(), "assignment");
                        markOwnershipMoved(src, stmt->assignValue.get());
                    }
                }
            }

            // An untyped binding takes the default i32. A literal that does not fit i32 must not be truncated
            // silently, so it is rejected with the fix spelled out. `-2147483648` fits.
            const bool untypedDefaultsToI32 = rhs->isUntypedLiteral && rhs->name == "i32" &&
                !rhs->isArray && !rhs->isReference && !rhs->isOptional;
            if (untypedDefaultsToI32 && stmt->assignValue) {
                const Expr* lit = stmt->assignValue.get();
                bool negated = false;
                if (lit->kind == ExprKind::UnaryOp && lit->op == "-" && lit->value) {
                    negated = true;
                    lit = lit->value.get();
                }
                if (lit->kind == ExprKind::IntLit) {
                    auto i32Type = makeType("i32");
                    const bool fits = (negated && lit->strValue == "2147483648") || literalFits(lit, i32Type.get());
                    if (!fits) {
                        error(stmt->assignValue.get(), "integer literal " + lit->strValue + " does not fit i32; declare the type, for example `" +
                              stmt->assignTarget + ": i64 = " + lit->strValue + "`");
                    }
                }
            }
            const std::string rhsBorrowOrigin = rhs->origin.binding;
            // A binding's type is a real type from here on: a literal-derived
            // i32/f64 default must not keep its contextual-conversion marker.
            const bool defaultedIntLiteral = rhs->isUntypedLiteral && rhs->name == "i32" &&
                !rhs->isArray && !rhs->isReference && !rhs->isOptional;
            rhs->isUntypedLiteral = false;
            typePool.push_back(std::move(rhs));
            Symbol sym;
            sym.name = stmt->assignTarget;
            sym.type = typePool.back().get();
            sym.declaredLine = stmt->line;
            sym.isConst = stmt->kind == StmtKind::ConstAssign;
            sym.literalDefault = defaultedIntLiteral;

            bool transferredBorrow = false;
            std::vector<lanner::memory::BorrowRecord> transferredBorrowRecords;
            Symbol* sourceSymbol = nullptr;
            if (stmt->assignValue->kind == ExprKind::Identifier) sourceSymbol = symbols.resolve(stmt->assignValue->strValue);
            rejectStaticMove(stmt->assignValue.get());
            if (sourceSymbol && !isCopyType(sym.type) &&
                (sourceSymbol->memory.borrow || !sourceSymbol->memory.alternateBorrows.empty())) {
                if (sourceSymbol->memory.borrow) {
                    transferredBorrowRecords.push_back(*sourceSymbol->memory.borrow);
                }
                transferredBorrowRecords.insert(transferredBorrowRecords.end(),
                    sourceSymbol->memory.alternateBorrows.begin(),
                    sourceSymbol->memory.alternateBorrows.end());
                sym.memory.borrow = sourceSymbol->memory.borrow;
                sym.memory.alternateBorrows = sourceSymbol->memory.alternateBorrows;
                sourceSymbol->memory.borrow.reset();
                sourceSymbol->memory.alternateBorrows.clear();
                markOwnershipMoved(sourceSymbol, stmt->assignValue.get());
                transferredBorrow = true;
            }

            // Ownership transfer creates a new local owner lifetime. Arena-backed
            // storage keeps its region origin; every ordinary owning value becomes
            // anchored to the destination binding after the move.
            if (sym.type && !sym.type->isReference && !isView(sym.type) &&
                sym.type->origin.kind != lanner::memory::StorageOriginKind::Arena) {
                sym.type->origin = lanner::memory::StorageOrigin{
                    lanner::memory::StorageOriginKind::Local, stmt->assignTarget};
            }

            Symbol* destinationSymbol = nullptr;
            if (existing) {
                // This is a whole-binding assignment (not a pointee write). It
                // reinitializes Moved/MaybeMoved locals only after the RHS has been
                // validated against the binding's established type. Runtime drop
                // flags decide whether an old value still exists on the executed
                // path, while this semantic state makes the new value Live.
                releaseBorrow(existing, lanner::sema::BorrowEndReason::Rebind);
                existing->type = sym.type;
                markOwnershipLive(existing, stmt->line);
                existing->memory.borrow = sym.memory.borrow;
                existing->memory.alternateBorrows = sym.memory.alternateBorrows;
                existing->isConst = sym.isConst;
                destinationSymbol = existing;
            } else {
                symbols.declare(stmt->assignTarget, sym);
                destinationSymbol = symbols.currentScope()->resolveLocal(stmt->assignTarget);
                if (destinationSymbol) {
                    trackOwnershipBinding(destinationSymbol);
                    recordOwnershipEvent(destinationSymbol, OwnershipTraceKind::Initialize, stmt->line);
                }
            }

            if (transferredBorrow && destinationSymbol) {
                // Token identity stays stable across a move, but its current
                // holder changes. The CFG uses this Transfer event to make an
                // End from the old lexical scope a no-op only on the path where
                // the token really moved outward.
                for (auto record : transferredBorrowRecords) {
                    const std::uint64_t from = record.holderBindingId != 0
                        ? record.holderBindingId : (sourceSymbol ? sourceSymbol->bindingId : record.borrowerTokenId);
                    record.holderBindingId = from;
                    lanner::sema::BorrowCfgEvent event;
                    event.kind = lanner::sema::BorrowCfgEventKind::Transfer;
                    event.record = record;
                    event.ownerBindingId = record.ownerId;
                    event.ownerName = record.ownerBinding;
                    event.place = record.place;
                    event.transferFromBindingId = from;
                    event.transferToBindingId = destinationSymbol->bindingId;
                    event.line = stmt->line;
                    recordBorrowEvent(std::move(event));
                }
                const auto rehome = [&](std::optional<lanner::memory::BorrowRecord>& record) {
                    if (record) record->holderBindingId = destinationSymbol->bindingId;
                };
                rehome(destinationSymbol->memory.borrow);
                for (auto& record : destinationSymbol->memory.alternateBorrows) {
                    record.holderBindingId = destinationSymbol->bindingId;
                }
            }

            const bool rhsIsBorrow = typePool.back()->isReference || isView(typePool.back().get());
            if (!rhsBorrowOrigin.empty() && rhsIsBorrow && !transferredBorrow) {
                const auto ownerName = rhsBorrowOrigin;
                if (auto* owner = symbols.resolve(ownerName)) {
                    Symbol* borrower = existing ? existing : symbols.currentScope()->resolveLocal(stmt->assignTarget);
                    // The place of `&mut p.x` is the operand `p.x`. A unary `&` expression has no place of its own,
                    // so using the expression directly would record the whole owner and lose field disjointness.
                    const Expr* borrowedExpr = stmt->assignValue.get();
                    if (borrowedExpr && borrowedExpr->kind == ExprKind::UnaryOp && borrowedExpr->value) {
                        borrowedExpr = borrowedExpr->value.get();
                    }
                    auto record = registerBorrow(owner, typePool.back().get(), ownerName,
                                                 borrowPlace(borrowedExpr),
                                                 borrower ? borrower->bindingId : 0);
                    if (borrower) {
                        borrower->memory.borrow = record;
                        borrower->memory.alternateBorrows.clear();
                    }
                }
            } else if (destinationSymbol && !rhsIsBorrow && !transferredBorrow &&
                       !typePool.back()->nestedOrigins.empty()) {
                registerAggregateBorrowOrigins(destinationSymbol, typePool.back().get());
            }
            break;
        }

        case StmtKind::Return:
            if (!currentReturnType) throw std::runtime_error("Return outside function at line " + std::to_string(stmt->line));
            if (!stmt->expr) {
                if (!isVoid(currentReturnType.get())) throw std::runtime_error("Missing return value at line " + std::to_string(stmt->line));
            } else {
                auto returned = checkExpr(stmt->expr.get(), currentReturnType.get());
                rejectBorrowedOwnerProjection(stmt->expr.get(), returned.get(), "return");
                if (stmt->expr->kind == ExprKind::Identifier && !returned->isReference && !isView(returned.get()) && !isCopyType(returned.get())) {
                    if (auto* source = symbols.resolve(stmt->expr->strValue)) {
                        rejectMoveWhileBorrowed(source, stmt->expr.get(), "return");
                        markOwnershipMoved(source, stmt->expr.get());
                    }
                }
                if (hasShortLivedNestedOrigin(returned.get())) {
                    throw std::runtime_error("can't return a reference to " + shortLivedOriginDescription(returned.get()) +
                                             ": it is gone when the function returns (line " + std::to_string(stmt->line) + "). Return the value itself instead.");
                }
                if (returned->isArray && returned->origin.kind == lanner::memory::StorageOriginKind::Arena) {
                    throw std::runtime_error("cannot return an arena-backed array from function at line " +
                                             std::to_string(stmt->line));
                }
                if (isView(returned.get()) && returned->origin.isShortLived()) {
                    throw std::runtime_error("cannot return a View that may reference a local value at line " +
                                             std::to_string(stmt->line));
                }
                if (returned->isReference || isView(returned.get())) {
                    std::string returnOwner = returned->origin.binding;
                    if (returnOwner.empty() && stmt->expr->kind == ExprKind::Identifier) {
                        if (auto* candidate = symbols.resolve(stmt->expr->strValue);
                            candidate && candidate->isParameter && candidate->type &&
                            (candidate->type->isReference || isView(candidate->type))) {
                            returnOwner = candidate->name;
                        }
                    }
                    if (!returnOwner.empty()) {
                        auto* owner = symbols.resolve(returnOwner);
                        const bool externalOwner = owner && owner->isParameter && owner->type &&
                            (owner->type->isReference || isView(owner->type));
                        if (!externalOwner) {
                            throw std::runtime_error("can't return a reference to the local variable '" + returnOwner + "': it is gone when the function returns (line " +
                                                     std::to_string(stmt->line) + "). Return the value itself instead.");
                        }
                        if (currentFunctionName.size()) recordReturnedBorrow(currentFunctionName, returnOwner, stmt->expr.get());
                    }
                }
            }
            outcomes.returns = snapshotOwnership();
            explicitFlow = true;
            break;

        case StmtKind::Continue:
        case StmtKind::Break:
            if (loopDepth == 0) throw std::runtime_error("loop control outside a loop at line " + std::to_string(stmt->line));
            if (stmt->kind == StmtKind::Break) outcomes.breaks = snapshotOwnership();
            else outcomes.continues = snapshotOwnership();
            explicitFlow = true;
            break;

        case StmtKind::If: {
            auto condition = inferExprType(stmt->expr.get());
            if (!isBoolean(condition.get())) throw std::runtime_error("If condition must be bool at line " + std::to_string(stmt->line));

            // Analyze both alternatives from the same incoming ownership AND
            // borrow state. Borrowes created/replaced in the first branch must
            // not leak into typechecking of the sibling branch; at the join,
            // however, a borrow from either reachable fallthrough path remains
            // active conservatively.
            const auto entryState = snapshotOwnership();
            const auto entryBorrowState = snapshotBorrowState();
            FlowOutcomes thenFlow;
            symbols.pushScope();
            try {
                thenFlow = checkBlockFlow(stmt->body);
                popCheckedScope();
            } catch (...) {
                popCheckedScope();
                throw;
            }
            const auto thenBorrowState = snapshotBorrowState();

            restoreOwnership(entryState);
            restoreBorrowState(entryBorrowState);
            FlowOutcomes elseFlow;
            BorrowSnapshot elseBorrowState = entryBorrowState;
            if (!stmt->elseBody.empty()) {
                symbols.pushScope();
                try {
                    elseFlow = checkBlockFlow(stmt->elseBody);
                    popCheckedScope();
                } catch (...) {
                    popCheckedScope();
                    throw;
                }
                elseBorrowState = snapshotBorrowState();
            } else {
                elseFlow.fallsThrough = true;
                elseFlow.fallthrough = entryState; // implicit no-op else
            }

            mergeFlowOutcomes(outcomes, thenFlow);
            mergeFlowOutcomes(outcomes, elseFlow);
            std::optional<BorrowSnapshot> fallthroughBorrows;
            if (thenFlow.fallsThrough) fallthroughBorrows = thenBorrowState;
            if (elseFlow.fallsThrough) {
                if (fallthroughBorrows) {
                    fallthroughBorrows = joinBorrowSnapshots(*fallthroughBorrows, elseBorrowState);
                } else {
                    fallthroughBorrows = elseBorrowState;
                }
            }
            if (fallthroughBorrows) restoreBorrowState(*fallthroughBorrows);
            explicitFlow = true;
            break;
        }

        case StmtKind::While: {
            auto condition = inferExprType(stmt->expr.get());
            if (!isBoolean(condition.get())) throw std::runtime_error("While condition must be bool at line " + std::to_string(stmt->line));
            const auto entryState = snapshotOwnership();
            const auto entryBorrowState = snapshotBorrowState();
            FlowOutcomes bodyFlow;
            symbols.pushScope();
            ++loopDepth;
            try {
                bodyFlow = checkBlockFlow(stmt->body);
                --loopDepth;
                popCheckedScope();
            } catch (...) {
                --loopDepth;
                popCheckedScope();
                throw;
            }
            const auto bodyBorrowState = snapshotBorrowState();

            // Body returns escape the loop. Break exits become post-loop
            // fallthrough. Ordinary fallthrough and continue feed the header.
            outcomes.returns = bodyFlow.returns;
            std::optional<OwnershipSnapshot> backedge = bodyFlow.fallthrough;
            if (bodyFlow.continues) {
                if (backedge) backedge = joinOwnershipSnapshots(*backedge, *bodyFlow.continues);
                else backedge = *bodyFlow.continues;
            }

            // Preserve the structured pass's post-loop summary for checking the
            // immediate continuation. After the function is typed, the whole-body
            // CFG solver iterates this loop to a true ownership fixed point and
            // validates reads/moves on later iterations.
            OwnershipSnapshot headerState = entryState;
            if (backedge) headerState = joinOwnershipSnapshots(entryState, *backedge);

            outcomes.fallsThrough = true;
            outcomes.fallthrough = headerState; // condition may become false on any iteration
            if (bodyFlow.breaks) {
                outcomes.fallthrough = joinOwnershipSnapshots(*outcomes.fallthrough, *bodyFlow.breaks);
            }
            if (bodyFlow.fallsThrough || bodyFlow.breaks || bodyFlow.continues) {
                restoreBorrowState(joinBorrowSnapshots(entryBorrowState, bodyBorrowState));
            } else {
                restoreBorrowState(entryBorrowState);
            }
            explicitFlow = true;
            break;
        }

        case StmtKind::For: {
            const auto isIntLiteral = [](const Expr* e) {
                return e && (e->kind == ExprKind::IntLit ||
                             (e->kind == ExprKind::UnaryOp && (e->op == "-" || e->op == "+") &&
                              e->value && e->value->kind == ExprKind::IntLit));
            };

            std::unique_ptr<TypeNode> elem;
            std::string iterableBorrowOrigin;
            if (stmt->rangeEnd) {
                // A literal bound adopts the other bound's integer type.
                std::unique_ptr<TypeNode> startType;
                std::unique_ptr<TypeNode> endType;
                if (isIntLiteral(stmt->iterable.get()) && !isIntLiteral(stmt->rangeEnd.get())) {
                    endType = inferExprType(stmt->rangeEnd.get());
                    startType = checkExpr(stmt->iterable.get(), endType.get());
                } else {
                    startType = inferExprType(stmt->iterable.get());
                    endType = checkExpr(stmt->rangeEnd.get(), startType.get());
                }
                if (!isInteger(startType.get()) || startType->isReference || startType->isArray || startType->isOptional ||
                    !isInteger(endType.get()) || endType->isReference || endType->isArray || endType->isOptional) {
                    throw std::runtime_error("range bounds must be integers at line " + std::to_string(stmt->line));
                }
                if (startType->name != endType->name) {
                    throw std::runtime_error("range bounds have different integer types (" + typeToString(startType.get()) +
                                             " and " + typeToString(endType.get()) + ") at line " + std::to_string(stmt->line));
                }
                elem = cloneType(startType.get());
                elem->isUntypedLiteral = false;
            } else {
                auto iterable = inferExprType(stmt->iterable.get());
                if (iterable->isArray) {
                    elem = cloneType(iterable.get());
                    elem->isArray = false;
                    elem->fixedArraySize.reset();
                } else if (isView(iterable.get())) {
                    elem = cloneType(iterable->generics[0].get());
                } else {
                    throw std::runtime_error("'for' iterable must be an array or View at line " + std::to_string(stmt->line));
                }
                iterableBorrowOrigin = !iterable->origin.binding.empty()
                    ? iterable->origin.binding : borrowRoot(stmt->iterable.get());
                elem->isReference = true;
                elem->isMutable = false;
                if (!iterableBorrowOrigin.empty()) {
                    if (auto* owner = symbols.resolve(iterableBorrowOrigin)) elem->origin = inferOrigin(owner, iterableBorrowOrigin);
                }
            }

            const auto entryState = snapshotOwnership();
            const auto entryBorrowState = snapshotBorrowState();
            FlowOutcomes bodyFlow;
            symbols.pushScope();
            try {
                typePool.push_back(std::move(elem));
                Symbol loopSymbol;
                loopSymbol.name = stmt->loopVar;
                loopSymbol.type = typePool.back().get();
                if (!iterableBorrowOrigin.empty() && !stmt->rangeEnd) {
                    loopSymbol.type->origin = symbols.resolve(iterableBorrowOrigin)
                        ? inferOrigin(symbols.resolve(iterableBorrowOrigin), iterableBorrowOrigin)
                        : lanner::memory::StorageOrigin{};
                }
                loopSymbol.declaredLine = stmt->line;
                loopSymbol.isConst = true;
                symbols.declare(stmt->loopVar, loopSymbol);
                if (auto* inserted = symbols.currentScope()->resolveLocal(stmt->loopVar)) {
                    trackOwnershipBinding(inserted);
                    recordOwnershipEvent(inserted, OwnershipTraceKind::LoopInitialize, stmt->line);
                }

                // Iteration exposes borrowed elements, keeping the owner
                // borrowed for the entire body. An EditView already owns an
                // exclusive borrow of the origin, so do not create a second one.
                if (!iterableBorrowOrigin.empty() && !stmt->rangeEnd) {
                    auto iterable = inferExprType(stmt->iterable.get());
                    if (!(isView(iterable.get()) && iterable->name == "EditView")) {
                        if (auto* owner = symbols.resolve(iterableBorrowOrigin)) {
                            if (auto* inserted = symbols.currentScope()->resolveLocal(stmt->loopVar)) {
                                auto record = registerBorrow(owner, typePool.back().get(), iterableBorrowOrigin,
                                                             borrowPlace(stmt->iterable.get()), inserted->bindingId);
                                inserted->memory.borrow = record;
                                inserted->memory.alternateBorrows.clear();
                            }
                        }
                    }
                }

                ++loopDepth;
                bodyFlow = checkBlockFlow(stmt->body);
                --loopDepth;
                popCheckedScope();
            } catch (...) {
                if (loopDepth > 0) --loopDepth;
                popCheckedScope();
                throw;
            }
            const auto bodyBorrowState = snapshotBorrowState();

            outcomes.returns = bodyFlow.returns;
            std::optional<OwnershipSnapshot> backedge = bodyFlow.fallthrough;
            if (bodyFlow.continues) {
                if (backedge) backedge = joinOwnershipSnapshots(*backedge, *bodyFlow.continues);
                else backedge = *bodyFlow.continues;
            }
            OwnershipSnapshot headerState = entryState;
            if (backedge) headerState = joinOwnershipSnapshots(entryState, *backedge);

            // Both range and collection loops may execute zero times. Breaks
            // are additional exits; continue is consumed into the backedge.
            outcomes.fallsThrough = true;
            outcomes.fallthrough = headerState;
            if (bodyFlow.breaks) {
                outcomes.fallthrough = joinOwnershipSnapshots(*outcomes.fallthrough, *bodyFlow.breaks);
            }
            if (bodyFlow.fallsThrough || bodyFlow.breaks || bodyFlow.continues) {
                restoreBorrowState(joinBorrowSnapshots(entryBorrowState, bodyBorrowState));
            } else {
                restoreBorrowState(entryBorrowState);
            }
            explicitFlow = true;
            break;
        }

        case StmtKind::Guard: {
            auto condition = inferExprType(stmt->guardCondition.get());
            if (!isBoolean(condition.get())) throw std::runtime_error("Guard condition must be bool at line " + std::to_string(stmt->line));
            const auto guardEntryState = snapshotOwnership();
            const auto guardEntryBorrowState = snapshotBorrowState();
            FlowOutcomes guardFlow;
            symbols.pushScope();
            try {
                if (stmt->guardCondition->kind == ExprKind::IsMatch) {
                    const Expr* subjectExpr = stmt->guardCondition->left.get();
                    auto subjectType = inferExprType(subjectExpr);
                    const bool optionalMatch = stmt->guardCondition->matchKind == "Some";
                    std::unique_ptr<TypeNode> bindingType;
                    if (optionalMatch) {
                        if (!subjectType->isOptional) error(stmt->guardCondition.get(), "'is Some' requires an Optional value");
                        bindingType = cloneType(subjectType.get());
                        bindingType->isOptional = false;
                    } else {
                        if (!isResult(subjectType.get())) error(stmt->guardCondition.get(), "'is Ok/Err' requires a Result value");
                        const std::size_t idx = stmt->guardCondition->matchKind == "Ok" ? 0 : 1;
                        bindingType = cloneType(subjectType->generics[idx].get());
                    }

                    Symbol binding;
                    binding.name = stmt->guardCondition->bindingName;
                    binding.declaredLine = stmt->line;
                    binding.isConst = true;

                    if (stmt->takesPayload) {
                        // An explicit `take` may consume only a named local owner. The
                        // whole sum value is invalidated on the matching path, so the
                        // payload can become the unique owner without aliasing the source.
                        if (!subjectExpr || subjectExpr->kind != ExprKind::Identifier) {
                            error(stmt->guardCondition.get(), "take payload extraction currently requires a named local Optional/Result owner");
                        }
                        auto* owner = symbols.resolve(subjectExpr->strValue);
                        if (!owner) error(subjectExpr, "take payload source must be a local owner");
                        rejectMoveWhileBorrowed(owner, subjectExpr, "take payload extraction");
                        if (bindingType->isReference || isView(bindingType.get()) || isExclusiveView(bindingType.get())) {
                            error(stmt->guardCondition.get(), "take payload extraction does not yet support reference or View payloads");
                        }
                        // Preserve conservative nested lifetime origins from the sum
                        // value on the extracted payload. The source type may merge
                        // origins from both Result arms, so this deliberately errs safe.
                        mergeNestedOrigins(bindingType.get(), subjectType.get());
                        markOwnershipMoved(owner, subjectExpr);
                        typePool.push_back(std::move(bindingType));
                        binding.type = typePool.back().get();
                        symbols.declare(binding.name, binding);
                        if (auto* inserted = symbols.currentScope()->resolveLocal(binding.name)) {
                            trackOwnershipBinding(inserted);
                            recordOwnershipEvent(inserted, OwnershipTraceKind::ConditionalInitialize, stmt->line);
                        }
                    } else if (!isCopyType(bindingType.get())) {
                        // Ordinary Result/Optional pattern guards borrow non-copy
                        // payloads; they never consume the containing value.
                        const std::string ownerName = borrowRoot(subjectExpr);
                        bindingType->isReference = true;
                        bindingType->isMutable = false;
                        if (auto* owner = symbols.resolve(ownerName)) bindingType->origin = inferOrigin(owner, ownerName);
                        typePool.push_back(std::move(bindingType));
                        binding.type = typePool.back().get();
                        symbols.declare(binding.name, binding);
                        if (auto* inserted = symbols.currentScope()->resolveLocal(binding.name)) {
                            trackOwnershipBinding(inserted);
                            recordOwnershipEvent(inserted, OwnershipTraceKind::ConditionalInitialize, stmt->line);
                        }
                        if (auto* owner = symbols.resolve(ownerName)) {
                            if (auto* inserted = symbols.currentScope()->resolveLocal(binding.name)) {
                                auto record = registerBorrow(owner, binding.type, ownerName,
                                                             borrowPlace(subjectExpr), inserted->bindingId);
                                inserted->memory.borrow = record;
                                inserted->memory.alternateBorrows.clear();
                            }
                        }
                    } else {
                        typePool.push_back(std::move(bindingType));
                        binding.type = typePool.back().get();
                        symbols.declare(binding.name, binding);
                        if (auto* inserted = symbols.currentScope()->resolveLocal(binding.name)) {
                            trackOwnershipBinding(inserted);
                            recordOwnershipEvent(inserted, OwnershipTraceKind::ConditionalInitialize, stmt->line);
                        }
                    }
                } else if (stmt->takesPayload) {
                    error(stmt->guardCondition.get(), "take requires an Optional/Result tagged payload match");
                }
                guardFlow = checkStmtFlow(stmt->guardBody.get());
                if (guardFlow.fallsThrough && !guardFlow.fallthrough) {
                    guardFlow.fallthrough = snapshotOwnership();
                }
                popCheckedScope();
            } catch (...) {
                popCheckedScope();
                throw;
            }
            const auto guardBodyBorrowState = snapshotBorrowState();

            // A guard may bypass its body. Its fallthrough state therefore
            // joins the untouched bypass with the body's fallthrough. Return,
            // break and continue remain distinct exits for the enclosing flow.
            outcomes.fallsThrough = true;
            outcomes.fallthrough = guardEntryState;
            if (guardFlow.fallthrough) {
                outcomes.fallthrough = joinOwnershipSnapshots(*outcomes.fallthrough,
                                                              *guardFlow.fallthrough);
            }
            if (guardFlow.fallsThrough) {
                restoreBorrowState(joinBorrowSnapshots(guardEntryBorrowState,
                                                       guardBodyBorrowState));
            } else {
                restoreBorrowState(guardEntryBorrowState);
            }
            outcomes.returns = guardFlow.returns;
            outcomes.breaks = guardFlow.breaks;
            outcomes.continues = guardFlow.continues;
            explicitFlow = true;
            break;
        }

        case StmtKind::ComptimeDecl: {
            if (!stmt->comptimeValue) {
                throw std::runtime_error("comptime declaration requires an initializer at line " + std::to_string(stmt->line));
            }
            // Local comptime values live in the current lexical scope and have no runtime
            // storage. Evaluate them now so later expressions can resolve them exactly like
            // global comptime declarations.
            ComptimeEvaluator evaluator(symbols);
            evaluator.evaluateAndDeclare(stmt);
            break;
        }
    }

    if (!explicitFlow) outcomes.fallsThrough = true;
    if (outcomes.fallsThrough && outcomes.fallthrough) restoreOwnership(*outcomes.fallthrough);
    else if (!outcomes.fallsThrough && outcomes.returns) restoreOwnership(*outcomes.returns);
    else if (!outcomes.fallsThrough && outcomes.breaks) restoreOwnership(*outcomes.breaks);
    else if (!outcomes.fallsThrough && outcomes.continues) restoreOwnership(*outcomes.continues);
    return outcomes;
}
