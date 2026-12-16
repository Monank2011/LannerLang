#include "module_namespaces.hpp"
#include "../lexer/lexer.hpp"
#include "../parser/parser.hpp"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace {

bool isNameLike(TokenType t) {
    return t == TokenType::Identifier || t == TokenType::Packed || t == TokenType::Align ||
           t == TokenType::Section || t == TokenType::ThreadLocal || t == TokenType::Fn;
}

struct Edit {
    size_t begin;
    size_t end;
    std::string text;
};

} // namespace

std::set<std::string> collectDeclaredNames(const std::string& source) {
    std::set<std::string> names;
    try {
        Lexer lexer(source);
        Parser parser(lexer.tokenize());
        const Program program = parser.parseProgram();
        for (const auto& d : program.decls) {
            switch (d->kind) {
                case DeclKind::Function:
                    if (!d->fn->isExtern) names.insert(d->fn->name);
                    break;
                case DeclKind::Struct: names.insert(d->st->name); break;
                case DeclKind::Enum: names.insert(d->en->name); break;
                case DeclKind::Static:
                    if (!d->staticDecl->isExtern) names.insert(d->staticDecl->name);
                    break;
                case DeclKind::ComptimeGlobal: names.insert(d->comptimeGlobal->comptimeName); break;
            }
        }
    } catch (const std::exception&) {
        names.clear();
    }
    return names;
}

std::string rewriteModuleSource(const std::string& source,
                                const std::set<std::string>& ownNames,
                                const std::string& ownPrefix,
                                const std::map<std::string, ModuleInfo>& aliases) {
    if ((ownNames.empty() || ownPrefix.empty()) && aliases.empty()) return source;

    std::vector<Token> tokens;
    try {
        Lexer lexer(source);
        tokens = lexer.tokenize();
    } catch (const std::exception&) {
        return source;   // the real compile reports the lexing error
    }

    // Byte offset of the start of every line (1-based line numbers).
    std::vector<size_t> lineStart{0, 0};
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\n') lineStart.push_back(i + 1);
    }
    const auto offsetOf = [&](const Token& t) -> size_t {
        const size_t line = static_cast<size_t>(t.line);
        if (line >= lineStart.size()) return source.size();
        return lineStart[line] + static_cast<size_t>(t.column) - 1;
    };

    const size_t count = tokens.size();
    std::vector<bool> skip(count, false);   // tokens that must keep their spelling

    // Struct-literal / struct-declaration field labels (`Name[label: value, ...]`) and enum
    // variant names are *members*, not top-level names: they must not be mangled.
    std::vector<char> groupStack;           // 's' struct group, 'o' any other bracket
    for (size_t i = 0; i < count; ++i) {
        const TokenType t = tokens[i].type;
        if (t == TokenType::LBracket) {
            const bool structGroup = i > 0 && isNameLike(tokens[i - 1].type) && i + 2 < count &&
                                     isNameLike(tokens[i + 1].type) && tokens[i + 2].type == TokenType::Colon;
            groupStack.push_back(structGroup ? 's' : 'o');
        } else if (t == TokenType::LParen || t == TokenType::LBrace) {
            groupStack.push_back('o');
        } else if (t == TokenType::RBracket || t == TokenType::RParen || t == TokenType::RBrace) {
            if (!groupStack.empty()) groupStack.pop_back();
        } else if (isNameLike(t) && !groupStack.empty() && groupStack.back() == 's' && i + 1 < count &&
                   tokens[i + 1].type == TokenType::Colon && i > 0 &&
                   (tokens[i - 1].type == TokenType::LBracket || tokens[i - 1].type == TokenType::Comma)) {
            skip[i] = true;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        if (tokens[i].type != TokenType::Enum) continue;
        size_t j = i + 1;
        while (j < count && tokens[j].type != TokenType::NewlineIndent) ++j;
        int depth = 0;
        for (; j < count; ++j) {
            if (tokens[j].type == TokenType::NewlineIndent) ++depth;
            else if (tokens[j].type == TokenType::NewlineDedent && --depth == 0) break;
            else if (depth > 0 && isNameLike(tokens[j].type)) skip[j] = true;
        }
    }

    std::vector<Edit> edits;
    for (size_t i = 0; i < count; ++i) {
        const Token& tok = tokens[i];
        if (!isNameLike(tok.type) || skip[i]) continue;
        const bool afterDot = i > 0 && tokens[i - 1].type == TokenType::Dot;
        if (afterDot) continue;

        // alias.name  ->  prefix + name
        if (i + 2 < count && tokens[i + 1].type == TokenType::Dot && isNameLike(tokens[i + 2].type)) {
            const auto alias = aliases.find(tok.lexeme);
            if (alias != aliases.end() && alias->second.names.count(tokens[i + 2].lexeme)) {
                const size_t begin = offsetOf(tok);
                const size_t end = offsetOf(tokens[i + 2]) + tokens[i + 2].lexeme.size();
                if (begin < end && end <= source.size()) {
                    edits.push_back({begin, end, alias->second.prefix + tokens[i + 2].lexeme});
                    i += 2;
                    continue;
                }
            }
        }
        if (!ownPrefix.empty() && ownNames.count(tok.lexeme)) {
            const size_t begin = offsetOf(tok);
            if (begin + tok.lexeme.size() <= source.size()) {
                edits.push_back({begin, begin + tok.lexeme.size(), ownPrefix + tok.lexeme});
            }
        }
    }

    std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.begin > b.begin; });
    std::string out = source;
    for (const auto& e : edits) out.replace(e.begin, e.end - e.begin, e.text);
    return out;
}
