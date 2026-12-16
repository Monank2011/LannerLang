#include "ast_dump.hpp"
#include <stdexcept>

namespace {

std::string escapeText(const std::string& s) {
    std::string out;
    for (const unsigned char ch : s) {
        if (ch == '\n') out += "\\n";
        else if (ch == '\r') out += "\\r";
        else if (ch == '\t') out += "\\t";
        else if (ch == '\\') out += "\\\\";
        else if (ch == '"') out += "\\\"";
        else if (ch < 32 || ch > 126) {
            static const char* hex = "0123456789abcdef";
            out += "\\x";
            out += hex[ch >> 4];
            out += hex[ch & 15];
        } else out += static_cast<char>(ch);
    }
    return out;
}

struct Dumper {
    std::string out;
    // Every walker below recurses per AST node; bound the depth so a
    // pathologically nested expression cannot overflow the C++ stack.
    // 8192 frames of this walker stay well inside the default 8 MiB stack
    // even under AddressSanitizer's larger frames.
    int depthBudget = 8192;

    void line(int depth, const std::string& text) {
        out.append(static_cast<size_t>(depth) * 2, ' ');
        out += text;
        out += '\n';
    }
    static std::string pos(int l, int c) { return " " + std::to_string(l) + ":" + std::to_string(c); }
    static std::string str(const char* key, const std::string& v) {
        return v.empty() ? std::string() : std::string(" ") + key + "=\"" + escapeText(v) + "\"";
    }
    static std::string flag(const char* key, bool v) { return std::string(" ") + key + "=" + (v ? "1" : "0"); }

    void type(const TypeNode* t, int depth, const char* role) {
        if (!t) { line(depth, std::string(role) + "null"); return; }
        std::string s = std::string(role) + "Type" + pos(t->line, t->column) + " name=\"" + escapeText(t->name) + "\"";
        s += flag("arr", t->isArray);
        s += " fixed=" + (t->fixedArraySize ? std::to_string(*t->fixedArraySize) : std::string("-"));
        s += flag("opt", t->isOptional) + flag("ref", t->isReference) + flag("mut", t->isMutable) +
             flag("raw", t->isRawPointer) + flag("unsafefn", t->isUnsafeFunction);
        line(depth, s);
        if (t->fixedArraySizeExpr) expr(t->fixedArraySizeExpr.get(), depth + 1, "size: ");
        for (const auto& g : t->generics) type(g.get(), depth + 1, "generic: ");
    }

    static const char* exprKind(ExprKind k) {
        switch (k) {
            case ExprKind::IntLit: return "IntLit";       case ExprKind::FloatLit: return "FloatLit";
            case ExprKind::StringLit: return "StringLit"; case ExprKind::BoolLit: return "BoolLit";
            case ExprKind::Identifier: return "Identifier"; case ExprKind::BinaryOp: return "BinaryOp";
            case ExprKind::UnaryOp: return "UnaryOp";     case ExprKind::Call: return "Call";
            case ExprKind::FieldAccess: return "FieldAccess"; case ExprKind::StructLit: return "StructLit";
            case ExprKind::ArrayLit: return "ArrayLit";   case ExprKind::ArenaAlloc: return "ArenaAlloc";
            case ExprKind::Reference: return "Reference"; case ExprKind::NoneLit: return "NoneLit";
            case ExprKind::OkLit: return "OkLit";         case ExprKind::ErrLit: return "ErrLit";
            case ExprKind::IsMatch: return "IsMatch";     case ExprKind::Cast: return "Cast";
            case ExprKind::Index: return "Index";         case ExprKind::Slice: return "Slice";
        }
        return "?";
    }

    void expr(const Expr* e, int depth, const char* role) {
        if (!e) { line(depth, std::string(role) + "null"); return; }
        if (depthBudget-- <= 0) throw std::runtime_error("AST dump: expression nesting is too deep");
        std::string s = std::string(role) + "Expr." + exprKind(e->kind) + pos(e->line, e->column);
        s += str("str", e->strValue) + str("op", e->op) + str("field", e->field) + str("elem", e->elementTypeName) +
             str("struct", e->structName) + str("match", e->matchKind) + str("bind", e->bindingName);
        line(depth, s);
        if (e->castType) type(e->castType.get(), depth + 1, "cast: ");
        if (e->left) expr(e->left.get(), depth + 1, "left: ");
        if (e->right) expr(e->right.get(), depth + 1, "right: ");
        if (e->callee) expr(e->callee.get(), depth + 1, "callee: ");
        for (const auto& a : e->args) expr(a.get(), depth + 1, "arg: ");
        if (e->target) expr(e->target.get(), depth + 1, "target: ");
        for (const auto& f : e->fields) {
            line(depth + 1, "field name=\"" + escapeText(f.first) + "\"");
            expr(f.second.get(), depth + 2, "value: ");
        }
        if (e->value) expr(e->value.get(), depth + 1, "value: ");
        if (e->arena) expr(e->arena.get(), depth + 1, "arena: ");
    }

