#pragma once

#include "symbol_table.hpp"
#include "ownership_cfg.hpp"
#include "../parser/ast.hpp"
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <cstddef>
#include <string>
#include <vector>

class TypeChecker {
public:
    explicit TypeChecker(SymbolTable& symtab) : symbols(symtab) {}

    void setTargetTriple(const std::string& triple);
    void checkProgram(Program& program);
    // Declaration-level validation only (comptime globals, top-level registration, struct/enum/
    // function-signature/static type checks). Stops before any expression checking; this is the
    // stage the Lanner-written typechecker is differential-tested against (`--dump-decls`).
    void checkDeclarations(Program& program);
    void checkFunction(FunctionDecl& fn);
    void checkStmt(const Stmt* stmt);
    std::unique_ptr<TypeNode> inferExprType(const Expr* expr);

    static std::string typeToString(const TypeNode* type);
    static bool typesEqual(const TypeNode* a, const TypeNode* b);
    static bool isCopyType(const TypeNode* type);

private:
    SymbolTable& symbols;
    std::vector<std::unique_ptr<TypeNode>> typePool;
    std::map<std::string, FunctionDecl*> functions;
    std::map<std::string, StructDecl*> structs;
    std::map<std::string, EnumDecl*> enums;
    std::map<std::string, StaticDecl*> statics;
    // When a function returns a reference/view whose lifetime is tied to one of
    // its reference/view parameters, record that parameter index so the caller
    // can reattach the borrow provenance to the caller's owner.
    std::map<std::string, std::size_t> functionReturnBorrowParam;
    // Borrows held by the arguments of the user-function calls currently being checked. An entry lives
    // from its argument until that call's argument list is complete, so later arguments of the same
    // call cannot conflict with it.
    struct ArgumentBorrow {
        std::string owner;
        lanner::memory::BorrowMode mode;
        std::string place;
    };
    std::vector<ArgumentBorrow> argumentBorrows_;
    std::string currentFunctionName;
    std::unique_ptr<TypeNode> currentReturnType;
    int loopDepth = 0;
    int unsafeDepth = 0;
    // Recursion depth of checkExpr; guards the C++ stack against
    // pathologically nested expressions the parser let through.
    int exprCheckDepth = 0;
    bool declarationsOnly = false;
    int pointerBits = 64;
    std::string targetTriple;
    std::size_t currentStmtSerial = 0;
    std::map<std::string, std::size_t> lastUseByName;
    struct OwnershipSnapshot {
        // Root binding states remain mirrored in Symbol::memory for existing
        // borrow/assignment checks. `places` carries exact projection facts and
        // is joined/restored beside roots at every structured control-flow edge.
        lanner::sema::OwnershipStateMap bindings;
        lanner::sema::OwnershipPlaceStateMap places;
    };
    struct BorrowSnapshotEntry {
        std::vector<lanner::memory::BorrowRecord> held;
        std::vector<lanner::memory::BorrowRecord> active;
    };
    using BorrowSnapshot = std::map<std::uint64_t, BorrowSnapshotEntry>;
    using OwnershipTraceKind = lanner::sema::OwnershipEventKind;
    using OwnershipTrace = std::map<const Stmt*, std::vector<lanner::sema::OwnershipEvent>>;
    using BorrowTrace = std::map<const Stmt*, std::vector<lanner::sema::BorrowCfgEvent>>;
    OwnershipTrace ownershipTrace;
    BorrowTrace borrowTrace;
    lanner::sema::OwnershipPlaceStateMap immediateOwnershipPlaces;
    // Positive while a field expression is being used only to reach a deeper
    // projection. Such a base must have live ancestors, but may contain a
    // separately moved descendant that is not being read as a whole.
    int ownershipProjectionBaseDepth = 0;
    const Stmt* currentOwnershipTraceStmt = nullptr;
    const Stmt* currentBorrowTraceStmt = nullptr;
    // Every checked statement can leave control flow through one of four
    // distinct channels. Loops consume Break/Continue and feed Continue plus
    // ordinary fallthrough back to their header; Return escapes the function.
    struct FlowOutcomes {
        bool fallsThrough = false;
        // Simple statements need no copied snapshot: they leave the checker in
        // their fallthrough state. Structured statements attach a snapshot when
        // branch/loop states must be restored or joined by an enclosing block.
        std::optional<OwnershipSnapshot> fallthrough;
        std::optional<OwnershipSnapshot> returns;
        std::optional<OwnershipSnapshot> breaks;
        std::optional<OwnershipSnapshot> continues;
    };

    static const std::set<std::string> primitiveTypes;

