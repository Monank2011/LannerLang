#pragma once
#include "ast.hpp"
#include "../lexer/token.hpp"
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

class Parser {
public:
    explicit Parser(std::vector<Token> tokens);
    Program parseProgram();

private:
    std::vector<Token> tokens;
    size_t pos = 0;

    const Token& peek(int offset = 0) const;
    const Token& advance();
    bool check(TokenType type) const;
    bool match(TokenType type);
    const Token& expect(TokenType type, const std::string& errMsg);
    // Lanner 4.0.0: soft keywords (`packed`, `align`, `section`, `threadLocal`, `fn`) are ordinary
    // names wherever a name is expected; they only act as keywords in their own positions.
    static bool isNameToken(TokenType type);
    bool checkName(int offset = 0) const;
    const Token& expectName(const std::string& errMsg);
    bool isAtEnd() const;
    void skipNewlines();

    std::unique_ptr<TopLevelDecl> parseTopLevelDecl();
    std::unique_ptr<FunctionDecl> parseExternFunction();
    std::unique_ptr<StaticDecl> parseExternStatic();
    std::unique_ptr<StaticDecl> parseStaticDecl();
    std::unique_ptr<FunctionDecl> parseFunctionDecl();
    std::unique_ptr<StructDecl> parseStructDecl(bool packed = false);
    std::unique_ptr<EnumDecl> parseEnumDecl();
    std::unique_ptr<TypeNode> parseType();
    std::vector<std::unique_ptr<Stmt>> parseBlock();
    std::unique_ptr<Stmt> parseStmt();
    std::unique_ptr<Stmt> parseIfStmt();
    std::unique_ptr<Stmt> parseWhileStmt();
    std::unique_ptr<Stmt> parseForStmt();
    std::unique_ptr<Stmt> parseComptimeDecl();
    std::unique_ptr<Stmt> parseUnsafeBlock();
    std::unique_ptr<Stmt> parseAssignmentOrExpr(bool isConst = false);
    std::unique_ptr<Stmt> parseStmtOrGuardTail(std::unique_ptr<Expr> alreadyParsed);
    std::unique_ptr<Expr> parseExpr();
    std::unique_ptr<Expr> parseIsExpr();
    std::unique_ptr<Expr> parseBinary(int minPrec);
    std::unique_ptr<Expr> parseCast();
    std::unique_ptr<Expr> parseUnary();
    std::unique_ptr<Expr> parsePostfix();
    std::unique_ptr<Expr> parsePrimary();
    int binaryPrecedence(const std::string& op) const;

    // Deeply nested expressions used to smash the C++ stack (recursive-descent
    // recursion is bounded only by input nesting depth). A depth counter on
    // every grammar level turns that into a proper diagnostic instead of a
    // segfault. The limit is far above anything a human writes and below the
    // ~8k frames that overflow the default 8 MiB stack.
    static constexpr int kMaxExprDepth = 2048;
    int exprDepth = 0;
    struct ExprDepthGuard {
        Parser& parser;
        int line;
        int column;
        explicit ExprDepthGuard(Parser& p) : parser(p), line(p.peek().line), column(p.peek().column) {
            if (++parser.exprDepth > kMaxExprDepth) {
                throw std::runtime_error("Parse error at " + std::to_string(line) + ":" +
                                         std::to_string(column) + ": expression nesting is too deep");
            }
        }
        ~ExprDepthGuard() { --parser.exprDepth; }
    };
    friend struct ExprDepthGuard;

    static std::uint64_t parseUnsignedLiteral(const Token& token);
    static std::int64_t parseSignedLiteral(const Token& token);
};
