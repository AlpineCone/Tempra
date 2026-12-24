#pragma once

#include "text/SourceFile.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace tempra
{

// clang-format off

// Every keyword of the language, with the enum value that stands for it. They are
// sorted, because the lexer searches in them. Words that mean something only in one
// place, such as `from` and `open`, are ordinary names everywhere else.
#define TEMPRA_KEYWORDS(X)                                                                                             \
    X(Abstract, "abstract") X(As, "as") X(Asm, "asm") X(Async, "async") X(Await, "await") X(Base, "base")              \
    X(Break, "break") X(Catch, "catch") X(Class, "class") X(Comptime, "comptime") X(Continue, "continue")              \
    X(Defer, "defer") X(Discard, "discard") X(Else, "else") X(Enum, "enum") X(ErrDefer, "errdefer")                    \
    X(Extern, "extern") X(Fail, "fail") X(False, "false") X(For, "for") X(If, "if") X(Import, "import") X(In, "in")    \
    X(Interface, "interface") X(Internal, "internal") X(New, "new") X(Null, "null") X(Operator, "operator")            \
    X(Override, "override") X(Own, "own") X(Private, "private") X(Protected, "protected") X(Public, "public")          \
    X(Raw, "raw") X(Ref, "ref") X(Return, "return") X(Static, "static") X(Struct, "struct") X(Switch, "switch")        \
    X(Test, "test") X(This, "this") X(True, "true") X(Try, "try") X(Type, "type") X(Union, "union")                    \
    X(Unsafe, "unsafe") X(Val, "val") X(Var, "var") X(Virtual, "virtual") X(While, "while") X(Yield, "yield")

// Every token with a fixed spelling. Longer spellings come before their
// prefixes, because the lexer takes the first match. `>>` and `>>=` are absent:
// the parser joins them, so that List<List<int32>> closes twice.
#define TEMPRA_SYMBOLS(X)                                                                                              \
    X(Ellipsis, "...") X(RangeInclusive, "..=") X(ShiftLeftAssign, "<<=") X(Compare, "<=>") X(WrapPlusAssign, "+%=")   \
    X(WrapMinusAssign, "-%=") X(WrapStarAssign, "*%=") X(Range, "..") X(Arrow, "=>") X(EqualEqual, "==")               \
    X(NotEqual, "!=") X(LessEqual, "<=") X(GreaterEqual, ">=") X(ShiftLeft, "<<") X(AndAnd, "&&") X(OrOr, "||")        \
    X(QuestionQuestion, "??") X(PlusAssign, "+=") X(MinusAssign, "-=") X(StarAssign, "*=") X(SlashAssign, "/=")        \
    X(PercentAssign, "%=") X(AmpAssign, "&=") X(PipeAssign, "|=") X(CaretAssign, "^=") X(WrapPlus, "+%")               \
    X(WrapMinus, "-%") X(WrapStar, "*%") X(LeftParen, "(") X(RightParen, ")") X(LeftBracket, "[") X(RightBracket, "]") \
    X(LeftBrace, "{") X(RightBrace, "}") X(Comma, ",") X(Semicolon, ";") X(Colon, ":") X(Dot, ".") X(Assign, "=")      \
    X(Less, "<") X(Greater, ">") X(Plus, "+") X(Minus, "-") X(Star, "*") X(Slash, "/") X(Percent, "%") X(Amp, "&")     \
    X(Pipe, "|") X(Caret, "^") X(Tilde, "~") X(Bang, "!") X(Question, "?")

// clang-format on

enum class TokenKind : uint8_t
{
    EndOfFile,
    Invalid,
    Name,
    Attribute,
    Integer,
    Float,
    Character,
    String,
    RawString,
#define X(name, text) name,
    TEMPRA_KEYWORDS(X) TEMPRA_SYMBOLS(X)
#undef X
};

struct Token
{
    TokenKind kind = TokenKind::EndOfFile;
    SourceRange range;
    /// The lexer has reported an error in this token.
    bool isBroken = false;
};

/// How the token is named in messages: its spelling in quotes, or what it is.
std::string_view describe(TokenKind kind);

/// The kind of a keyword, or Name.
TokenKind keywordKind(std::string_view text);

bool isKeyword(TokenKind kind);

} // namespace tempra
