#include "syntax/Lexer.h"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace tempra
{

namespace
{

constexpr auto Symbols = std::to_array<std::pair<std::string_view, TokenKind>>({
#define X(name, text) {text, TokenKind::name},
    TEMPRA_SYMBOLS(X)
#undef X
});

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool isNameStart(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isNamePart(char c)
{
    return isNameStart(c) || isDigit(c);
}

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

int digitValue(char c)
{
    if (isDigit(c))
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return 99;
}

class Lexer
{
public:
    Lexer(const SourceFile& file, Diagnostics& diagnostics) : text(file.text()), diagnostics(diagnostics) {}

    TokenList run()
    {
        if (text.starts_with("\xEF\xBB\xBF"))
        {
            position = 3;
        }
        while (skipSpaceAndComments(), position < text.size())
        {
            const uint32_t begin = position;
            isBroken = false;
            const TokenKind kind = next();
            result.tokens.push_back({kind, {begin, position}, isBroken});
        }
        result.tokens.push_back({TokenKind::EndOfFile, {position, position}});
        return std::move(result);
    }

    uint32_t runInText(uint32_t begin, uint32_t end, std::vector<Token>& tokens)
    {
        text = text.substr(0, end);
        position = begin;
        int depth = 0;
        while (skipSpaceAndComments(), position < text.size())
        {
            const uint32_t start = position;
            isBroken = false;
            if (peek() == '\\')
            {
                ++position;
                error(start, "a value in braces cannot contain a backslash escape",
                    "compute the text in a variable first, and put the variable in the braces")
                    .explain("text-format");
                return end;
            }
            const TokenKind kind = next();
            tokens.push_back({kind, {start, position}, isBroken});
            if (depth <= 0 && (kind == TokenKind::RightBrace || kind == TokenKind::Colon))
            {
                tokens.push_back({TokenKind::EndOfFile, {position, position}});
                return start;
            }
            if (kind == TokenKind::LeftBrace || kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket)
            {
                ++depth;
            }
            else if (kind == TokenKind::RightBrace || kind == TokenKind::RightParen || kind == TokenKind::RightBracket)
            {
                --depth;
            }
        }
        return end;
    }

private:
    std::string_view text;
    Diagnostics& diagnostics;
    TokenList result;
    uint32_t position = 0;
    bool isBroken = false;

    char peek(uint32_t ahead = 0) const
    {
        const size_t at = size_t{position} + ahead;
        return at < text.size() ? text[at] : '\0';
    }

    bool atEnd() const { return position >= text.size(); }

    bool startsWith(std::string_view what) const { return text.substr(position).starts_with(what); }

    Report error(uint32_t begin, std::string message, std::string hint = {})
    {
        isBroken = true;
        return diagnostics.error({begin, position}, std::move(message), std::move(hint));
    }

    void skipSpaceAndComments()
    {
        while (!atEnd())
        {
            const uint32_t begin = position;
            if (isSpace(peek()))
            {
                ++position;
            }
            else if (startsWith("//"))
            {
                while (!atEnd() && peek() != '\n')
                {
                    ++position;
                }
                result.comments.push_back({begin, position});
            }
            else if (startsWith("/*"))
            {
                const size_t close = text.find("*/", size_t{position} + 2);
                if (close == std::string_view::npos)
                {
                    position += 2;
                    error(begin, "this comment is never closed", "add '*/' where the comment ends");
                    position = static_cast<uint32_t>(text.size());
                }
                else
                {
                    position = static_cast<uint32_t>(close + 2);
                }
                result.comments.push_back({begin, position});
            }
            else
            {
                return;
            }
        }
    }

    TokenKind next()
    {
        const char c = peek();
        if (isNameStart(c))
        {
            return name();
        }
        if (isDigit(c))
        {
            return number();
        }
        if (c == '"')
        {
            return startsWith("\"\"\"") ? rawString() : string();
        }
        if (c == '\'')
        {
            return character();
        }
        if (c == '@')
        {
            return attribute();
        }
        for (const auto& [spelling, kind] : Symbols)
        {
            if (startsWith(spelling))
            {
                position += static_cast<uint32_t>(spelling.size());
                return kind;
            }
        }
        const uint32_t begin = position;
        const bool valid = skipCodePoint();
        while (!atEnd() && static_cast<unsigned char>(peek()) >= 0x80)
        {
            skipCodePoint();
        }
        if (!valid)
        {
            error(begin, "the file is not valid UTF-8 here", "save the file with the encoding UTF-8");
        }
        else
        {
            const bool isForeign = static_cast<unsigned char>(c) >= 0x80;
            error(begin, isForeign ? "this character is not allowed in a name" : "this character has no meaning in Tempra",
                isForeign ? "use only the letters a to z, digits and '_'; every other character can be in a text"
                    : c == '#'
                    ? "there is no preprocessor; write 'import c \"header.h\" as name;' for a header, and 'comptime if' for '#if'"
                    : c == '`' ? "write a text with \"...\", or with \"\"\" for several lines"
                               : "remove it");
        }
        return TokenKind::Invalid;
    }

    TokenKind name()
    {
        const uint32_t begin = position;
        while (isNamePart(peek()))
        {
            ++position;
        }
        const TokenKind kind = keywordKind(text.substr(begin, position - begin));
        if (kind == TokenKind::Test)
        {
            // Only in front of its name. Everywhere else, this is a name like any other.
            const size_t next = text.find_first_not_of(" \t\r\n", position);
            return next != std::string_view::npos && text[next] == '"' ? kind : TokenKind::Name;
        }
        return kind;
    }

    TokenKind attribute()
    {
        const uint32_t begin = position++;
        if (peek() < 'a' || peek() > 'z')
        {
            error(begin, "expected the name of an attribute after '@'", "write it without a space, as in '@inline'");
            return TokenKind::Invalid;
        }
        while (isNamePart(peek()))
        {
            ++position;
        }
        return TokenKind::Attribute;
    }

    /// Reads digits and '_'. Returns whether there was at least one digit.
    bool digits(int base)
    {
        bool any = false;
        while (peek() == '_' || digitValue(peek()) < base)
        {
            any |= peek() != '_';
            ++position;
        }
        return any;
    }

    TokenKind number()
    {
        const uint32_t begin = position;
        TokenKind kind = TokenKind::Integer;
        const char prefix = peek(1);
        if (peek() == '0' && (prefix == 'x' || prefix == 'b' || prefix == 'o'))
        {
            position += 2;
            const int base = prefix == 'x' ? 16 : prefix == 'b' ? 2 : 8;
            if (!digits(base))
            {
                finishBadNumber(begin, "this number has no digits", "write digits behind the letter, as in '0xFF'");
                return kind;
            }
        }
        else
        {
            digits(10);
            const bool leadingZero = text[begin] == '0' && position - begin > 1;
            if (peek() == '.' && isDigit(peek(1)))
            {
                kind = TokenKind::Float;
                ++position;
                digits(10);
            }
            if (peek() == 'e' || peek() == 'E')
            {
                const uint32_t sign = peek(1) == '+' || peek(1) == '-' ? 1 : 0;
                if (isDigit(peek(1 + sign)))
                {
                    kind = TokenKind::Float;
                    position += 1 + sign;
                    while (isDigit(peek()))
                    {
                        ++position;
                    }
                }
            }
            if (leadingZero)
            {
                finishBadNumber(begin, "a number cannot start with 0", "remove the 0, or write '0o' in front of an octal number");
                return kind;
            }
        }
        std::string suffix;
        for (uint32_t i = 0; isNamePart(peek(i)); ++i)
        {
            suffix += peek(i);
        }
        if (constexpr std::string_view Suffixes[] = {"f", "F", "d", "D", "m", "u", "U", "l", "L", "ul", "UL", "ll", "LL", "ull", "ULL",
                "i32", "i64", "u32", "u64", "f32", "f64"};
            !suffix.empty() && std::ranges::contains(Suffixes, suffix))
        {
            const bool isReal = kind == TokenKind::Float || suffix[0] == 'f' || suffix[0] == 'F';
            finishBadNumber(begin, std::format("a number has no suffix such as '{}'", suffix),
                std::format("remove it, and write the type at the variable if it matters, as in '{}'",
                    isReal ? "float32 x = 1.5" : "uint64 x = 42"));
        }
        else if (!suffix.empty())
        {
            finishBadNumber(begin, "this is not a valid number",
                "write it as in '42', '0xFF', '0b1010', '1.5' or '1_000_000'; a name cannot begin with a digit");
        }
        return kind;
    }

    void finishBadNumber(uint32_t begin, std::string message, std::string hint = {})
    {
        while (isNamePart(peek()))
        {
            ++position;
        }
        error(begin, std::move(message), std::move(hint));
    }

    /// Skips one code point. Returns false if it is not valid UTF-8.
    bool skipCodePoint()
    {
        const auto first = static_cast<unsigned char>(peek());
        if (first < 0x80)
        {
            ++position;
            return true;
        }
        const uint32_t length = first >= 0xC2 && first <= 0xDF ? 2
            : first >= 0xE0 && first <= 0xEF                   ? 3
            : first >= 0xF0 && first <= 0xF4                   ? 4
                                                               : 0;
        for (uint32_t i = 1; i < length; ++i)
        {
            const auto byte = static_cast<unsigned char>(peek(i));
            // The second byte rules out overlong forms, surrogates and values
            // past the end of Unicode.
            const unsigned low = i == 1 && first == 0xE0 ? 0xA0 : i == 1 && first == 0xF0 ? 0x90 : 0x80;
            const unsigned high = i == 1 && first == 0xED ? 0x9F : i == 1 && first == 0xF4 ? 0x8F : 0xBF;
            if (byte < low || byte > high)
            {
                ++position;
                return false;
            }
        }
        position += length == 0 ? 1 : length;
        return length != 0;
    }

    /// Reads one character of a literal, which may be an escape.
    void literalCharacter()
    {
        const uint32_t begin = position;
        if (peek() != '\\')
        {
            if (!skipCodePoint())
            {
                error(begin, "the file is not valid UTF-8 here", "save the file with the encoding UTF-8");
            }
            return;
        }
        ++position;
        const char c = peek();
        if (std::string_view("nrt0'\"\\").contains(c) && !atEnd())
        {
            ++position;
        }
        else if (c == 'x')
        {
            ++position;
            for (int i = 0; i < 2; ++i)
            {
                if (digitValue(peek()) >= 16)
                {
                    error(begin, "'\\x' must be followed by two hexadecimal digits", "write both digits, as in '\\x0A'");
                    return;
                }
                ++position;
            }
        }
        else if (c == 'u')
        {
            ++position;
            codePointEscape(begin);
        }
        else
        {
            if (!atEnd() && c != '\n')
            {
                skipCodePoint();
            }
            error(begin, "unknown escape sequence",
                "write '\\\\' for a backslash; the others are '\\n', '\\t', '\\r', '\\0', '\\\"', '\\'', '\\x41' and '\\u{1F600}'");
        }
    }

    void codePointEscape(uint32_t begin)
    {
        uint32_t value = 0;
        int count = 0;
        if (peek() == '{')
        {
            ++position;
            for (; digitValue(peek()) < 16 && count < 7; ++count, ++position)
            {
                value = value * 16 + static_cast<uint32_t>(digitValue(peek()));
            }
        }
        if (count == 0 || count > 6 || peek() != '}')
        {
            error(begin, "'\\u' must be followed by one to six hexadecimal digits in braces", "write it as in '\\u{1F600}'");
            return;
        }
        ++position;
        if (value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
        {
            error(begin, std::format("U+{:04X} is not a Unicode code point", value))
                .note("code points end at U+10FFFF, and those from U+D800 to U+DFFF are reserved for UTF-16");
        }
    }

    /// Finds the end of a value in braces, which starts at `at`. Returns 0 if there
    /// is none, or if this is no value.
    uint32_t endOfValue(uint32_t at) const
    {
        const auto isEnd = [&] { return at >= text.size() || text[at] == '\n'; };
        if (isEnd() || text[at] == '{')
        {
            return 0;
        }
        int depth = 0;
        while (!isEnd())
        {
            const char c = text[at++];
            if (c == '}' && depth-- == 0)
            {
                return at;
            }
            depth += c == '{' ? 1 : 0;
            if (c != '"' && c != '\'')
            {
                continue;
            }
            // Skips a text or a character, which can have values itself.
            while (!isEnd() && text[at] != c)
            {
                const uint32_t next = c == '"' && text[at] == '{' ? endOfValue(at + 1) : 0;
                at = next != 0 ? next : at + (text[at] == '\\' ? 2 : 1);
            }
            ++at;
        }
        return 0;
    }

    TokenKind string()
    {
        const uint32_t begin = position++;
        while (!atEnd() && peek() != '"' && peek() != '\n')
        {
            // The quotes in a value do not end the text around it.
            const uint32_t next = peek() == '{' ? endOfValue(position + 1) : 0;
            if (next != 0)
            {
                position = next;
            }
            else if (startsWith("{{"))
            {
                position += 2;
            }
            else
            {
                literalCharacter();
            }
        }
        if (peek() == '"')
        {
            ++position;
        }
        else
        {
            error(begin, "this string is never closed", "add '\"' at its end, or use \"\"\" for text that spans several lines")
                .explain("text-literal");
        }
        return TokenKind::String;
    }

    TokenKind rawString()
    {
        const uint32_t begin = position;
        const size_t close = text.find("\"\"\"", size_t{position} + 3);
        if (close == std::string_view::npos)
        {
            position += 3;
            error(begin, "this string is never closed", "add '\"\"\"' where the text ends").explain("text-literal");
            position = static_cast<uint32_t>(text.size());
            return TokenKind::RawString;
        }
        position += 3;
        while (position < close)
        {
            const uint32_t at = position;
            if (!skipCodePoint())
            {
                error(at, "the file is not valid UTF-8 here", "save the file with the encoding UTF-8");
            }
        }
        position = static_cast<uint32_t>(close + 3);
        return TokenKind::RawString;
    }

    TokenKind character()
    {
        const uint32_t begin = position++;
        if (peek() == '\'')
        {
            ++position;
            error(begin, "a character literal cannot be empty", "write \"\" for an empty text, or ' ' for a space").explain("text-literal");
            return TokenKind::Character;
        }
        int count = 0;
        while (!atEnd() && peek() != '\'' && peek() != '\n')
        {
            literalCharacter();
            ++count;
        }
        if (peek() != '\'')
        {
            error(begin, "this character literal is never closed", "add a ' after the character, or use \"...\" for text")
                .explain("text-literal");
            return TokenKind::Character;
        }
        ++position;
        if (count > 1)
        {
            error(begin, "a character literal holds exactly one character", "use \"...\" for text").explain("text-literal");
        }
        return TokenKind::Character;
    }
};

} // namespace

TokenList lex(const SourceFile& file, Diagnostics& diagnostics)
{
    return Lexer(file, diagnostics).run();
}

uint32_t lexInText(const SourceFile& file, Diagnostics& diagnostics, uint32_t begin, uint32_t end, std::vector<Token>& tokens)
{
    return Lexer(file, diagnostics).runInText(begin, end, tokens);
}

} // namespace tempra
