#pragma once
#include "../parser/ast.hpp"
#include "../sema/comptime_value.hpp"
#include "../sema/symbol_table.hpp"
#include <stdexcept>
#include <string>

class ComptimeEvaluator {
public:
    explicit ComptimeEvaluator(SymbolTable& symtab) : symbols(symtab) {}
    ComptimeValue evaluate(const Expr* expr);
    void evaluateAndDeclare(const Stmt* comptimeDecl);

private:
    SymbolTable& symbols;
    // evaluate()/evalBinary()/evalUnary() recurse per AST node; bound the
    // depth so nested comptime expressions cannot overflow the C++ stack.
    int evalDepth = 0;
    struct EvalDepthGuard {
        int& depth;
        int line;
        explicit EvalDepthGuard(ComptimeEvaluator& self, const Expr* e)
            : depth(self.evalDepth), line(e ? e->line : 0) {
            if (++depth > 2048) {
                throw std::runtime_error("comptime expression nesting is too deep (line " +
                                         std::to_string(line) + ")");
            }
        }
        ~EvalDepthGuard() { --depth; }
    };
    friend struct EvalDepthGuard;
    ComptimeValue evalBinary(const Expr* expr);
    ComptimeValue evalUnary(const Expr* expr);
    int64_t checkedIntOp(int64_t l, int64_t r, const std::string& op, int line);
    double asFloat(const ComptimeValue& v, int line);
    bool isNumeric(const ComptimeValue& v);
};