    static const char* stmtKind(StmtKind k) {
        switch (k) {
            case StmtKind::ExprStmt: return "ExprStmt";   case StmtKind::Assign: return "Assign";
            case StmtKind::ConstAssign: return "ConstAssign"; case StmtKind::Return: return "Return";
            case StmtKind::Continue: return "Continue";   case StmtKind::Break: return "Break";
            case StmtKind::If: return "If";               case StmtKind::While: return "While";
            case StmtKind::For: return "For";             case StmtKind::Guard: return "Guard";
            case StmtKind::ComptimeDecl: return "ComptimeDecl"; case StmtKind::UnsafeBlock: return "UnsafeBlock";
        }
        return "?";
    }

    void stmt(const Stmt* s, int depth, const char* role) {
        if (!s) { line(depth, std::string(role) + "null"); return; }
        if (depthBudget-- <= 0) throw std::runtime_error("AST dump: statement nesting is too deep");
        std::string h = std::string(role) + "Stmt." + stmtKind(s->kind) + pos(s->line, s->column);
        h += str("target", s->assignTarget) + str("loop", s->loopVar) + str("comptime", s->comptimeName);
        if (s->rangeInclusive) h += " inclusive=1";
        if (s->takesPayload) h += " takesPayload=1";
        line(depth, h);
        if (s->expr) expr(s->expr.get(), depth + 1, "expr: ");
        if (s->declaredType) type(s->declaredType.get(), depth + 1, "declared: ");
        if (s->assignValue) expr(s->assignValue.get(), depth + 1, "assign: ");
        if (s->iterable) expr(s->iterable.get(), depth + 1, "iterable: ");
        if (s->rangeEnd) expr(s->rangeEnd.get(), depth + 1, "rangeEnd: ");
        for (const auto& b : s->body) stmt(b.get(), depth + 1, "body: ");
        for (const auto& b : s->elseBody) stmt(b.get(), depth + 1, "else: ");
        if (s->guardCondition) expr(s->guardCondition.get(), depth + 1, "guard: ");
        if (s->guardBody) stmt(s->guardBody.get(), depth + 1, "guardBody: ");
        if (s->comptimeValue) expr(s->comptimeValue.get(), depth + 1, "comptimeValue: ");
    }

    void decl(const TopLevelDecl& d, int depth) {
        switch (d.kind) {
            case DeclKind::Function: {
                const auto& f = *d.fn;
                line(depth, "Decl.Function" + pos(f.line, f.column) + " name=\"" + escapeText(f.name) + "\"" +
                                flag("extern", f.isExtern) + flag("unsafe", f.isUnsafe));
                for (const auto& p : f.params) {
                    line(depth + 1, "Param name=\"" + escapeText(p.name) + "\"");
                    type(p.type.get(), depth + 2, "type: ");
                }
                type(f.returnType.get(), depth + 1, "return: ");
                for (const auto& b : f.body) stmt(b.get(), depth + 1, "body: ");
                break;
            }
            case DeclKind::Struct: {
                const auto& s = *d.st;
                line(depth, "Decl.Struct" + pos(s.line, s.column) + " name=\"" + escapeText(s.name) + "\"" +
                                flag("packed", s.isPacked));
                for (const auto& f : s.fields) {
                    line(depth + 1, "Field name=\"" + escapeText(f.name) + "\"");
                    type(f.type.get(), depth + 2, "type: ");
                }
                break;
            }
            case DeclKind::Enum: {
                const auto& e = *d.en;
                line(depth, "Decl.Enum" + pos(e.line, e.column) + " name=\"" + escapeText(e.name) + "\"");
                for (const auto& v : e.variants)
                    line(depth + 1, "Variant name=\"" + escapeText(v.name) + "\" value=" + std::to_string(v.value));
                break;
            }
            case DeclKind::ComptimeGlobal:
                line(depth, "Decl.Comptime");
                stmt(d.comptimeGlobal.get(), depth + 1, "stmt: ");
                break;
            case DeclKind::Static: {
                const auto& s = *d.staticDecl;
                line(depth, "Decl.Static" + pos(s.line, s.column) + " name=\"" + escapeText(s.name) + "\"" +
                                flag("mutable", s.isMutable) + " align=" + std::to_string(s.alignment) +
                                str("section", s.section) + flag("threadlocal", s.isThreadLocal) + flag("extern", s.isExtern));
                type(s.type.get(), depth + 1, "type: ");
                if (s.value) expr(s.value.get(), depth + 1, "value: ");
                break;
            }
        }
    }
};

} // namespace

std::string dumpProgramAst(const Program& program) {
    Dumper d;
    d.line(0, "Program");
    for (const auto& decl : program.decls) d.decl(*decl, 1);
    return d.out;
}