    void registerTopLevel(Program& program);
    void validateType(TypeNode* type, int line);
    void checkFunctionSignature(const FunctionDecl& fn);
    bool isExternAbiType(const TypeNode* type) const;
    void checkStructDecl(const StructDecl& st);
    void checkEnumDecl(const EnumDecl& en) const;
    void checkStaticDecl(StaticDecl& st);
    bool checkBlock(const std::vector<std::unique_ptr<Stmt>>& body);
    FlowOutcomes checkBlockFlow(const std::vector<std::unique_ptr<Stmt>>& body);
    FlowOutcomes checkStmtFlow(const Stmt* stmt);
    // Statement nesting in the flow pass. Bounded well below the C++ stack budget so deep blocks
    // get a diagnostic instead of a SIGSEGV (each level costs several KB of recursion).
    int stmtFlowDepth = 0;
    // Loop nesting in the flow pass, shared with the native checker's limit (v12: 12).
    int loopFlowDepth = 0;
    static OwnershipSnapshot joinOwnershipSnapshots(const OwnershipSnapshot& left,
                                                      const OwnershipSnapshot& right);
    BorrowSnapshot snapshotBorrowState() const;
    void restoreBorrowState(const BorrowSnapshot& snapshot);
    static BorrowSnapshot joinBorrowSnapshots(const BorrowSnapshot& left,
                                               const BorrowSnapshot& right);
    void mergeFlowOutcomes(FlowOutcomes& destination, const FlowOutcomes& source);
    void recordOwnershipEvent(const Symbol* symbol, OwnershipTraceKind kind, int line = 0,
                              const Expr* sourceExpression = nullptr);
    // A non-Copy static is a global with no move state, so using it by value must be rejected.
    void rejectStaticMove(const Expr* value);
    void markOwnershipMoved(Symbol* symbol, const Expr* cause = nullptr);
    void markOwnershipLive(Symbol* symbol, int line = 0);
    void trackOwnershipBinding(const Symbol* symbol);
    void validateOwnershipRead(const Expr* expr) const;
    void verifyFunctionOwnershipCfg(const FunctionDecl& fn, const OwnershipSnapshot& initialState);
    void recordBorrowEvent(lanner::sema::BorrowCfgEvent event);
    void recordBorrowAccess(const Symbol* owner, lanner::sema::BorrowCfgEventKind kind,
                            const Expr* expr, const std::string& place = {});

    std::unique_ptr<TypeNode> checkExpr(const Expr* expr, const TypeNode* expected);
    void teachLiteralDefault(const std::string& name, const TypeNode* target, const Expr* value);
    std::unique_ptr<TypeNode> checkBinaryOp(const Expr* expr, const TypeNode* expected = nullptr);
    std::unique_ptr<TypeNode> checkCall(const Expr* expr, const TypeNode* expected);
    std::unique_ptr<TypeNode> checkFieldAccess(const Expr* expr);
    std::unique_ptr<TypeNode> checkStructLiteral(const Expr* expr);
    bool reinterpretStructLitAsSlice(const Expr* expr);
    std::unique_ptr<TypeNode> checkIsMatch(const Expr* expr);
    std::unique_ptr<TypeNode> checkResultLiteral(const Expr* expr, const TypeNode* expected);
    std::unique_ptr<TypeNode> checkCast(const Expr* expr);
    std::unique_ptr<TypeNode> checkLValue(const Expr* expr);

    bool isNumeric(const TypeNode* type) const;
    bool isInteger(const TypeNode* type) const;
    bool isBoolean(const TypeNode* type) const;
    bool isVoid(const TypeNode* type) const;
    bool isResult(const TypeNode* type) const;
    bool isAtomic(const TypeNode* type) const;
    static bool isVector(const TypeNode* type);
    static bool isStaticConstantExpr(const Expr* expr);
    bool isView(const TypeNode* type) const;
    bool isExclusiveView(const TypeNode* type) const;
    bool isWebTarget() const;
    bool isAndroidTarget() const;
    bool isIOSTarget() const;
    bool isMobileTarget() const;
    static lanner::memory::StorageOrigin inferOrigin(const Symbol* owner, const std::string& ownerName);
    std::optional<lanner::memory::BorrowRecord> registerBorrow(Symbol* owner, const TypeNode* borrowedType,
        const std::string& ownerName, const std::string& place = {},
        std::uint64_t borrowerTokenId = 0);
    void registerAggregateBorrowOrigins(Symbol* borrower, const TypeNode* aggregateType);
    void releaseBorrow(Symbol* borrower,
                       lanner::sema::BorrowEndReason reason = lanner::sema::BorrowEndReason::Ordinary);
    void releaseBorrowsAtLastUse();
    void collectExprUses(const Expr* expr, std::size_t serial);
    void collectStmtUses(const Stmt* stmt, std::size_t& serial);
    void collectBlockUses(const std::vector<std::unique_ptr<Stmt>>& body, std::size_t& serial);
    bool requiresOwnershipTransfer(const TypeNode* type) const;
    void rejectBorrowedOwnerProjection(const Expr* expr, const TypeNode* type, const char* context) const;
    std::optional<std::size_t> scopeDepthOfBinding(const Symbol* symbol) const;
    void rejectScopedBorrowEscape(const TypeNode* type, std::size_t destinationDepth,
                                  const Expr* expr, const char* context) const;
    void rejectMoveWhileBorrowed(const Symbol* source, const Expr* expr, const char* context);
    void recordReturnedBorrow(const std::string& functionName, const std::string& ownerName, const Expr* expr);

    std::unique_ptr<TypeNode> makeType(const std::string& name, bool array = false) const;
    std::unique_ptr<TypeNode> cloneType(const TypeNode* type) const;
    std::unique_ptr<TypeNode> makeResultType(const TypeNode* ok, const TypeNode* err) const;
    bool compatible(const TypeNode* actual, const TypeNode* expected) const;
    bool literalFits(const Expr* expr, const TypeNode* type) const;
    void popCheckedScope();
    OwnershipSnapshot snapshotOwnership();
    void restoreOwnership(const OwnershipSnapshot& snapshot);
    [[noreturn]] void error(const Expr* expr, const std::string& message) const;
};
