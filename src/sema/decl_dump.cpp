#include "decl_dump.hpp"
#include "symbol_table.hpp"
#include "typechecker.hpp"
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

} // namespace

std::string dumpDecls(Program& program, bool& failed) {
    failed = false;
    try {
        SymbolTable symbols;
        TypeChecker checker(symbols);
        checker.checkDeclarations(program);
    } catch (const std::exception& e) {
        failed = true;
        return std::string("ERROR ") + e.what() + "\n";
    }
    std::string out;
    for (const auto& d : program.decls) {
        switch (d->kind) {
            case DeclKind::Struct: {
                out += "struct " + d->st->name + (d->st->isPacked ? " packed" : "") + "\n";
                for (const auto& f : d->st->fields) {
                    out += "  field " + f.name + ": " + TypeChecker::typeToString(f.type.get()) + "\n";
                }
                break;
            }
            case DeclKind::Enum: {
                out += "enum " + d->en->name + "\n";
                for (const auto& v : d->en->variants) {
                    out += "  variant " + v.name + " = " + std::to_string(v.value) + "\n";
                }
                break;
            }
            case DeclKind::Function: {
                out += "fn " + d->fn->name + (d->fn->isExtern ? " extern" : "") + (d->fn->isUnsafe ? " unsafe" : "") + "\n";
                for (const auto& p : d->fn->params) {
                    out += "  param " + p.name + ": " + TypeChecker::typeToString(p.type.get()) + "\n";
                }
                out += "  return: " + TypeChecker::typeToString(d->fn->returnType.get()) + "\n";
                break;
            }
            case DeclKind::Static: {
                const StaticDecl& st = *d->staticDecl;
                out += "static " + st.name + ": " + TypeChecker::typeToString(st.type.get()) +
                       (st.isMutable ? " mut" : "") + (st.isThreadLocal ? " threadlocal" : "") +
                       (st.isExtern ? " extern" : "") + " align=" + std::to_string(st.alignment);
                if (!st.section.empty()) out += " section=\"" + escapeText(st.section) + "\"";
                out += "\n";
                break;
            }
            case DeclKind::ComptimeGlobal:
                break;
        }
    }
    return out;
}
