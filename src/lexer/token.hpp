#pragma once
#include <string>

enum class TokenType {
    Identifier, IntLiteral, FloatLiteral, StringLiteral,

    Comptime, In, Return, Is, None, Null, Ok, Err, Some, Take, For, Continue, If, Else, While, Break, Const, As, True, False, Enum, Mut, Static, Extern, Unsafe, Packed, Align, Section, Fn, ThreadLocal,

    LParen, RParen, LBracket, RBracket, LBrace, RBrace,
    Colon, Comma, Dot, DotDot, DotDotEq, Arrow, CompoundAssign,
    Equals, Question,
    Plus, Minus, Star, Slash, Percent, Pipe, Caret, Tilde, ShiftLeft, ShiftRight, AndAnd, OrOr,
    EqEq, NotEq, Less, Greater, LessEq, GreaterEq,
    Ampersand, Bang,

    Newline, NewlineIndent, NewlineDedent,
    EOFToken
};

inline const char* tokenTypeName(TokenType t) {
    switch (t) {
        case TokenType::Identifier: return "Identifier";
        case TokenType::IntLiteral: return "IntLiteral";
        case TokenType::FloatLiteral: return "FloatLiteral";
        case TokenType::StringLiteral: return "StringLiteral";
        case TokenType::Comptime: return "Comptime";
        case TokenType::In: return "In";
        case TokenType::Return: return "Return";
        case TokenType::Is: return "Is";
        case TokenType::None: return "None";
        case TokenType::Null: return "Null";
        case TokenType::Ok: return "Ok";
        case TokenType::Err: return "Err";
        case TokenType::Some: return "Some";
        case TokenType::Take: return "Take";
        case TokenType::For: return "For";
        case TokenType::Continue: return "Continue";
        case TokenType::If: return "If";
        case TokenType::Else: return "Else";
        case TokenType::While: return "While";
        case TokenType::Break: return "Break";
        case TokenType::Const: return "Const";
        case TokenType::As: return "As";
        case TokenType::True: return "True";
        case TokenType::False: return "False";
        case TokenType::Enum: return "Enum";
        case TokenType::Mut: return "Mut";
        case TokenType::Static: return "Static";
        case TokenType::Extern: return "Extern";
        case TokenType::Unsafe: return "Unsafe";
        case TokenType::Packed: return "Packed";
        case TokenType::Align: return "Align";
        case TokenType::Section: return "Section";
        case TokenType::Fn: return "Fn";
        case TokenType::ThreadLocal: return "ThreadLocal";
        case TokenType::LParen: return "LParen";
        case TokenType::RParen: return "RParen";
        case TokenType::LBracket: return "LBracket";
        case TokenType::RBracket: return "RBracket";
        case TokenType::LBrace: return "LBrace";
        case TokenType::RBrace: return "RBrace";
        case TokenType::Colon: return "Colon";
        case TokenType::Comma: return "Comma";
        case TokenType::Dot: return "Dot";
        case TokenType::DotDot: return "DotDot";
        case TokenType::DotDotEq: return "DotDotEq";
        case TokenType::Arrow: return "Arrow";
        case TokenType::CompoundAssign: return "CompoundAssign";
        case TokenType::Equals: return "Equals";
        case TokenType::Question: return "Question";
        case TokenType::Plus: return "Plus";
        case TokenType::Minus: return "Minus";
        case TokenType::Star: return "Star";
        case TokenType::Slash: return "Slash";
        case TokenType::Percent: return "Percent";
        case TokenType::Pipe: return "Pipe";
        case TokenType::Caret: return "Caret";
        case TokenType::Tilde: return "Tilde";
        case TokenType::ShiftLeft: return "ShiftLeft";
        case TokenType::ShiftRight: return "ShiftRight";
        case TokenType::AndAnd: return "AndAnd";
        case TokenType::OrOr: return "OrOr";
        case TokenType::EqEq: return "EqEq";
        case TokenType::NotEq: return "NotEq";
        case TokenType::Less: return "Less";
        case TokenType::Greater: return "Greater";
        case TokenType::LessEq: return "LessEq";
        case TokenType::GreaterEq: return "GreaterEq";
        case TokenType::Ampersand: return "Ampersand";
        case TokenType::Bang: return "Bang";
        case TokenType::Newline: return "Newline";
        case TokenType::NewlineIndent: return "NewlineIndent";
        case TokenType::NewlineDedent: return "NewlineDedent";
        case TokenType::EOFToken: return "EOFToken";
    }
    return "?";
}

struct Token {
    TokenType type;
    std::string lexeme;
    int line = 1;
    int column = 1;
};
