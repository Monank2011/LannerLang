#include "comptime_dump.hpp"
#include "../comptime/comptime_eval.hpp"
#include "symbol_table.hpp"
#include <cstring>
#include <stdexcept>
#include <variant>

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

std::string describe(const ComptimeValue& v) {
    if (std::holds_alternative<int64_t>(v)) return "int " + std::to_string(std::get<int64_t>(v));
    if (std::holds_alternative<double>(v)) {
        std::uint64_t bits = 0;
        const double d = std::get<double>(v);
        std::memcpy(&bits, &d, sizeof bits);
        static const char* hex = "0123456789abcdef";
        std::string s = "float 0x";
        for (int shift = 60; shift >= 0; shift -= 4) s += hex[(bits >> shift) & 15];
        return s;
    }
    if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "bool true" : "bool false";
    return "string \"" + escapeText(std::get<std::string>(v)) + "\"";
}

struct SizeWalker {
    ComptimeEvaluator& evaluator;
    std::string& out;

    // Mirrors the fixed-array-size part of TypeChecker::validateType.
    void type(const TypeNode* t, int line) {
        if (!t) return;
        if (!t->fixedArraySize && t->fixedArraySizeExpr) {
            const auto value = evaluator.evaluate(t->fixedArraySizeExpr.get());
            if (!std::holds_alternative<std::int64_t>(value)) {
                throw std::runtime_error("fixed array size must be an integer comptime expression at line " + std::to_string(line));
            }
            const auto n = std::get<std::int64_t>(value);
            if (n <= 0) throw std::runtime_error("fixed arrays must have a positive size at line " + std::to_string(line));
            out += "arraysize " + std::to_string(t->line) + ":" + std::to_string(t->column) + " = " + std::to_string(n) + "\n";
        }
        for (const auto& g : t->generics) type(g.get(), line);
    }
};

} // namespace

std::string dumpComptime(const Program& program, bool& failed) {
    std::string out;
    failed = false;
    try {
        SymbolTable symbols;
        ComptimeEvaluator evaluator(symbols);
        for (const auto& d : program.decls) {
            if (d->kind != DeclKind::ComptimeGlobal) continue;
            evaluator.evaluateAndDeclare(d->comptimeGlobal.get());
            const Symbol* sym = symbols.resolve(d->comptimeGlobal->comptimeName);
            out += "comptime " + d->comptimeGlobal->comptimeName + " = " + describe(*sym->comptimeValue) + "\n";
        }
        SizeWalker walker{evaluator, out};
        for (const auto& d : program.decls) {
            if (d->kind == DeclKind::Struct) {
                for (const auto& f : d->st->fields) walker.type(f.type.get(), d->st->line);
            }
        }
        for (const auto& d : program.decls) {
            if (d->kind == DeclKind::Function) {
                for (const auto& p : d->fn->params) walker.type(p.type.get(), d->fn->line);
                walker.type(d->fn->returnType.get(), d->fn->line);
            }
        }
        for (const auto& d : program.decls) {
            if (d->kind == DeclKind::Static) walker.type(d->staticDecl->type.get(), d->staticDecl->line);
        }
    } catch (const std::exception& e) {
        out += std::string("ERROR ") + e.what() + "\n";
        failed = true;
    }
    return out;
}
