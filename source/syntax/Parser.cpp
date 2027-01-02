#include "syntax/Parser.h"

#include <format>
#include <optional>
#include <utility>

namespace tempra
{

namespace
{

constexpr uint32_t None = UINT32_MAX;

class Parser
{
public:
    Parser(const SourceFile& file, Diagnostics& diagnostics, SyntaxTree& tree, uint32_t first = 0)
        : file(file), diagnostics(diagnostics), arena(tree.arena), tokens(tree.source.tokens), accessBlocks(tree.accessBlocks), firstIndex(first),
          position(first)
    {
        matchBrackets();
    }

    List<Node*> parseFile()
    {
        std::vector<Node*> items;
        while (!at(TokenKind::EndOfFile))
        {
            const uint32_t start = position;
            parseInto(items, [this] { return finishItem(parseItem(true)); });
            recover(start);
        }
        return arena.copy(items);
    }

    Node* parseInText()
    {
        Node* expr = parseExpr();
        if (at(TokenKind::Assign) && (peek() == TokenKind::Colon || peek() == TokenKind::RightBrace))
        {
            advance(); // `{count=}` also writes what stands in front of the '='.
        }
        if (!at(TokenKind::Colon) && !at(TokenKind::RightBrace))
        {
            errorExpected("'}'");
        }
        return finishItem(expr);
    }

    List<Node*> parseStatements()
    {
        std::vector<Node*> statements;
        while (!at(TokenKind::EndOfFile))
        {
            const uint32_t start = position;
            statements.push_back(finishItem(parseStatement()));
            recover(start);
        }
        return arena.copy(statements);
    }

private:
    const SourceFile& file;
    Diagnostics& diagnostics;
    Arena& arena;
    const std::vector<Token>& tokens;
    std::vector<AccessBlock>& accessBlocks;
    /// The word of the `public` or `internal` block around the declaration, or none.
    uint32_t accessBlock = None;
    /// For every opening bracket, the index of the one that closes it, or none.
    /// It has no entries for the tokens before `firstIndex`.
    std::vector<uint32_t> closing;
    const uint32_t firstIndex;
    uint32_t position;
    uint32_t depth = 0;
    /// Set by an error and cleared once parsing is back on solid ground. While
    /// it is set, further errors are consequences of the first and stay quiet.
    bool panicking = false;

    // Limits that keep hostile or generated input from exhausting the stack,
    // here and in every later pass that walks the tree. Depth counts nested
    // calls of the parser. Height also counts what loops build, such as
    // a + b + c, which is a tall tree although no call is nested.
    static constexpr uint32_t maxDepth = 512;
    static constexpr uint32_t maxHeight = 2000;

    struct Finished
    {
        uint32_t firstToken;
        uint32_t height;
    };

    /// The nodes that are complete but not yet part of a larger one.
    std::vector<Finished> finished;
    /// The declaration or statement being parsed is too tall to keep.
    bool isTooTall = false;

    // ------------------------------------------------------------ tokens

    TokenKind kind(uint32_t index) const { return index < tokens.size() ? tokens[index].kind : TokenKind::EndOfFile; }

    TokenKind current() const { return tokens[position].kind; }

    TokenKind peek(uint32_t ahead = 1) const { return kind(position + ahead); }

    bool at(TokenKind wanted) const { return current() == wanted; }

    std::string_view text(uint32_t index) const { return file.text(tokens[index].range); }

    /// Whether nothing stands between a token and the one after it.
    bool adjacent(uint32_t index) const { return index + 1 < tokens.size() && tokens[index].range.end == tokens[index + 1].range.begin; }

    void advance()
    {
        if (!at(TokenKind::EndOfFile))
        {
            ++position;
        }
    }

    bool accept(TokenKind wanted)
    {
        if (!at(wanted))
        {
            return false;
        }
        advance();
        return true;
    }

    Report error(SourceRange range, std::string message, std::string hint = {})
    {
        Report report;
        // The lexer has already explained a broken token.
        const bool explained = tokens[position].isBroken || (position > 0 && tokens[position - 1].isBroken);
        if (!panicking && !explained)
        {
            report = diagnostics.error(range, std::move(message), std::move(hint));
        }
        panicking = true;
        return report;
    }

    Report errorHere(std::string message, std::string hint = {})
    {
        return error(tokens[position].range, std::move(message), std::move(hint));
    }

    Report errorExpected(std::string_view what, std::string hint = {})
    {
        return errorHere(std::format("expected {}, found {}", what, describeCurrent()), std::move(hint));
    }

    std::string describeCurrent() const
    {
        if (at(TokenKind::Name))
        {
            return std::format("'{}'", text(position));
        }
        return std::string(describe(current()));
    }

    bool expect(TokenKind wanted, std::string hint = {})
    {
        if (accept(wanted))
        {
            return true;
        }
        if (hint.empty())
        {
            hint = hintFor(wanted);
        }
        if (wanted == TokenKind::Semicolon && position > 0)
        {
            // Point at the end of the code that lacks it, not at the next line.
            const uint32_t end = tokens[position - 1].range.end;
            error({end, end}, std::format("expected ';', found {}", describeCurrent()), std::move(hint));
        }
        else
        {
            errorExpected(describe(wanted), std::move(hint));
        }
        return false;
    }

    /// What helps if something else is where this should be.
    std::string hintFor(TokenKind wanted) const
    {
        if (at(TokenKind::Name) && (text(position) == "and" || text(position) == "or"))
        {
            return std::format("write '{}' instead of '{}'", text(position) == "and" ? "&&" : "||", text(position));
        }
        if (atOldMember())
        {
            return "write '.' to reach a member, also through a pointer";
        }
        if (at(TokenKind::QuestionQuestion) && wanted == TokenKind::RightBracket)
        {
            return "put the value with '?\?' in parentheses, as in '[..(end ?\? 3)]'";
        }
        switch (wanted)
        {
        case TokenKind::Semicolon:
            return at(TokenKind::RightParen) || at(TokenKind::RightBracket)
                ? std::format("remove '{}', because it closes nothing", text(position))
                : "end the statement with ';'";
        case TokenKind::RightParen: return "close the '(' with ')'";
        case TokenKind::RightBracket: return "close the '[' with ']'";
        default: return "";
        }
    }

    /// Whether '->' is here, as C writes it.
    bool atOldMember() const { return at(TokenKind::Minus) && peek() == TokenKind::Greater && adjacent(position); }

    /// Goes behind `word { ... } word (...) { ... };`, so that it gives only one error.
    void skipBlocks()
    {
        while (peek() == TokenKind::LeftBrace || peek() == TokenKind::LeftParen)
        {
            advance();
            while ((at(TokenKind::LeftBrace) || at(TokenKind::LeftParen)) && closingOf(position) != None)
            {
                position = closingOf(position) + 1;
            }
            if (!at(TokenKind::Catch) && !at(TokenKind::While) && !(at(TokenKind::Name) && text(position) == "finally"))
            {
                break;
            }
        }
        accept(TokenKind::Semicolon);
        panicking = false;
    }

    /// Reports words and signs that other languages have at the start of a statement or a
    /// declaration. Returns whether there was one, and stands behind it if the rest can be read.
    bool explainForeign(bool isStatement)
    {
        if (panicking)
        {
            return false;
        }
        const TokenKind next = peek();
        const TokenKind second = peek(2);
        if (at(TokenKind::Static) && isStatement)
        {
            errorHere("a local variable cannot be 'static'", "declare it outside of the function, or make it a field");
            return true;
        }
        if (at(TokenKind::Try) && next == TokenKind::LeftBrace)
        {
            errorHere("there is no 'try' block", "write 'catch' after each call that can fail, as in 'save() catch (e) { ... }'")
                .note("'try' goes before one call, and passes its error on to the caller")
                .explain("unhandled-error");
            skipBlocks();
            return true;
        }
        if (at(TokenKind::Plus) && next == TokenKind::Plus && adjacent(position))
        {
            errorHere("there is no '++' operator", std::format("write '{} += 1'", second == TokenKind::Name ? text(position + 2) : "x"))
                .explain("increment");
            return true;
        }
        if (at(TokenKind::Minus) && next == TokenKind::Minus && adjacent(position))
        {
            errorHere("there is no '--' operator", std::format("write '{} -= 1'", second == TokenKind::Name ? text(position + 2) : "x"))
                .explain("increment");
            return true;
        }
        if (!at(TokenKind::Name))
        {
            return false;
        }
        const std::string_view word = text(position);
        const bool isValue = next == TokenKind::Name || next == TokenKind::Integer || next == TokenKind::String || next == TokenKind::New;
        if (word == "const" && (next == TokenKind::Name || next == TokenKind::Star) && second != TokenKind::Assign)
        {
            errorHere("there is no 'const'", "remove it")
                .note("a variable can change only if it is declared with 'var'")
                .explain("immutable");
            panicking = false;
            advance();
            return false; // The rest is a declaration like any other.
        }
        const bool isFunction = word == "fn" || word == "func" || word == "function" || word == "def" || word == "fun";
        if (isFunction && next == TokenKind::Name && (second == TokenKind::LeftParen || second == TokenKind::Less))
        {
            errorHere(std::format("there is no '{}'", word), "begin with the type of the result, as in 'int32 add(int32 a, int32 b)'")
                .note("'void' means that there is no result")
                .explain("function-syntax");
            return true;
        }
        if (word == "using" && next == TokenKind::Name)
        {
            errorHere("there is no 'using'", "write 'import' and the name of a module, as in 'import std.console;'")
                .explain("unknown-module");
            return true;
        }
        if (word == "namespace" && next == TokenKind::Name)
        {
            errorHere("there are no namespaces", "remove it")
                .note("each file is a module of its own, and others import it by its name")
                .explain("unknown-module");
            return true;
        }
        if (word == "typedef")
        {
            errorHere("there is no 'typedef'", "write 'type Name = int32;'");
            return true;
        }
        if (word == "template" && next == TokenKind::Less)
        {
            errorHere("there is no 'template'", "write the parameters after the name, as in 'T largest<T>(T a, T b)'")
                .explain("generic-arguments");
            return true;
        }
        if (next == TokenKind::Colon && second == TokenKind::Colon)
        {
            const bool isStream = word == "std" && kind(position + 3) == TokenKind::Name &&
                (text(position + 3) == "cout" || text(position + 3) == "cerr" || text(position + 3) == "print" ||
                    text(position + 3) == "println");
            error(tokens[position + 1].range, "there is no '::' operator",
                isStream ? "write 'console.printLine(...)', with 'import std.console;' at the start of the file"
                         : std::format("write '{}.' instead of '{}::'", word, word));
            return true;
        }
        if (next == TokenKind::LeftBracket && peek(2) != TokenKind::EndOfFile && closingOf(position + 1) != None &&
            kind(closingOf(position + 1) + 1) == TokenKind::Name)
        {
            const uint32_t close = closingOf(position + 1);
            const std::string size(file.text({tokens[position + 1].range.begin, tokens[close].range.end}));
            error({tokens[position].range.begin, tokens[close].range.end},
                "the brackets of an array type come before the type of the elements",
                std::format("write '{}{} {}'", size, word, text(close + 1)))
                .explain("type-syntax");
            return true;
        }
        if (!isStatement)
        {
            return false;
        }
        if (word == "foreach" && next == TokenKind::LeftParen)
        {
            errorHere("there is no 'foreach'", "write 'for (item in items)'").explain("for-loop");
            return true;
        }
        if ((word == "elif" || word == "elsif" || word == "elseif") && next == TokenKind::LeftParen)
        {
            errorHere(std::format("there is no '{}'", word), "write 'else if'");
            return true;
        }
        if (word == "do" && next == TokenKind::LeftBrace)
        {
            errorHere("there is no 'do' loop", "write 'while (true) { ... }', and leave it with 'if (!condition) { break; }' at its end");
            skipBlocks();
            return true;
        }
        if ((word == "throw" || word == "raise") && (isValue || next == TokenKind::Dot))
        {
            errorHere("there are no exceptions", "write 'fail' and a value of an enum, as in 'fail .NotFound;'")
                .note("a function that can fail says so in its result type, as in '!int32'")
                .explain("unhandled-error");
            return true;
        }
        if ((word == "delete" || word == "free") && next == TokenKind::Name && second == TokenKind::Semicolon)
        {
            errorHere(std::format("there is no '{}'", word), "remove the statement")
                .note("a value is released by itself when its owner ends")
                .explain("moved-value");
            return true;
        }
        if (word == "goto" && next == TokenKind::Name)
        {
            errorHere(
                "there is no 'goto'", "leave a loop with 'break', also an outer one with a label: 'rows: for (...)' and 'break rows;'");
            return true;
        }
        return false;
    }

    Name parseName(std::string_view what)
    {
        if (at(TokenKind::Name))
        {
            return takeName();
        }
        if (isKeyword(current()))
        {
            errorHere(std::format("{} is a keyword and cannot be {}", describe(current()), what),
                "choose another name. A keyword has a fixed meaning in the language");
            // Read on as if it were a name, unless it starts the next thing.
            if (peek() == TokenKind::Assign || peek() == TokenKind::LeftParen)
            {
                return takeName();
            }
        }
        else
        {
            errorExpected(what);
        }
        return {};
    }

    /// A name in a place where keywords are ordinary names.
    Name parseWord(std::string_view what) { return isKeyword(current()) ? takeName() : parseName(what); }

    Name takeName()
    {
        const Name name{text(position), position};
        advance();
        return name;
    }

    void matchBrackets()
    {
        closing.assign(tokens.size() - firstIndex, None);
        std::vector<uint32_t> open;
        for (uint32_t i = firstIndex; i < tokens.size(); ++i)
        {
            switch (tokens[i].kind)
            {
            case TokenKind::LeftParen:
            case TokenKind::LeftBracket:
            case TokenKind::LeftBrace: open.push_back(i); break;
            case TokenKind::RightParen: close(open, TokenKind::LeftParen, i); break;
            case TokenKind::RightBracket: close(open, TokenKind::LeftBracket, i); break;
            case TokenKind::RightBrace: close(open, TokenKind::LeftBrace, i); break;
            default: break;
            }
        }
    }

    void close(std::vector<uint32_t>& open, TokenKind opener, uint32_t index)
    {
        // A brace outranks the others, so that one missing ')' does not spoil
        // the rest of the file.
        while (!open.empty() && tokens[open.back()].kind != opener)
        {
            if (opener != TokenKind::LeftBrace)
            {
                return;
            }
            open.pop_back();
        }
        if (!open.empty())
        {
            closing[open.back() - firstIndex] = index;
            open.pop_back();
        }
    }

    uint32_t closingOf(uint32_t index) const { return closing[index - firstIndex]; }

    /// After an error, skips to the end of the statement or declaration that
    /// began at `start`. Always moves forward.
    void recover(uint32_t start)
    {
        const bool wasReported = panicking;
        if (panicking)
        {
            // The error can be deep in brackets, whose end is not the one of the statement.
            for (uint32_t i = start; i < position && position < tokens.size() - 1; ++i)
            {
                const uint32_t end = closingOf(i);
                if (end != None && end >= position)
                {
                    position = i;
                }
                else if (end != None)
                {
                    i = end;
                }
            }
            while (!at(TokenKind::EndOfFile) && !at(TokenKind::RightBrace))
            {
                if (at(TokenKind::Semicolon))
                {
                    advance();
                    break;
                }
                if (position > start && startsStatement(current()))
                {
                    break;
                }
                const bool wasBrace = at(TokenKind::LeftBrace);
                position = closingOf(position) != None ? closingOf(position) + 1 : position + 1;
                if (wasBrace && !at(TokenKind::Semicolon) && !at(TokenKind::Else))
                {
                    break;
                }
            }
            panicking = false;
        }
        if (position == start)
        {
            if (!wasReported)
            {
                errorHere(std::format("unexpected {}", describeCurrent()));
                panicking = false;
            }
            advance();
        }
    }

    static bool startsStatement(TokenKind kind)
    {
        switch (kind)
        {
        case TokenKind::Break:
        case TokenKind::Continue:
        case TokenKind::Defer:
        case TokenKind::Enum:
        case TokenKind::ErrDefer:
        case TokenKind::Fail:
        case TokenKind::For:
        case TokenKind::Import:
        case TokenKind::Interface:
        case TokenKind::Class:
        case TokenKind::Discard:
        case TokenKind::Internal:
        case TokenKind::Override:
        case TokenKind::Protected:
        case TokenKind::Public:
        case TokenKind::Return:
        case TokenKind::Test:
        case TokenKind::Union:
        case TokenKind::Val:
        case TokenKind::While: return true;
        default: return false;
        }
    }

    // ------------------------------------------------------------ nodes

    template <typename T>
    T* finish(T* node, uint32_t first)
    {
        node->firstToken = first;
        node->endToken = std::max(position, first);
        // Everything that starts at or after this node is inside it.
        uint32_t height = 0;
        while (!finished.empty() && finished.back().firstToken >= first)
        {
            height = std::max(height, finished.back().height);
            finished.pop_back();
        }
        finished.push_back({first, height + 1});
        if (height + 1 > maxHeight && !isTooTall)
        {
            errorHere("this code is too long or nested too deeply", "split it into smaller functions");
            isTooTall = true;
        }
        return node;
    }

    /// Ends an item of the file. One that is too tall is left out of the tree.
    Node* finishItem(Node* item)
    {
        finished.clear();
        return std::exchange(isTooTall, false) ? errorNode() : item;
    }

    template <typename T>
    T* make()
    {
        return arena.create<T>();
    }

    Node* errorNode() { return finish(make<ErrorNode>(), position); }

    class DepthGuard
    {
    public:
        explicit DepthGuard(uint32_t& depth) : depth(depth) { ++depth; }

        ~DepthGuard() { --depth; }

        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;

    private:
        uint32_t& depth;
    };

    bool tooDeep()
    {
        if (depth <= maxDepth)
        {
            return false;
        }
        errorHere("this code is nested too deeply", "move the inner part into a function or a variable");
        return true;
    }

    // ------------------------------------------------------------ scanning
    //
    // Types and expressions share many tokens. These functions look ahead
    // without building anything. Each returns the index after what it
    // recognized, or none.

    uint32_t scanPath(uint32_t index) const
    {
        if (kind(index) != TokenKind::Name)
        {
            return None;
        }
        ++index;
        while (kind(index) == TokenKind::Dot && kind(index + 1) == TokenKind::Name)
        {
            index += 2;
        }
        return index;
    }

    uint32_t scanNamed(uint32_t index, uint32_t level = 0) const
    {
        index = scanPath(index);
        if (index != None && kind(index) == TokenKind::Less)
        {
            const uint32_t end = scanGenericArguments(index, level + 1);
            return end != None ? end : index;
        }
        return index;
    }

    uint32_t scanGenericArguments(uint32_t index, uint32_t level = 0) const
    {
        do
        {
            ++index;
            switch (kind(index))
            {
            case TokenKind::Integer:
            case TokenKind::Character:
            case TokenKind::True:
            case TokenKind::False: ++index; break;
            default: index = scanType(index, level + 1);
            }
            if (index == None)
            {
                return None;
            }
        } while (kind(index) == TokenKind::Comma);
        return kind(index) == TokenKind::Greater ? index + 1 : None;
    }

    uint32_t scanPrefixType(uint32_t index, uint32_t level = 0) const
    {
        if (level > maxDepth)
        {
            return None;
        }
        while (true)
        {
            switch (kind(index))
            {
            case TokenKind::Own:
            case TokenKind::Raw:
                ++index;
                if (kind(index) == TokenKind::Name)
                {
                    index = scanNamed(index, level);
                    return kind(index) == TokenKind::LeftParen ? scanFunctionParameters(index, level) : None;
                }
                if (kind(index) != TokenKind::Star && kind(index) != TokenKind::LeftParen && !isSlice(index))
                {
                    return None;
                }
                continue;
            case TokenKind::Star: index += kind(index + 1) == TokenKind::Var ? 2 : 1; continue;
            case TokenKind::Question:
            case TokenKind::QuestionQuestion:
            case TokenKind::Bang: ++index; continue;
            case TokenKind::LeftBracket:
                if (closingOf(index) == None)
                {
                    return None;
                }
                index = isSlice(index) && kind(index + 2) == TokenKind::Var ? index + 3 : closingOf(index) + 1;
                continue;
            case TokenKind::LeftParen:
            {
                const uint32_t end = scanType(index + 1, level + 1);
                return end != None && kind(end) == TokenKind::RightParen ? end + 1 : None;
            }
            case TokenKind::Name:
                index = scanNamed(index, level);
                if (kind(index) == TokenKind::Bang)
                {
                    ++index;
                    continue;
                }
                return index;
            default: return None;
            }
        }
    }

    bool isSlice(uint32_t index) const { return kind(index) == TokenKind::LeftBracket && kind(index + 1) == TokenKind::RightBracket; }

    /// Whether a type such as `own void(int32)` starts here, if a type does.
    bool isOwnedFunction(uint32_t index) const
    {
        return (kind(index) == TokenKind::Own || kind(index) == TokenKind::Raw) && kind(index + 1) == TokenKind::Name;
    }

    uint32_t scanType(uint32_t index, uint32_t level = 0) const
    {
        const bool isWhole = isOwnedFunction(index);
        index = scanPrefixType(index, level);
        if (index != None && kind(index) == TokenKind::LeftParen && !isWhole)
        {
            const uint32_t end = scanFunctionParameters(index, level);
            return end != None ? end : index;
        }
        return index;
    }

    uint32_t scanFunctionParameters(uint32_t index, uint32_t level) const
    {
        if (kind(index + 1) == TokenKind::RightParen)
        {
            return index + 2;
        }
        do
        {
            index = scanParameterType(index + 1, level + 1);
        } while (index != None && kind(index) == TokenKind::Comma);
        return index != None && kind(index) == TokenKind::RightParen ? index + 1 : None;
    }

    /// With `var` or `own` in front. This looks at every token once, because a second
    /// look at each level would take forever for types nested in types.
    uint32_t scanParameterType(uint32_t index, uint32_t level) const
    {
        if (isOwnedFunction(index))
        {
            const uint32_t end = level > maxDepth ? None : scanNamed(index + 1, level);
            return end != None && kind(end) == TokenKind::LeftParen ? scanFunctionParameters(end, level) : end;
        }
        const bool isMode = kind(index) == TokenKind::Var || (kind(index) == TokenKind::Own && !startsOwnedType(index));
        return scanType(isMode ? index + 1 : index, level);
    }

    /// Whether `own` in front of a parameter is a part of the type after it. Otherwise it
    /// says that a function takes over a value.
    bool startsOwnedType(uint32_t index) const
    {
        if (isOwnedFunction(index))
        {
            return kind(scanNamed(index + 1)) == TokenKind::LeftParen;
        }
        return kind(index + 1) == TokenKind::Star || kind(index + 1) == TokenKind::LeftParen || isSlice(index + 1);
    }

    /// Whether a type followed by a name starts here.
    bool atDeclaration() const
    {
        const uint32_t end = scanType(position);
        return end != None && kind(end) == TokenKind::Name;
    }

    /// Whether `(a, b) =>` starts at this index, with or without `own`.
    bool isLambda(uint32_t index) const
    {
        index += kind(index) == TokenKind::Own ? 1 : 0;
        return kind(index) == TokenKind::LeftParen && closingOf(index) != None && kind(closingOf(index) + 1) == TokenKind::Arrow;
    }

    /// Whether the '<' here opens generic arguments and not a comparison.
    bool atGenericArguments() const
    {
        if (!at(TokenKind::Less))
        {
            return false;
        }
        const uint32_t end = scanGenericArguments(position);
        if (end == None)
        {
            return false;
        }
        switch (kind(end))
        {
        case TokenKind::LeftParen:
        case TokenKind::RightParen:
        case TokenKind::Dot:
        case TokenKind::Comma:
        case TokenKind::Semicolon:
        case TokenKind::RightBracket:
        case TokenKind::RightBrace: return true;
        default: return false;
        }
    }

    // ------------------------------------------------------------ types

    Node* parseType()
    {
        const uint32_t first = position;
        const bool isWhole = isOwnedFunction(position);
        Node* type = parsePrefixType();
        return at(TokenKind::LeftParen) && !isWhole ? parseFunctionTypeAfter(type, first) : type;
    }

    FunctionType* parseFunctionTypeAfter(Node* result, uint32_t first)
    {
        expect(TokenKind::LeftParen);
        auto* function = make<FunctionType>();
        function->result = result;
        std::vector<ParameterType> parameters;
        if (!at(TokenKind::RightParen))
        {
            do
            {
                ParameterType parameter;
                parameter.mode = parseMode();
                parameter.type = parseType();
                parameters.push_back(parameter);
            } while (accept(TokenKind::Comma));
        }
        expect(TokenKind::RightParen);
        function->parameters = arena.copy(parameters);
        return finish(function, first);
    }

    /// Reads `var` or `own` in front of the type of a parameter. An `own` that is a part
    /// of the type stays where it is.
    PassMode parseMode()
    {
        if (accept(TokenKind::Var))
        {
            return PassMode::Change;
        }
        if (at(TokenKind::Own) && !startsOwnedType(position))
        {
            advance();
            if (at(TokenKind::Own))
            {
                errorHere("'own' is written twice", "remove one of them");
            }
            return PassMode::Take;
        }
        return PassMode::Read;
    }

    Node* parsePrefixType()
    {
        const DepthGuard guard(depth);
        if (tooDeep())
        {
            return errorNode();
        }
        const uint32_t first = position;
        switch (current())
        {
        case TokenKind::Own: return parseOwnedType(Ownership::Owned);
        case TokenKind::Raw: return parseOwnedType(Ownership::Raw);
        case TokenKind::Star: return parsePointerOrSlice(Ownership::Borrowed, first);
        case TokenKind::LeftBracket:
        {
            if (isSlice(position))
            {
                return parsePointerOrSlice(Ownership::Borrowed, first);
            }
            advance();
            auto* array = make<ArrayType>();
            array->length = parseExpr();
            expect(TokenKind::RightBracket);
            array->element = parsePrefixType();
            return finish(array, first);
        }
        case TokenKind::Question:
        case TokenKind::QuestionQuestion:
        {
            const bool twice = at(TokenKind::QuestionQuestion);
            advance();
            auto* optional = make<OptionalType>();
            optional->value = parsePrefixType();
            finish(optional, first);
            if (twice)
            {
                auto* outer = make<OptionalType>();
                outer->value = optional;
                return finish(outer, first);
            }
            return optional;
        }
        case TokenKind::Bang:
        {
            advance();
            auto* result = make<ResultType>();
            result->value = parsePrefixType();
            return finish(result, first);
        }
        case TokenKind::LeftParen:
        {
            advance();
            Node* type = parseType();
            expect(TokenKind::RightParen);
            return type;
        }
        case TokenKind::Name:
        {
            Node* named = parseNamedType();
            if (accept(TokenKind::Bang))
            {
                auto* result = make<ResultType>();
                result->error = named;
                result->value = parsePrefixType();
                return finish(result, first);
            }
            return named;
        }
        default: errorExpected("a type"); return errorNode();
        }
    }

    /// After `own` or `raw`.
    Node* parseOwnedType(Ownership ownership)
    {
        const uint32_t first = position;
        advance();
        if (at(TokenKind::Star) || isSlice(position))
        {
            return parsePointerOrSlice(ownership, first);
        }
        const bool hasParens = accept(TokenKind::LeftParen);
        const uint32_t inner = position;
        if (!hasParens && !at(TokenKind::Name))
        {
            errorExpected("'*', '[]' or the type of a function",
                std::format("remove '{}', which is only for those", ownership == Ownership::Owned ? "own" : "raw"));
            return errorNode();
        }
        Node* result = hasParens ? parsePrefixType() : parseNamedType();
        if (!at(TokenKind::LeftParen))
        {
            ownership == Ownership::Owned ? error(tokens[first].range, "'own' is only for pointers, slices and functions", "remove 'own'")
                                                .note("a value of any other type always owns what is in it")
                                          : error(tokens[first].range, "'raw' is only for pointers, slices and functions", "remove 'raw'");
            return errorNode();
        }
        FunctionType* function = parseFunctionTypeAfter(result, inner);
        function->ownership = ownership;
        if (hasParens)
        {
            expect(TokenKind::RightParen);
        }
        return finish(function, first);
    }

    Node* parsePointerOrSlice(Ownership ownership, uint32_t first)
    {
        const bool isPointer = accept(TokenKind::Star);
        if (!isPointer)
        {
            position += 2;
        }
        bool isMutable = accept(TokenKind::Var);
        if (isMutable && ownership == Ownership::Owned)
        {
            error(tokens[position - 1].range, "'var' is not needed after 'own'", "remove 'var'")
                .note("what an owned pointer leads to can change whenever the variable that holds the pointer can");
            isMutable = false;
        }
        Node* target = parsePrefixType();
        if (isPointer)
        {
            auto* pointer = make<PointerType>();
            pointer->ownership = ownership;
            pointer->isMutable = isMutable;
            pointer->target = target;
            return finish(pointer, first);
        }
        auto* slice = make<SliceType>();
        slice->ownership = ownership;
        slice->isMutable = isMutable;
        slice->element = target;
        return finish(slice, first);
    }

    Node* parseNamedType()
    {
        const uint32_t first = position;
        auto* named = make<NamedType>();
        std::vector<Name> path{parseName("a type name")};
        while (at(TokenKind::Dot))
        {
            advance();
            path.push_back(parseName("a type name"));
        }
        named->path = arena.copy(path);
        if (at(TokenKind::Less))
        {
            named->arguments = parseGenericArguments();
        }
        return finish(named, first);
    }

    List<Node*> parseGenericArguments()
    {
        std::vector<Node*> arguments;
        expect(TokenKind::Less);
        do
        {
            arguments.push_back(parseGenericArgument());
        } while (accept(TokenKind::Comma));
        expect(TokenKind::Greater);
        return arena.copy(arguments);
    }

    Node* parseGenericArgument()
    {
        switch (current())
        {
        case TokenKind::Integer:
        case TokenKind::Character:
        case TokenKind::True:
        case TokenKind::False: return parseLiteral();
        default: return parseType();
        }
    }

    // ------------------------------------------------------------ expressions

    Node* parseExpr()
    {
        const DepthGuard guard(depth);
        if (tooDeep())
        {
            return errorNode();
        }
        if (Node* special = parseSpecialExpr())
        {
            return special;
        }
        const uint32_t first = position;
        return parseExprAfter(parseBinary(orLevel), first);
    }

    /// Expressions that only stand alone, never as an operand.
    Node* parseSpecialExpr()
    {
        const uint32_t first = position;
        if (at(TokenKind::Switch))
        {
            return parseSwitch();
        }
        if (accept(TokenKind::If))
        {
            auto* node = make<IfExpr>();
            node->condition = parseCondition();
            node->thenValue = startsJump() ? parseJump() : parseExpr();
            if (!at(TokenKind::Else))
            {
                errorExpected("'else'", "add 'else' with the value for the other case")
                    .note("an 'if' that is used as a value needs one for both cases");
            }
            accept(TokenKind::Else);
            node->elseValue = startsJump() ? parseJump() : parseExpr();
            return finish(node, first);
        }
        if (accept(TokenKind::Struct))
        {
            auto* node = make<StructExpr>();
            node->members = parseMembers(nullptr);
            return finish(node, first);
        }
        if (isLambda(position))
        {
            return parseLambda();
        }
        return nullptr;
    }

    Node* parseLambda()
    {
        const uint32_t first = position;
        auto* node = make<LambdaExpr>();
        node->isOwning = accept(TokenKind::Own);
        expect(TokenKind::LeftParen);
        std::vector<Parameter> parameters;
        while (!at(TokenKind::RightParen))
        {
            Parameter parameter;
            parameter.mode = parseMode();
            if (!at(TokenKind::Name) || (peek() != TokenKind::Comma && peek() != TokenKind::RightParen))
            {
                parameter.type = parseType();
            }
            parameter.name = parseName("a parameter name");
            parameters.push_back(parameter);
            if (!accept(TokenKind::Comma))
            {
                break;
            }
        }
        expect(TokenKind::RightParen);
        node->parameters = arena.copy(parameters);
        expect(TokenKind::Arrow);
        node->body = at(TokenKind::LeftBrace) ? parseBlock() : parseExpr();
        return finish(node, first);
    }

    /// Parses `??` and `catch` after an operand that is already parsed.
    Node* parseExprAfter(Node* value, uint32_t first)
    {
        value = parseCoalesceAfter(value, first);
        if (accept(TokenKind::Catch))
        {
            auto* node = make<CatchExpr>();
            node->value = value;
            node->error = parseErrorName();
            node->fallback = at(TokenKind::LeftBrace) ? parseBlock() : startsJump() ? parseJump() : parseExpr();
            return finish(node, first);
        }
        return value;
    }

    Node* parseCoalesceAfter(Node* left, uint32_t first)
    {
        // `??` groups to the right. The operands are collected first, so a
        // long chain does not use up the stack.
        std::vector<std::pair<Node*, uint32_t>> operands{{left, first}};
        while (accept(TokenKind::QuestionQuestion))
        {
            const uint32_t begin = position;
            if (startsJump())
            {
                operands.emplace_back(parseJump(), begin);
                break;
            }
            operands.emplace_back(parseBinary(orLevel), begin);
        }
        Node* result = operands.back().first;
        for (size_t i = operands.size() - 1; i-- > 0;)
        {
            auto* node = make<BinaryExpr>();
            node->op = BinaryOperator::Coalesce;
            node->left = operands[i].first;
            node->right = result;
            result = finish(node, operands[i].second);
        }
        return result;
    }

    Name parseErrorName()
    {
        expect(TokenKind::LeftParen, "write 'catch (e)', or 'catch (_)' to ignore the error");
        const Name name = parseName("a name for the error");
        expect(TokenKind::RightParen);
        return name;
    }

    struct Operator
    {
        BinaryOperator op;
        int level;
        uint32_t tokenCount = 1;
    };

    static constexpr int orLevel = 1;
    static constexpr int andLevel = 2;
    static constexpr int compareLevel = 3;

    std::optional<Operator> currentOperator() const
    {
        using enum BinaryOperator;
        switch (current())
        {
        case TokenKind::OrOr: return Operator{Or, orLevel};
        case TokenKind::AndAnd: return Operator{And, andLevel};
        case TokenKind::EqualEqual: return Operator{Equal, compareLevel};
        case TokenKind::NotEqual: return Operator{NotEqual, compareLevel};
        case TokenKind::Less: return Operator{Less, compareLevel};
        case TokenKind::LessEqual: return Operator{LessEqual, compareLevel};
        case TokenKind::GreaterEqual: return Operator{GreaterEqual, compareLevel};
        case TokenKind::Greater:
            if (adjacent(position) && peek() == TokenKind::Greater)
            {
                return Operator{ShiftRight, 7, 2};
            }
            if (atShiftRightAssign())
            {
                return std::nullopt;
            }
            return Operator{Greater, compareLevel};
        case TokenKind::Pipe: return Operator{BitOr, 4};
        case TokenKind::Caret: return Operator{BitXor, 5};
        case TokenKind::Amp: return Operator{BitAnd, 6};
        case TokenKind::ShiftLeft: return Operator{ShiftLeft, 7};
        case TokenKind::Plus: return Operator{Add, 8};
        case TokenKind::Minus: return Operator{Subtract, 8};
        case TokenKind::WrapPlus: return Operator{WrapAdd, 8};
        case TokenKind::WrapMinus: return Operator{WrapSubtract, 8};
        case TokenKind::Star: return Operator{Multiply, 9};
        case TokenKind::Slash: return Operator{Divide, 9};
        case TokenKind::Percent: return Operator{Remainder, 9};
        case TokenKind::WrapStar: return Operator{WrapMultiply, 9};
        default: return std::nullopt;
        }
    }

    bool atShiftRightAssign() const { return at(TokenKind::Greater) && adjacent(position) && peek() == TokenKind::GreaterEqual; }

    /// Whether the `is` of `shape is .Circle(radius)` is here, which is a name elsewhere.
    bool atIs() const
    {
        return at(TokenKind::Name) && text(position) == "is" && (peek() == TokenKind::Dot || peek() == TokenKind::Name);
    }

    Node* parseIs(Node* subject, uint32_t first, bool isTaken)
    {
        advance();
        auto* node = make<IsExpr>();
        node->subject = subject;
        node->isTaken = isTaken;
        if (!at(TokenKind::Dot))
        {
            errorHere("'is' checks for a value of an enum", std::format("write 'is .{}'", text(position))).explain("missing-case");
            panicking = false;
        }
        accept(TokenKind::Dot);
        node->pattern = parseVariantPattern();
        return finish(node, first);
    }

    /// `c in 'a'..='z'`
    Node* parseInRange(Node* value, uint32_t first)
    {
        const uint32_t word = position;
        advance();
        auto* node = make<InRange>();
        node->value = value;
        node->low = parseBinary(compareLevel + 1);
        if (!at(TokenKind::Range) && !at(TokenKind::RangeInclusive))
        {
            const std::string_view list = file.text({tokens[word + 1].range.begin, tokens[std::max(position, word + 2) - 1].range.end});
            errorExpected(
                "'..' or '..='", std::format("'in' checks whether a value is in a range. For a list, write '{}.contains(...)'", list));
            node->high = errorNode();
            return finish(node, first);
        }
        node->isInclusive = at(TokenKind::RangeInclusive);
        advance();
        node->high = parseBinary(compareLevel + 1);
        return finish(node, first);
    }

    /// `val found = find(x)` in a condition.
    Node* parseNamedValue()
    {
        const uint32_t first = position;
        auto* node = make<NamedValue>();
        node->isMutable = at(TokenKind::Var);
        advance();
        if (at(TokenKind::Dot))
        {
            errorHere("a condition checks for a value of an enum with 'is'", "write 'if (shape is .Circle(r))'").explain("missing-case");
        }
        node->name = parseName("a variable name");
        expect(TokenKind::Assign, "write the value that can be null, as in 'if (val found = find(x))'");
        node->value = parseBinary(compareLevel);
        if (at(TokenKind::QuestionQuestion) || at(TokenKind::Catch))
        {
            errorHere(std::format("{} needs parentheses in a condition that names its value", describe(current())),
                std::format("write '{} = (...)', with parentheses around the whole value", node->name.text))
                .explain("null-check");
        }
        return finish(node, first);
    }

    Node* parseBinary(int minimum)
    {
        const uint32_t first = position;
        const bool isNamed = (at(TokenKind::Val) || at(TokenKind::Var)) && minimum <= compareLevel &&
            (peek() == TokenKind::Dot || (peek() == TokenKind::Name && peek(2) == TokenKind::Assign));
        const bool isTaken = at(TokenKind::Own) && minimum <= compareLevel;
        position += isTaken ? 1 : 0;
        Node* left = isNamed ? parseNamedValue() : parseUnary();
        bool compared = isNamed;
        if (isTaken && !atIs())
        {
            error(tokens[first].range, "expected an expression, found 'own'", "remove 'own'");
            return left;
        }
        while (true)
        {
            if (at(TokenKind::In) && minimum <= compareLevel)
            {
                if (compared)
                {
                    errorHere("comparisons cannot be chained", "write '&&' between them");
                    return left;
                }
                compared = true;
                left = parseInRange(left, first);
                continue;
            }
            if (atIs() && minimum <= compareLevel)
            {
                if (compared)
                {
                    errorHere("comparisons cannot be chained", "write '&&' between them");
                    return left;
                }
                compared = true;
                left = parseIs(left, first, isTaken);
                continue;
            }
            const auto next = currentOperator();
            if (!next || next->level < minimum)
            {
                return left;
            }
            if (next->level == compareLevel)
            {
                if (compared)
                {
                    errorHere("comparisons cannot be chained", "compare twice, as in 'a < b && b < c'");
                    return left;
                }
                compared = true;
            }
            else if (next->level < compareLevel)
            {
                compared = false;
            }
            position += next->tokenCount;
            auto* node = make<BinaryExpr>();
            node->op = next->op;
            node->left = left;
            node->right = parseBinary(next->level + 1);
            left = finish(node, first);
        }
    }

    Node* parseUnary()
    {
        const DepthGuard guard(depth);
        if (tooDeep())
        {
            return errorNode();
        }
        const uint32_t first = position;
        UnaryOperator op;
        switch (current())
        {
        case TokenKind::Minus: op = UnaryOperator::Negate; break;
        case TokenKind::Bang: op = UnaryOperator::Not; break;
        case TokenKind::Tilde: op = UnaryOperator::Complement; break;
        case TokenKind::Star: op = UnaryOperator::Dereference; break;
        case TokenKind::Amp: op = peek() == TokenKind::Var ? UnaryOperator::MutableAddress : UnaryOperator::Address; break;
        case TokenKind::Try: op = UnaryOperator::Try; break;
        case TokenKind::Comptime: op = UnaryOperator::Comptime; break;
        case TokenKind::Unsafe: op = UnaryOperator::Unsafe; break;
        default: return parsePostfix();
        }
        advance();
        if (op == UnaryOperator::MutableAddress)
        {
            advance();
        }
        auto* node = make<UnaryExpr>();
        node->op = op;
        node->operand = parseUnary();
        return finish(node, first);
    }

    Node* parsePostfix()
    {
        const uint32_t first = position;
        Node* value = parsePrimary();
        while (true)
        {
            if (accept(TokenKind::Dot))
            {
                auto* node = make<MemberExpr>();
                node->base = value;
                node->name = parseWord("a member name");
                if (atGenericArguments())
                {
                    node->arguments = parseGenericArguments();
                }
                value = finish(node, first);
            }
            else if (at(TokenKind::LeftParen))
            {
                auto* node = make<CallExpr>();
                node->callee = value;
                node->arguments = parseArguments();
                value = finish(node, first);
            }
            else if (accept(TokenKind::LeftBracket))
            {
                value = parseIndexAfter(value, first);
            }
            else
            {
                return value;
            }
        }
    }

    Node* parseVarArgument()
    {
        const uint32_t first = position;
        advance();
        auto* node = make<VarArgument>();
        node->value = parseUnary();
        return finish(node, first);
    }

    Node* parseArgument() { return at(TokenKind::Var) ? parseVarArgument() : parseExpr(); }

    /// `width = 800` in a call.
    Node* parseNamedArgument()
    {
        const uint32_t first = position;
        auto* node = make<NamedArgument>();
        node->name = takeName();
        advance();
        node->value = parseArgument();
        return finish(node, first);
    }

    List<Node*> parseArguments()
    {
        std::vector<Node*> arguments;
        expect(TokenKind::LeftParen);
        while (!at(TokenKind::RightParen))
        {
            arguments.push_back(at(TokenKind::Name) && peek() == TokenKind::Assign ? parseNamedArgument() : parseArgument());
            if (arguments.size() > 1 && arguments.back()->kind != NodeKind::NamedArgument &&
                arguments[arguments.size() - 2]->kind == NodeKind::NamedArgument && !panicking)
            {
                error(tokens[arguments.back()->firstToken].range, "an argument without a name cannot follow one with a name",
                    "write its name as well, or move it to the front")
                    .explain("wrong-arguments");
            }
            if (!accept(TokenKind::Comma))
            {
                break;
            }
        }
        expect(TokenKind::RightParen);
        return arena.copy(arguments);
    }

    Node* parseIndexAfter(Node* base, uint32_t first)
    {
        Node* low = nullptr;
        if (!at(TokenKind::Range))
        {
            const uint32_t begin = position;
            const bool hasParens = at(TokenKind::LeftParen); // An `if` without them takes all that follows.
            low = parseSpecialExpr();
            if (low == nullptr)
            {
                low = parseBinary(orLevel);
                if (!at(TokenKind::Range))
                {
                    low = parseExprAfter(low, begin);
                }
            }
            if (!at(TokenKind::Range) || (low->kind == NodeKind::IfExpr && !hasParens))
            {
                auto* node = make<IndexExpr>();
                node->base = base;
                node->index = low;
                expect(TokenKind::RightBracket);
                return finish(node, first);
            }
        }
        accept(TokenKind::Range);
        auto* node = make<SliceExpr>();
        node->base = base;
        node->low = low;
        node->high = at(TokenKind::RightBracket) ? nullptr : parseBinary(orLevel);
        expect(TokenKind::RightBracket);
        return finish(node, first);
    }

    Node* parseLiteral()
    {
        const uint32_t first = position;
        auto* node = make<LiteralExpr>();
        node->literal = current();
        advance();
        return finish(node, first);
    }

    Node* parsePrimary()
    {
        const uint32_t first = position;
        switch (current())
        {
        case TokenKind::Name:
        {
            if (text(position) == "not" && (peek() == TokenKind::Name || peek() == TokenKind::True || peek() == TokenKind::False))
            {
                errorHere("there is no 'not' operator", std::format("write '!{}'", text(position + 1)));
                return errorNode();
            }
            const uint32_t end = scanNamed(position);
            if (kind(end) == TokenKind::LeftBrace)
            {
                return parseStructLiteral();
            }
            auto* node = make<NameExpr>();
            node->name = takeName();
            if (atGenericArguments())
            {
                node->arguments = parseGenericArguments();
            }
            return finish(node, first);
        }
        case TokenKind::This: advance(); return finish(make<ThisExpr>(), first);
        case TokenKind::Base:
            advance();
            if (!at(TokenKind::Dot))
            {
                errorExpected("'.' after 'base'", "call a method of the base class, as in 'base.draw()'")
                    .note("'base' is not a value of its own");
            }
            return finish(make<BaseExpr>(), first);
        case TokenKind::New: return parseNew();
        case TokenKind::Integer:
        case TokenKind::Float:
        case TokenKind::Character:
        case TokenKind::String:
        case TokenKind::RawString:
        case TokenKind::True:
        case TokenKind::False:
        case TokenKind::Null: return parseLiteral();
        case TokenKind::LeftParen:
        {
            if (isLambda(position))
            {
                errorHere("a short function cannot be part of a larger expression", "put parentheses around the short function");
                return errorNode();
            }
            advance();
            const bool isNameAlone = at(TokenKind::Name) && peek() == TokenKind::RightParen;
            Node* inner = parseExpr();
            if (at(TokenKind::Comma) && !panicking)
            {
                errorHere("Tempra has no tuples",
                    "declare a struct with a name for each value, as in 'struct Size { int32 width; int32 height; }'");
                while (accept(TokenKind::Comma))
                {
                    parseExpr();
                }
            }
            expect(TokenKind::RightParen);
            if (isNameAlone && (at(TokenKind::Name) || at(TokenKind::Integer) || at(TokenKind::Float)))
            {
                error({tokens[first].range.begin, tokens[position - 1].range.end},
                    "a conversion is not written with parentheses around the type",
                    std::format("write 'cast<{}>({})'", text(first + 1), text(position)))
                    .explain("mixed-types");
            }
            return inner;
        }
        case TokenKind::Dot:
        {
            if (peek() == TokenKind::LeftBrace)
            {
                return parseStructLiteral();
            }
            if (peek() == TokenKind::LeftParen)
            {
                return parseImpliedType(); // The call follows.
            }
            advance();
            auto* node = make<VariantExpr>();
            node->name = parseName("the name of an enum value");
            return finish(node, first);
        }
        case TokenKind::LeftBracket: return parseArray();
        case TokenKind::Switch:
        case TokenKind::If:
        case TokenKind::Struct:
            errorHere(std::format("{} cannot be part of a larger expression", describe(current())),
                "put parentheses around it, or store it in a variable first");
            return errorNode();
        case TokenKind::Own:
        case TokenKind::Var:
            errorHere(std::format("{} cannot be used inside an expression", describe(current())),
                at(TokenKind::Var) ? "put it in front of a whole argument, as in 'rename(var ada)'"
                                   : "remove it. A value is moved into a function without a mark at the call");
            return errorNode();
        case TokenKind::Async:
        case TokenKind::Await:
        case TokenKind::Yield:
            errorHere(std::format("{} is reserved for a later version of Tempra", describe(current())), "choose another name");
            return errorNode();
        case TokenKind::AndAnd:
            errorHere("expected an expression, found '&&'", "store the first pointer in a variable, and take the address of that")
                .note("'&x' is a temporary value, so it has no address of its own");
            return errorNode();
        case TokenKind::Plus:
            if (position > 0 && kind(position - 1) == TokenKind::Plus)
            {
                errorHere("there is no '++' operator", "write 'x += 1' as a statement of its own").explain("increment");
            }
            else
            {
                errorHere("a number cannot begin with '+'", "remove the '+'");
            }
            return errorNode();
        case TokenKind::Pipe:
            errorHere("expected an expression, found '|'", "write a short function as in '(x) => x * 2'").explain("function-syntax");
            return errorNode();
        case TokenKind::LeftBrace:
            errorHere("expected an expression, found '{'",
                "write the name of the type before the '{', as in 'Point { x = 1 }'. A list has brackets, as in '[1, 2]'")
                .explain("missing-field");
            return errorNode();
        case TokenKind::Greater:
            if (position > 0 && kind(position - 1) == TokenKind::Minus && adjacent(position - 1))
            {
                errorHere("there is no '->' operator", "write '.' to reach a member, also through a pointer");
                return errorNode();
            }
            break;
        default: break;
        }
        errorExpected("an expression");
        return errorNode();
    }

    /// The dot in `.{ x = 1 }` and `.(1)`.
    Node* parseImpliedType()
    {
        const uint32_t first = position;
        advance();
        return finish(make<ImpliedType>(), first);
    }

    Node* parseNew()
    {
        const uint32_t first = position;
        advance();
        auto* node = make<NewExpr>();
        node->isChecked = accept(TokenKind::Question);
        if (accept(TokenKind::LeftParen))
        {
            node->allocator = parseExpr();
            expect(TokenKind::RightParen);
        }
        if (at(TokenKind::LeftBracket))
        {
            node->literal = parseArray();
            return finish(node, first);
        }
        const uint32_t start = position;
        node->type = at(TokenKind::Dot) ? parseImpliedType() : parseNamedType();
        if (at(TokenKind::LeftBrace))
        {
            position = start;
            node->type = nullptr;
            node->literal = parseStructLiteral();
            return finish(node, first);
        }
        if (!at(TokenKind::LeftParen))
        {
            errorExpected("'('", "write 'new Node()' for an object, or 'new [0; 10]' for an array");
        }
        node->arguments = parseArguments();
        return finish(node, first);
    }

    Node* parseArray()
    {
        const uint32_t first = position;
        advance();
        std::vector<Node*> elements;
        std::vector<Node*> keys;
        while (!at(TokenKind::RightBracket))
        {
            elements.push_back(parseExpr());
            if (elements.size() == 1 ? at(TokenKind::Colon) : !keys.empty())
            {
                keys.push_back(elements.back());
                expect(TokenKind::Colon, "write a ':' and a value after each key, as in '[\"Ada\": 36]'");
                elements.back() = parseExpr();
            }
            if (elements.size() == 1 && accept(TokenKind::Semicolon))
            {
                auto* fill = make<ArrayFill>();
                fill->value = elements[0];
                fill->count = parseExpr();
                expect(TokenKind::RightBracket);
                return finish(fill, first);
            }
            if (!accept(TokenKind::Comma))
            {
                break;
            }
        }
        expect(TokenKind::RightBracket);
        auto* node = make<ArrayLiteral>();
        node->elements = arena.copy(elements);
        node->keys = arena.copy(keys);
        return finish(node, first);
    }

    Node* parseStructLiteral()
    {
        const uint32_t first = position;
        auto* node = make<StructLiteral>();
        node->type = at(TokenKind::Dot) ? parseImpliedType() : parseNamedType();
        expect(TokenKind::LeftBrace);
        std::vector<FieldValue> fields;
        while (!at(TokenKind::RightBrace))
        {
            if (accept(TokenKind::Range))
            {
                if (at(TokenKind::Base) && peek() != TokenKind::Dot)
                {
                    errorHere("'base' is a keyword and cannot be a variable", "give the variable another name, as in '..old'")
                        .explain("missing-field");
                }
                node->rest = parseExpr();
                accept(TokenKind::Comma);
                if (!at(TokenKind::RightBrace) && !panicking)
                {
                    errorExpected("'}'", "write '..' and the value with the other fields at the end");
                }
                break;
            }
            FieldValue field;
            const bool isBare = !at(TokenKind::Name) && !isKeyword(current());
            if (isBare)
            {
                errorExpected("a field name", "write the name of the field before each value, as in 'Point { x = 1 }'")
                    .explain("missing-field");
            }
            field.name = isBare ? Name{} : parseWord("a field name");
            if (at(TokenKind::Colon))
            {
                errorHere("a field and its value are separated by '='", std::format("write '{} = ...'", field.name.text))
                    .explain("missing-field");
                panicking = false;
                advance();
            }
            else if (!isBare && tokens[position - 1].kind == TokenKind::Name && (at(TokenKind::Comma) || at(TokenKind::RightBrace)))
            {
                // `Point { x, y }` takes the variables with these names.
                auto* value = make<NameExpr>();
                value->name = field.name;
                field.value = finish(value, field.name.token);
                field.isShort = true;
                fields.push_back(field);
                if (!accept(TokenKind::Comma))
                {
                    break;
                }
                continue;
            }
            else
            {
                expect(TokenKind::Assign, "write the name of the field before each value, as in 'Point { x = 1 }'");
            }
            field.value = parseExpr();
            fields.push_back(field);
            if (!accept(TokenKind::Comma))
            {
                break;
            }
        }
        if (!accept(TokenKind::RightBrace))
        {
            errorExpected("',' or '}'", "separate the fields with ',', and close the '{' with '}'");
        }
        node->fields = arena.copy(fields);
        return finish(node, first);
    }

    // ------------------------------------------------------------ switch

    Node* parseSwitch()
    {
        const uint32_t first = position;
        advance();
        auto* node = make<SwitchExpr>();
        node->isTaken = peek() == TokenKind::Own && !isLambda(position + 1);
        node->subject = parseCondition(node->isTaken);
        expect(TokenKind::LeftBrace);
        std::vector<SwitchArm> arms;
        while (!at(TokenKind::RightBrace) && !at(TokenKind::EndOfFile) && !panicking)
        {
            const uint32_t start = position;
            SwitchArm arm;
            if (at(TokenKind::Name) && text(position) == "case" && peek() != TokenKind::Arrow && peek() != TokenKind::Dot &&
                peek() != TokenKind::Comma)
            {
                errorHere("a case is written without 'case'", "write '1 => ...,' or '.Red => { ... }'")
                    .note("no 'break' is needed, because only one case runs")
                    .explain("missing-case");
            }
            else if (at(TokenKind::Name) && text(position) == "default" && peek() == TokenKind::Colon)
            {
                errorHere("there is no 'default'", "write 'else => ...'").explain("missing-case");
            }
            arm.patterns = parsePatterns();
            if (at(TokenKind::If))
            {
                if (arm.patterns.front().kind == Pattern::Kind::Else)
                {
                    errorHere("'else' cannot have a condition", "write 'else => if (...) a else b'")
                        .note("it is for everything that no other case takes")
                        .explain("missing-case");
                    panicking = false;
                }
                advance();
                arm.guard = parseCondition();
            }
            expect(TokenKind::Arrow);
            const bool isBlock = at(TokenKind::LeftBrace);
            arm.body = isBlock ? parseBlock() : startsJump() ? parseJump() : parseExprOrAssignment();
            arms.push_back(arm);
            if (!accept(TokenKind::Comma) && !isBlock && !at(TokenKind::RightBrace))
            {
                errorExpected("',' or '}'", "end each case that is not a block with ','");
            }
            recoverCase(start);
        }
        expect(TokenKind::RightBrace);
        node->arms = arena.copy(arms);
        return finish(node, first);
    }

    /// After an error in a case, goes on with the next one.
    void recoverCase(uint32_t start)
    {
        if (!panicking)
        {
            return;
        }
        while (!at(TokenKind::EndOfFile))
        {
            if (at(TokenKind::RightBrace) || (position > start && findArrow()))
            {
                panicking = false;
                return;
            }
            // The next case can begin after what ends this one.
            while (!at(TokenKind::EndOfFile) && !at(TokenKind::RightBrace))
            {
                const bool isEnd = at(TokenKind::Comma) || at(TokenKind::Semicolon) || at(TokenKind::LeftBrace);
                position = closingOf(position) != None ? closingOf(position) + 1 : position + 1;
                if (isEnd)
                {
                    break;
                }
            }
        }
    }

    /// Whether a '=>' follows before anything ends.
    bool findArrow() const
    {
        for (uint32_t i = position; i < tokens.size() && i < position + 16; ++i)
        {
            const TokenKind kind = tokens[i].kind;
            if (kind == TokenKind::Arrow)
            {
                return true;
            }
            if (kind == TokenKind::Semicolon || kind == TokenKind::LeftBrace || kind == TokenKind::RightBrace || kind == TokenKind::EndOfFile)
            {
                return false;
            }
        }
        return false;
    }

    /// The rest of `.Circle(radius)`, behind the '.'.
    Pattern parseVariantPattern()
    {
        Pattern pattern;
        pattern.kind = Pattern::Kind::Variant;
        pattern.variant = parseName("the name of an enum value");
        if (accept(TokenKind::LeftParen))
        {
            std::vector<Binding> bindings;
            do
            {
                bindings.push_back(parseBinding());
            } while (accept(TokenKind::Comma));
            expect(TokenKind::RightParen);
            pattern.bindings = arena.copy(bindings);
        }
        return pattern;
    }

    List<Pattern> parsePatterns()
    {
        std::vector<Pattern> patterns;
        if (accept(TokenKind::Else))
        {
            patterns.push_back({});
            return arena.copy(patterns);
        }
        do
        {
            Pattern pattern;
            if (accept(TokenKind::Dot))
            {
                pattern = parseVariantPattern();
            }
            else
            {
                pattern.kind = Pattern::Kind::Constant;
                pattern.low = parsePatternConstant();
                if (accept(TokenKind::RangeInclusive))
                {
                    pattern.kind = Pattern::Kind::Range;
                    pattern.high = parsePatternConstant();
                }
                else if (at(TokenKind::Range))
                {
                    errorHere("'..' cannot be used in a case", "write '..=', which includes the last value");
                }
            }
            patterns.push_back(pattern);
        } while (accept(TokenKind::Comma));
        return arena.copy(patterns);
    }

    Node* parsePatternConstant()
    {
        const uint32_t first = position;
        switch (current())
        {
        case TokenKind::Minus:
        {
            advance();
            auto* node = make<UnaryExpr>();
            node->op = UnaryOperator::Negate;
            if (at(TokenKind::Integer))
            {
                node->operand = parseLiteral();
            }
            else
            {
                errorExpected("a whole number");
                node->operand = errorNode();
            }
            return finish(node, first);
        }
        case TokenKind::Integer:
        case TokenKind::Character:
        case TokenKind::String:
        case TokenKind::True:
        case TokenKind::False:
        case TokenKind::Null: return parseLiteral();
        case TokenKind::Name:
        {
            auto* name = make<NameExpr>();
            name->name = takeName();
            Node* value = finish(name, first);
            while (accept(TokenKind::Dot))
            {
                auto* member = make<MemberExpr>();
                member->base = value;
                member->name = parseName("a name");
                value = finish(member, first);
            }
            return value;
        }
        default: errorExpected("a case such as '.Red', a constant or 'else'"); return errorNode();
        }
    }

    Binding parseBinding()
    {
        Binding binding;
        if (accept(TokenKind::Dot))
        {
            const DepthGuard guard(depth);
            if (!tooDeep())
            {
                auto* inner = arena.create<Pattern>();
                *inner = parseVariantPattern();
                binding.inner = inner;
            }
            return binding;
        }
        if (at(TokenKind::Integer) || at(TokenKind::Character) || at(TokenKind::String) || at(TokenKind::True) || at(TokenKind::False) ||
            at(TokenKind::Null) || at(TokenKind::Minus))
        {
            errorExpected("a name", "give the data a name, and compare it in a condition, as in '.Key(k) if (k == 1) => ...'")
                .explain("missing-case");
            return binding;
        }
        if (accept(TokenKind::Star))
        {
            binding.kind = accept(TokenKind::Var) ? BindingKind::MutablePointer : BindingKind::Pointer;
        }
        else if (accept(TokenKind::Var))
        {
            binding.kind = BindingKind::Change;
        }
        binding.name = parseName("a name");
        return binding;
    }

    // ------------------------------------------------------------ statements

    Node* parseCondition(bool isTaken = false)
    {
        expect(TokenKind::LeftParen, "write the condition in parentheses, as in 'if (count > 3)'");
        position += isTaken ? 1 : 0;
        Node* value = parseExpr();
        if (at(TokenKind::Assign))
        {
            errorHere("'=' assigns a value and cannot be used as a condition", "write '==' to compare").explain("assignment-in-condition");
            advance();
            parseExpr();
        }
        expect(TokenKind::RightParen);
        return value;
    }

    Block* parseBlock()
    {
        const uint32_t first = position;
        auto* block = make<Block>();
        const DepthGuard guard(depth);
        if (tooDeep() || !expect(TokenKind::LeftBrace))
        {
            return finish(block, first);
        }
        std::vector<Node*> statements;
        while (!at(TokenKind::RightBrace) && !at(TokenKind::EndOfFile))
        {
            const uint32_t start = position;
            statements.push_back(parseStatement());
            recover(start);
        }
        if (accept(TokenKind::RightBrace))
        {
            panicking = false;
        }
        else
        {
            error(tokens[first].range, "this '{' is never closed", "add the missing '}'");
        }
        block->statements = arena.copy(statements);
        return finish(block, first);
    }

    /// The body of an `if` or a loop.
    Block* parseBody()
    {
        if (!at(TokenKind::LeftBrace))
        {
            errorExpected("'{'", "put the body in braces, even if it is a single statement");
        }
        return parseBlock();
    }

    Node* parseStatement()
    {
        if (explainForeign(true))
        {
            return errorNode();
        }
        const uint32_t first = position;
        switch (current())
        {
        case TokenKind::LeftBrace: return parseBlock();
        case TokenKind::Val:
        case TokenKind::Var:
            return withSemicolon(peek() == TokenKind::Dot ? parseUnpack()
                    : atTakeApart()                       ? parseTakeApart()
                                                          : parseLocal(),
                first);
        case TokenKind::If: return parseIf();
        case TokenKind::Switch: return parseSwitch();
        case TokenKind::While:
        case TokenKind::For: return parseLoop({});
        case TokenKind::Return:
        case TokenKind::Fail:
        case TokenKind::Break:
        case TokenKind::Continue: return withSemicolon(parseJump(), first);
        case TokenKind::Defer:
        case TokenKind::ErrDefer:
        {
            auto* node = make<DeferStmt>();
            node->onErrorOnly = at(TokenKind::ErrDefer);
            advance();
            if (at(TokenKind::LeftBrace))
            {
                node->body = parseBlock();
                return finish(node, first);
            }
            node->body = parseSimple(false);
            return withSemicolon(node, first);
        }
        case TokenKind::Unsafe:
            if (peek() == TokenKind::LeftBrace || peek() == TokenKind::Asm)
            {
                advance();
                auto* node = make<UnsafeStmt>();
                node->body = at(TokenKind::Asm) ? parseAsm() : parseBlock();
                return finish(node, first);
            }
            return parseSimpleStatement();
        case TokenKind::Discard:
            advance();
            if (!at(TokenKind::This))
            {
                errorExpected("'this'", "write 'discard this;'")
                    .note("this is the only use of 'discard'. It leaves out the destructor of the object");
            }
            accept(TokenKind::This);
            return withSemicolon(make<DiscardStmt>(), first);
        case TokenKind::Asm: return parseAsm();
        case TokenKind::Comptime: return parseComptime();
        case TokenKind::Else:
            errorHere("this 'else' does not belong to an 'if'",
                "put it right after the '}' of the 'if', and check that the braces before it match");
            return errorNode();
        case TokenKind::Semicolon: errorHere("there is no statement before this ';'", "remove the ';'"); return errorNode();
        case TokenKind::Name:
            if (peek() == TokenKind::Colon)
            {
                const Name label = takeName();
                advance();
                if (!at(TokenKind::While) && !at(TokenKind::For))
                {
                    errorExpected("'while' or 'for'", "put the label in front of a loop, as in 'rows: for (...)'")
                        .note("only loops can have labels");
                    return errorNode();
                }
                return parseLoop(label);
            }
            break;
        default: break;
        }
        if (at(TokenKind::Own) || at(TokenKind::Raw) || atDeclaration())
        {
            return withSemicolon(parseLocal(), first);
        }
        return parseSimpleStatement();
    }

    Node* parseSimpleStatement()
    {
        const uint32_t first = position;
        Node* statement = parseSimple(true);
        const auto* call = as<CallStmt>(statement);
        const auto* caught = call != nullptr ? as<CatchExpr>(call->call) : nullptr;
        if (caught != nullptr && caught->fallback->kind == NodeKind::Block)
        {
            return statement; // It ends with a block, like an `if`.
        }
        return withSemicolon(statement, first);
    }

    template <typename T>
    Node* withSemicolon(T* node, uint32_t first)
    {
        if (at(TokenKind::Plus) && peek() == TokenKind::Plus)
        {
            errorHere("there is no '++' operator", "write '+= 1'").explain("increment");
        }
        else if (at(TokenKind::Minus) && peek() == TokenKind::Minus)
        {
            errorHere("there is no '--' operator", "write '-= 1'").explain("increment");
        }
        else if (at(TokenKind::Question))
        {
            errorHere("there is no '? :' operator", "write 'if (condition) a else b'").explain("conditional-value");
        }
        else if (at(TokenKind::Else) && as<LocalStmt>(node) != nullptr)
        {
            errorHere("'else' is only for the values of an enum here", "write '?? return' after a value that can be null")
                .explain("null-check");
        }
        if (at(TokenKind::Semicolon) || !endsWithBlock(node))
        {
            if (expect(TokenKind::Semicolon))
            {
                panicking = false;
            }
        }
        return finish(node, first);
    }

    /// Whether this is `val name = call() catch (error) { ... }`, or an assignment like it.
    /// It ends with a block, like an `if`.
    bool endsWithBlock(const Node* node) const
    {
        const auto* local = as<LocalStmt>(node);
        const auto* apart = as<TakeApartStmt>(node);
        const auto* assignment = as<AssignStmt>(node);
        const Node* value = local != nullptr ? local->value : apart != nullptr ? apart->value : assignment != nullptr ? assignment->value : nullptr;
        if (const auto* unpack = as<UnpackStmt>(node))
        {
            return !panicking && unpack->otherwise->kind == NodeKind::Block;
        }
        const auto* caught = value != nullptr ? as<CatchExpr>(value) : nullptr;
        return !panicking && caught != nullptr && caught->fallback->kind == NodeKind::Block;
    }

    Node* parseLocal()
    {
        const uint32_t first = position;
        auto* node = make<LocalStmt>();
        const bool isVal = accept(TokenKind::Val);
        node->isMutable = !isVal && accept(TokenKind::Var);
        const bool inferred =
            isVal || (node->isMutable && at(TokenKind::Name) && (peek() == TokenKind::Assign || peek() == TokenKind::Semicolon));
        if (!inferred)
        {
            node->type = parseType();
        }
        if (isVal && (at(TokenKind::Question) || at(TokenKind::Star) || at(TokenKind::LeftBracket)))
        {
            errorExpected("a variable name", "remove 'val', because a declaration has either 'val' or a type").explain("declaration");
        }
        else if (!isVal && at(TokenKind::LeftBracket) && node->type != nullptr)
        {
            errorExpected("a variable name", "write the brackets in front of the type, as in '[]int32' or '[4]int32'")
                .explain("type-syntax");
        }
        node->name = parseName("a variable name");
        if (inferred || !at(TokenKind::Semicolon))
        {
            parseInitializer(node->name, node->value, isVal);
        }
        return finish(node, first);
    }

    /// Whether `val (x, y) = ...` begins here, and not `var (*Node(int32)) find = ...`, whose type has parentheses.
    bool atTakeApart() const
    {
        if (peek() != TokenKind::LeftParen)
        {
            return false;
        }
        const uint32_t end = closingOf(position + 1);
        return at(TokenKind::Val) || end == None || kind(end + 1) != TokenKind::Name;
    }

    /// `val (x, y) = point`
    Node* parseTakeApart()
    {
        const uint32_t first = position;
        auto* node = make<TakeApartStmt>();
        node->isMutable = at(TokenKind::Var);
        advance();
        advance();
        node->names = parseFieldNames("as in 'val (x, y) = point;'");
        if (expect(TokenKind::Assign, "write the value to take apart, as in 'val (x, y) = point;'"))
        {
            node->value = parseExpr();
        }
        else
        {
            node->value = errorNode();
        }
        return finish(node, first);
    }

    /// The names for the fields of a struct, behind the '('.
    List<Name> parseFieldNames(std::string_view example)
    {
        std::vector<Name> names;
        do
        {
            if (at(TokenKind::Name) && peek() == TokenKind::Name)
            {
                errorHere("the names between the parentheses have no types", std::format("write only the names, {}", example))
                    .note("each variable gets the type of its field")
                    .explain("declaration");
                panicking = false;
                advance();
            }
            names.push_back(parseName("a variable name"));
        } while (accept(TokenKind::Comma));
        expect(TokenKind::RightParen);
        return arena.copy(names);
    }

    /// `val .Circle(r) = shape else return`
    Node* parseUnpack()
    {
        const uint32_t first = position;
        auto* node = make<UnpackStmt>();
        if (at(TokenKind::Var))
        {
            errorHere("'var' goes before the name that can change", "write 'val .Name(var x) = ...'").explain("declaration");
            panicking = false;
        }
        advance();
        advance();
        node->pattern = parseVariantPattern();
        if (!expect(TokenKind::Assign, "write the value to look into, as in 'val .Circle(r) = shape else return;'"))
        {
            node->value = errorNode();
            node->otherwise = errorNode();
            return finish(node, first);
        }
        node->isTaken = at(TokenKind::Own) && !isLambda(position);
        position += node->isTaken ? 1 : 0;
        node->value = parseExpr();
        if (!at(TokenKind::Else))
        {
            errorExpected("'else'", std::format("say what happens if it is not '.{}', as in '... else return;'", node->pattern.variant.text))
                .explain("missing-case");
            node->otherwise = errorNode();
            return finish(node, first);
        }
        advance();
        node->otherwise = at(TokenKind::LeftBrace) ? parseBlock() : startsJump() ? parseJump() : parseExpr();
        return finish(node, first);
    }

    void parseInitializer(const Name& name, Node*& value, bool isVal)
    {
        if (accept(TokenKind::Assign))
        {
            value = parseExpr();
            return;
        }
        value = errorNode();
        if (at(TokenKind::Semicolon))
        {
            errorHere(std::format("'{}' is declared without a value", name.text), std::format("add a value, as in '{} = 0'", name.text))
                .note("a variable whose type is written can get its value later, as in 'int32 count;'")
                .explain("uninitialized");
        }
        else if (at(TokenKind::LeftParen))
        {
            errorHere("a function cannot be declared inside another function",
                "move it out, or use a short function such as 'val double = (int32 x) => x * 2;'");
        }
        else if (at(TokenKind::LeftBracket))
        {
            errorExpected("'='", "write the size before the type of the elements, as in '[4]int32 numbers'");
        }
        else if (isVal && at(TokenKind::Colon))
        {
            errorHere("a type is not written after the name",
                std::format("write 'int32 {} = ...', with the type in front, or 'val {} = ...' without one", name.text, name.text))
                .explain("type-syntax");
        }
        else if (isVal && at(TokenKind::Name))
        {
            errorExpected("'='", "remove 'val', because a declaration has either 'val' or a type").explain("declaration");
        }
        else if (isVal && at(TokenKind::Less))
        {
            errorExpected(
                "'='", std::format("remove 'val', because a declaration has either 'val' or a type, as in '{}<...> name = ...'", name.text))
                .explain("declaration");
        }
        else if (at(TokenKind::Comma))
        {
            errorExpected("'='", "declare each variable in a statement of its own").explain("declaration");
        }
        else
        {
            errorExpected("'='");
        }
    }

    std::optional<BinaryOperator> compoundOperator() const
    {
        using enum BinaryOperator;
        switch (current())
        {
        case TokenKind::PlusAssign: return Add;
        case TokenKind::MinusAssign: return Subtract;
        case TokenKind::StarAssign: return Multiply;
        case TokenKind::SlashAssign: return Divide;
        case TokenKind::PercentAssign: return Remainder;
        case TokenKind::AmpAssign: return BitAnd;
        case TokenKind::PipeAssign: return BitOr;
        case TokenKind::CaretAssign: return BitXor;
        case TokenKind::ShiftLeftAssign: return ShiftLeft;
        case TokenKind::WrapPlusAssign: return WrapAdd;
        case TokenKind::WrapMinusAssign: return WrapSubtract;
        case TokenKind::WrapStarAssign: return WrapMultiply;
        case TokenKind::Greater: return atShiftRightAssign() ? std::optional(ShiftRight) : std::nullopt;
        default: return std::nullopt;
        }
    }

    /// Parses what follows the target of an assignment. Null if there is no '=' here.
    Node* parseAssignmentTo(Node* target, uint32_t first)
    {
        const auto op = compoundOperator();
        if (!op && !at(TokenKind::Assign))
        {
            return nullptr;
        }
        position += atShiftRightAssign() ? 2 : 1;
        auto* node = make<AssignStmt>();
        node->target = target;
        node->isCompound = op.has_value();
        node->op = op.value_or(BinaryOperator::Add);
        node->value = parseExpr();
        return finish(node, first);
    }

    /// What stands behind the '=>' of a case.
    Node* parseExprOrAssignment()
    {
        const uint32_t first = position;
        Node* value = parseExpr();
        Node* const assignment = parseAssignmentTo(value, first);
        return assignment != nullptr ? assignment : value;
    }

    /// An assignment, or a call used as a statement.
    Node* parseSimple(bool allowsBlock)
    {
        const uint32_t first = position;
        const bool isTry = at(TokenKind::Try);
        position += isTry ? 1 : 0;
        const uint32_t afterTry = position;
        const bool isUnsafe = at(TokenKind::Unsafe);
        position += isUnsafe ? 1 : 0;
        const uint32_t inner = position;
        const bool isDereference = !isTry && !isUnsafe && at(TokenKind::Star);
        Node* value = isDereference ? parseUnary() : parsePostfix();

        if (!isTry && !isUnsafe)
        {
            if (Node* const assignment = parseAssignmentTo(value, first))
            {
                return assignment;
            }
        }
        if (value->kind != NodeKind::CallExpr)
        {
            explainBadStatement(value, inner);
            return errorNode();
        }
        for (const bool isInner : {true, false})
        {
            if (isInner ? isUnsafe : isTry)
            {
                auto* node = make<UnaryExpr>();
                node->op = isInner ? UnaryOperator::Unsafe : UnaryOperator::Try;
                node->operand = value;
                value = finish(node, isInner ? afterTry : first);
            }
        }
        if (at(TokenKind::Catch) && !isUnsafe)
        {
            advance();
            auto* node = make<CatchExpr>();
            node->value = value;
            node->error = parseErrorName();
            if (startsJump())
            {
                node->fallback = parseJump();
            }
            else
            {
                if (!allowsBlock)
                {
                    errorExpected("a jump such as 'return'", "put the whole statement in braces");
                }
                else if (!at(TokenKind::LeftBrace))
                {
                    errorExpected("'{'", "handle the error in a block, as in 'catch (e) { ... }'")
                        .note("the result of this call is not used, so another value would have no effect");
                }
                node->fallback = parseBlock();
            }
            value = finish(node, first);
        }
        auto* node = make<CallStmt>();
        node->call = value;
        return finish(node, first);
    }

    void explainBadStatement(const Node* value, uint32_t first)
    {
        if (panicking)
        {
            return;
        }
        const bool plus = at(TokenKind::Plus) && peek() == TokenKind::Plus;
        const bool minus = at(TokenKind::Minus) && peek() == TokenKind::Minus;
        if (plus || minus)
        {
            errorHere(std::format("there is no '{}' operator", plus ? "++" : "--"),
                std::format("write '{} {} 1'", file.text({tokens[first].range.begin, tokens[position - 1].range.end}), plus ? "+=" : "-="))
                .explain("increment");
        }
        else if (atOldMember())
        {
            errorHere("there is no '->' operator", "write '.' to reach a member, also through a pointer");
        }
        else if (value->kind == NodeKind::NameExpr && at(TokenKind::Star) && peek() == TokenKind::Name && peek(2) == TokenKind::Assign)
        {
            errorHere("the '*' of a pointer type comes before the type", std::format("write '*{} {}'", text(first), text(position + 1)))
                .explain("type-syntax");
        }
        else
        {
            error({tokens[first].range.begin, tokens[std::max(position, first + 1) - 1].range.end}, "this expression has no effect",
                "use its value, or write '_ = ...' to discard it")
                .note("only assignments and calls can be statements of their own")
                .explain("no-effect");
        }
    }

    bool startsJump() const { return at(TokenKind::Return) || at(TokenKind::Fail) || at(TokenKind::Break) || at(TokenKind::Continue); }

    Node* parseJump()
    {
        const uint32_t first = position;
        auto* node = make<JumpExpr>();
        switch (current())
        {
        case TokenKind::Return:
            advance();
            node->jump = JumpKind::Return;
            if (!endsValue())
            {
                node->value = parseExpr();
            }
            break;
        case TokenKind::Fail:
            advance();
            node->jump = JumpKind::Fail;
            node->value = parseExpr();
            break;
        default:
            node->jump = at(TokenKind::Break) ? JumpKind::Break : JumpKind::Continue;
            advance();
            if (at(TokenKind::Name))
            {
                node->label = takeName();
            }
        }
        return finish(node, first);
    }

    bool endsValue() const
    {
        switch (current())
        {
        case TokenKind::Semicolon:
        case TokenKind::Comma:
        case TokenKind::RightBrace:
        case TokenKind::RightParen:
        case TokenKind::RightBracket:
        case TokenKind::Else:
        case TokenKind::EndOfFile: return true;
        // After `x ?? return`, a `catch` or a range belongs to the outside.
        case TokenKind::Catch: return true;
        default: return false;
        }
    }

    Node* parseIf()
    {
        // A loop, so a long `else if` chain does not use up the stack.
        std::vector<IfStmt*> chain;
        while (true)
        {
            const uint32_t begin = position;
            accept(TokenKind::If);
            auto* node = make<IfStmt>();
            node->condition = parseCondition();
            node->thenBody = parseBody();
            node->firstToken = begin;
            if (!chain.empty())
            {
                chain.back()->elseBody = node;
            }
            chain.push_back(node);
            if (panicking || !accept(TokenKind::Else))
            {
                break;
            }
            if (!at(TokenKind::If))
            {
                node->elseBody = parseBody();
                break;
            }
        }
        // From the inside out, so that the height of the chain is counted.
        for (size_t i = chain.size(); i-- > 0;)
        {
            finish(chain[i], chain[i]->firstToken);
        }
        return chain.front();
    }

    Node* parseLoop(Name label)
    {
        const uint32_t first = label ? label.token : position;
        if (accept(TokenKind::While))
        {
            auto* node = make<WhileStmt>();
            node->label = label;
            node->condition = parseCondition();
            node->body = parseBody();
            return finish(node, first);
        }
        accept(TokenKind::For);
        auto* node = make<ForStmt>();
        node->label = label;
        if (const uint32_t end = endOfThreePartLoop(); end != None)
        {
            errorHere("Tempra has no 'for' loop with three parts", "loop over a range, as in 'for (i in 0..10)', or use 'while'")
                .explain("for-loop");
            position = end;
            node->sequence = errorNode();
            node->body = parseBody();
            return finish(node, first);
        }
        expect(TokenKind::LeftParen, "write 'for (item in items)' for a list, or 'for (i in 0..10)' for numbers");
        if (at(TokenKind::Name) && peek() == TokenKind::Comma)
        {
            node->index = takeName();
            advance();
        }
        if (at(TokenKind::LeftParen))
        {
            advance();
            node->names = parseFieldNames("as in 'for ((x, y) in points)'");
        }
        else
        {
            node->item = parseBinding();
            if (node->item.inner != nullptr)
            {
                error(tokens[position - 1].range, "a loop goes through every element, and cannot pick out one value of an enum",
                    "give the element a name, and check it with 'is' inside the loop")
                    .explain("for-loop");
                panicking = false;
            }
        }
        if (!at(TokenKind::In))
        {
            if (at(TokenKind::Name) && (peek() == TokenKind::In || peek() == TokenKind::Colon) && position > 0)
            {
                error(tokens[position - 1].range, "the variable of a loop is written without a type",
                    std::format("write 'for ({} in ...)'", text(position)))
                    .explain("for-loop");
            }
            else
            {
                errorExpected("'in'", "write 'for (item in items)' for a list, or 'for (i in 0..10)' for numbers").explain("for-loop");
            }
        }
        accept(TokenKind::In);
        parseSequence(*node);
        // These two are words only here, so they can still be names.
        if (at(TokenKind::Name) && text(position) == "by")
        {
            advance();
            node->step = parseBinary(orLevel);
        }
        if (at(TokenKind::Name) && text(position) == "reversed")
        {
            advance();
            node->isReversed = true;
            if (at(TokenKind::Name) && text(position) == "by")
            {
                errorHere("'by' must come before 'reversed'", "write it as in '0..10 by 2 reversed'").explain("for-loop");
            }
        }
        expect(TokenKind::RightParen);
        node->body = parseBody();
        return finish(node, first);
    }

    /// If the parentheses here hold a loop as C writes it, the index after them.
    uint32_t endOfThreePartLoop() const
    {
        if (!at(TokenKind::LeftParen) || closingOf(position) == None)
        {
            return None;
        }
        for (uint32_t i = position + 1; i < closingOf(position); ++i)
        {
            if (kind(i) == TokenKind::Semicolon)
            {
                return closingOf(position) + 1;
            }
            if (closingOf(i) != None)
            {
                i = closingOf(i);
            }
        }
        return None;
    }

    void parseSequence(ForStmt& loop)
    {
        const uint32_t first = position;
        loop.sequence = parseSpecialExpr();
        if (loop.sequence != nullptr)
        {
            return;
        }
        loop.sequence = parseBinary(orLevel);
        if (at(TokenKind::Range) || at(TokenKind::RangeInclusive))
        {
            loop.isRange = true;
            loop.isInclusive = at(TokenKind::RangeInclusive);
            advance();
            loop.rangeEnd = parseBinary(orLevel);
        }
        else
        {
            loop.sequence = parseExprAfter(loop.sequence, first);
        }
    }

    Node* parseComptime()
    {
        const uint32_t first = position;
        advance();
        auto* node = make<ComptimeStmt>();
        switch (current())
        {
        case TokenKind::LeftBrace: node->body = parseBlock(); return finish(node, first);
        case TokenKind::If: node->body = parseIf(); return finish(node, first);
        case TokenKind::While:
        case TokenKind::For: node->body = parseLoop({}); return finish(node, first);
        default:
            if (!at(TokenKind::Val) && !at(TokenKind::Var) && !atDeclaration())
            {
                errorExpected("a block, 'if', a loop or a variable after 'comptime'");
                return errorNode();
            }
            node->body = parseLocal();
            return withSemicolon(node, first);
        }
    }

    Node* parseAsm()
    {
        const uint32_t first = position;
        advance();
        auto* node = make<AsmStmt>();
        expect(TokenKind::LeftParen);
        node->code = position;
        if (!accept(TokenKind::RawString))
        {
            expect(TokenKind::String);
        }
        expect(TokenKind::RightParen);
        if (accept(TokenKind::LeftBrace))
        {
            std::vector<AsmOperand> operands;
            while (!at(TokenKind::RightBrace))
            {
                operands.push_back(parseAsmOperand());
                if (!accept(TokenKind::Comma))
                {
                    break;
                }
            }
            expect(TokenKind::RightBrace);
            node->operands = arena.copy(operands);
        }
        return withSemicolon(node, first);
    }

    AsmOperand parseAsmOperand()
    {
        AsmOperand operand;
        const std::string_view word = text(position);
        if (at(TokenKind::In))
        {
            operand.kind = AsmOperand::Kind::In;
        }
        else if (at(TokenKind::Name) && word == "out")
        {
            operand.kind = AsmOperand::Kind::Out;
        }
        else if (at(TokenKind::Name) && word == "inout")
        {
            operand.kind = AsmOperand::Kind::InOut;
        }
        else if (at(TokenKind::Name) && word == "clobber")
        {
            operand.kind = AsmOperand::Kind::Clobber;
        }
        else
        {
            errorExpected("'in', 'out', 'inout' or 'clobber'");
            operand.value = errorNode();
            return operand;
        }
        advance();
        expect(TokenKind::LeftParen);
        operand.place = position;
        expect(TokenKind::String);
        expect(TokenKind::RightParen);
        if (operand.kind != AsmOperand::Kind::Clobber)
        {
            operand.value = parseExpr();
        }
        return operand;
    }

    // ------------------------------------------------------------ declarations

    List<Attribute> parseAttributes()
    {
        std::vector<Attribute> attributes;
        while (at(TokenKind::Attribute))
        {
            Attribute attribute;
            const bool hasArguments = adjacent(position) && peek() == TokenKind::LeftParen;
            attribute.name = takeName();
            if (hasArguments)
            {
                attribute.arguments = parseArguments();
                if (attribute.arguments.empty())
                {
                    error(tokens[attribute.name.token].range, "these parentheses are empty", "remove them");
                }
            }
            attributes.push_back(attribute);
        }
        return arena.copy(attributes);
    }

    static Access accessOf(TokenKind word)
    {
        return word == TokenKind::Public ? Access::Public : word == TokenKind::Protected ? Access::Protected : Access::Internal;
    }

    /// Reports that this word stands in a block that already says who can use what is in it.
    void errorInAccessBlock()
    {
        const TokenKind around = kind(accessBlock);
        const bool isSame = current() == around;
        errorHere(isSame ? std::format("everything in this block is already {}", describe(around))
                         : std::format("{} is not allowed inside a {} block", describe(current()), describe(around)),
            isSame ? std::format("remove {}", describe(around)) : "move it out of the block")
            .at(tokens[accessBlock].range, "the block starts here");
        panicking = false;
    }

    Modifiers parseModifiers()
    {
        Modifiers modifiers;
        modifiers.attributes = parseAttributes();
        modifiers.startToken = position;
        while (true)
        {
            const TokenKind word = current();
            const bool isAccess = word == TokenKind::Public || word == TokenKind::Protected || word == TokenKind::Internal;
            const bool isMethod = word == TokenKind::Static || word == TokenKind::Virtual || word == TokenKind::Override ||
                (word == TokenKind::Abstract && peek() != TokenKind::Class);
            if (word == TokenKind::Private)
            {
                errorHere("there is no 'private'", "remove 'private'")
                    .note("a declaration without 'public' or 'internal' can already be used only in its own file")
                    .explain("private-name");
                panicking = false;
                advance();
                continue;
            }
            if (!isAccess && !isMethod)
            {
                if (accessBlock != None && modifiers.access == Access::File)
                {
                    modifiers.access = accessOf(kind(accessBlock));
                    modifiers.isFromBlock = true;
                }
                return modifiers;
            }
            if (isAccess && accessBlock != None)
            {
                errorInAccessBlock();
            }
            uint32_t& token = isAccess ? modifiers.accessToken : modifiers.methodToken;
            if (token != 0 || (isAccess && modifiers.methodToken != 0))
            {
                errorHere(token != 0 ? std::format("{} cannot be combined with {}", describe(word), describe(kind(token)))
                                     : std::format("{} must come before {}", describe(word), describe(kind(modifiers.methodToken))),
                    token != 0 ? std::string("remove one of them")
                               : std::format("write '{} {}'", text(position), text(modifiers.methodToken)));
                panicking = false;
            }
            token = position;
            if (isAccess)
            {
                modifiers.access = accessOf(word);
            }
            else
            {
                modifiers.method = word == TokenKind::Static ? MethodKind::Static
                    : word == TokenKind::Virtual             ? MethodKind::Virtual
                    : word == TokenKind::Override            ? MethodKind::Override
                                                             : MethodKind::Abstract;
            }
            advance();
        }
    }

    /// Modifiers of something that is not a method.
    Modifiers parsePlainModifiers(bool isInClass)
    {
        const Modifiers modifiers = parseModifiers();
        checkPlain(modifiers, isInClass);
        return modifiers;
    }

    void checkPlain(const Modifiers& modifiers, bool isInClass)
    {
        if (modifiers.method != MethodKind::Plain)
        {
            error(tokens[modifiers.methodToken].range, std::format("{} is only for methods", describe(kind(modifiers.methodToken))),
                std::format("remove {}", describe(kind(modifiers.methodToken))));
            panicking = false;
        }
        if (modifiers.access == Access::Protected && !isInClass)
        {
            error(tokens[modifiers.accessToken].range, "'protected' is only for members of a class",
                "remove it, or use 'internal' or 'public'");
            panicking = false;
        }
    }

    /// A declaration in a file, or in an `extern` block when `topLevel` is false.
    Node* parseItem(bool topLevel)
    {
        if (explainForeign(false))
        {
            return errorNode();
        }
        const uint32_t first = position;
        const Modifiers modifiers = parsePlainModifiers(false);
        if (position != first && explainForeign(false))
        {
            return errorNode();
        }
        const bool plain = position == first;
        const TokenKind start = current();

        const bool isExternBlock = start == TokenKind::Extern && peek() == TokenKind::String && peek(2) == TokenKind::LeftBrace;
        if (start == TokenKind::Import || start == TokenKind::Test || start == TokenKind::Comptime || isExternBlock)
        {
            if (accessBlock != None && (start == TokenKind::Test || start == TokenKind::Comptime))
            {
                errorHere(std::format("{} is not allowed inside a {} block", describe(start), describe(kind(accessBlock))),
                    "move it out of the block");
            }
            else if (!topLevel)
            {
                errorHere(std::format("{} is not allowed inside an 'extern' block", describe(start)), "move it out of the block");
            }
            else if (!modifiers.attributes.empty() || (!plain && start != TokenKind::Import))
            {
                const bool isAccess = isExternBlock && kind(first) == TokenKind::Public;
                error(tokens[first].range, std::format("{} cannot be used before {}", describe(kind(first)), describe(start)),
                    isAccess ? "write 'public { ... }' inside the block, around what is public" : std::format("remove {}", describe(kind(first))));
            }
        }
        switch (start)
        {
        case TokenKind::Import: return parseImport(modifiers, false, first);
        case TokenKind::Test:
        {
            advance();
            auto* node = make<TestDecl>();
            node->name = position;
            expect(TokenKind::String, "a test has a name, as in 'test \"adds numbers\"'");
            node->body = parseBlock();
            return finish(node, first);
        }
        case TokenKind::Comptime:
        {
            advance();
            auto* node = make<ComptimeDecl>();
            node->body = parseBlock();
            return finish(node, first);
        }
        case TokenKind::Struct:
        case TokenKind::Ref:
        case TokenKind::Class:
        case TokenKind::Abstract:
        case TokenKind::Union: return parseStruct(modifiers, first);
        case TokenKind::Enum: return parseEnum(modifiers, first);
        case TokenKind::Name:
            if (atStructWord())
            {
                return parseStruct(modifiers, first);
            }
            break;
        case TokenKind::Interface: return parseInterface(modifiers, first);
        case TokenKind::Type: return parseAlias(modifiers, first);
        case TokenKind::Val:
        case TokenKind::Var: return parseGlobal(modifiers, first, !topLevel);
        case TokenKind::Extern:
            if (isExternBlock)
            {
                return parseExternBlock();
            }
            if (peek() == TokenKind::Struct)
            {
                return parseStruct(modifiers, first);
            }
            advance();
            {
                const uint32_t language = position;
                expect(TokenKind::String, "name the language, as in 'extern \"C\"'");
                return parseFunction(modifiers, first, language, FunctionPlace::Module);
            }
        case TokenKind::Unsafe:
            if (peek() == TokenKind::Import)
            {
                advance();
                return parseImport(modifiers, true, first);
            }
            return parseFunction(modifiers, first, 0, FunctionPlace::Module);
        case TokenKind::Semicolon: errorHere("there is no declaration before this ';'", "remove the ';'"); return errorNode();
        case TokenKind::RightBrace:
            errorHere("this '}' closes nothing", "remove it, or add the '{' that is missing before it");
            return errorNode();
        default: break;
        }
        const uint32_t end = scanType(position);
        if (end != None && isKeyword(kind(end)) && (kind(end + 1) == TokenKind::LeftParen || kind(end + 1) == TokenKind::Assign))
        {
            position = end;
            parseName(kind(end + 1) == TokenKind::Assign ? "the name of a variable" : "the name of a function");
            return errorNode();
        }
        if (end == None || kind(end) != TokenKind::Name)
        {
            errorExpected("a declaration",
                "start with a type, 'val', 'var', 'struct', 'class', 'enum', 'interface' or 'import'. Statements belong inside a function");
            return errorNode();
        }
        if (kind(end + 1) == TokenKind::LeftParen || kind(end + 1) == TokenKind::Less)
        {
            return parseFunction(modifiers, first, 0, FunctionPlace::Module);
        }
        return parseGlobal(modifiers, first, !topLevel);
    }

    Node* parseImport(const Modifiers& modifiers, bool isUnsafe, uint32_t first)
    {
        advance();
        const bool isCpp = at(TokenKind::Name) && text(position) == "cpp";
        if (at(TokenKind::Name) && (isCpp || text(position) == "c") && peek() == TokenKind::String)
        {
            advance();
            auto* node = make<HeaderImportDecl>();
            node->modifiers = modifiers;
            node->isCpp = isCpp;
            node->isUnsafe = isUnsafe;
            node->header = position;
            advance();
            expect(TokenKind::As, "give the header a name, as in 'import c \"stdio.h\" as stdio;'");
            node->alias = parseName("a name");
            if (at(TokenKind::Name) && text(position) == "throws")
            {
                if (!isCpp)
                {
                    errorHere("'throws' is only for headers of C++", "remove 'throws', or write 'import cpp' if this is a header of C++");
                }
                advance();
                node->throws = true;
            }
            return withSemicolon(node, first);
        }
        if (isUnsafe)
        {
            error(tokens[position - 2].range, "only the import of a C or C++ header can be 'unsafe'", "remove 'unsafe'");
            panicking = false;
        }
        auto* node = make<ImportDecl>();
        node->modifiers = modifiers;
        std::vector<Name> path{parseName("a module name")};
        while (accept(TokenKind::Dot))
        {
            path.push_back(parseName("a module name"));
        }
        node->path = arena.copy(path);
        if (accept(TokenKind::As))
        {
            node->alias = parseName("a name");
        }
        else if (accept(TokenKind::LeftBrace))
        {
            std::vector<Name> names;
            do
            {
                names.push_back(parseName("the name of a declaration of the module"));
            } while (accept(TokenKind::Comma) && !at(TokenKind::RightBrace));
            expect(TokenKind::RightBrace, "separate the names with ',', and close the '{' with '}'");
            node->names = arena.copy(names);
        }
        return withSemicolon(node, first);
    }

    Node* parseExternBlock()
    {
        const uint32_t first = position;
        advance();
        auto* node = make<ExternBlock>();
        node->language = position;
        advance();
        node->members = parseBraced([this] { return parseItem(false); }, AccessBlocks::GoOn);
        return finish(node, first);
    }

    /// What `public { ... }` means between the braces of something.
    enum class AccessBlocks
    {
        Allowed,
        GoOn, ///< Allowed, and the block around the braces counts for what is in them too.
        Refused,
    };

    bool atAccessBlock() const
    {
        const bool isAccess = at(TokenKind::Public) || at(TokenKind::Internal) || at(TokenKind::Protected) || at(TokenKind::Private);
        return isAccess && peek() == TokenKind::LeftBrace;
    }

    /// Adds the next declaration, or those of a block such as `public { ... }`.
    template <typename ParseOne>
    void parseInto(std::vector<Node*>& members, ParseOne parseOne, AccessBlocks blocks = AccessBlocks::Allowed)
    {
        if (!atAccessBlock())
        {
            members.push_back(parseOne());
            return;
        }
        const DepthGuard guard(depth);
        if (tooDeep())
        {
            return;
        }
        const TokenKind word = current();
        bool isKept = false;
        if (blocks == AccessBlocks::Refused)
        {
            errorHere(std::format("{} is not used on methods of an interface", describe(word)), "remove the block around them")
                .note("whoever can use the interface can call all of its methods");
        }
        else if (word == TokenKind::Private)
        {
            errorHere("there is no 'private'", "remove the block around these declarations")
                .note("a declaration without 'public' or 'internal' can already be used only in its own file")
                .explain("private-name");
        }
        else if (word == TokenKind::Protected)
        {
            errorHere("only 'public' and 'internal' can have a block", "write 'protected' before each member");
        }
        else if (accessBlock != None)
        {
            errorInAccessBlock();
        }
        else
        {
            isKept = true;
        }
        panicking = false;
        const uint32_t first = position;
        const uint32_t around = std::exchange(accessBlock, isKept ? first : accessBlock);
        const size_t index = accessBlocks.size();
        accessBlocks.push_back({.firstToken = first});
        advance();
        parseUntilBrace(members, parseOne, blocks);
        accessBlocks[index].endToken = position;
        accessBlock = around;
    }

    /// The rest of a block, from its '{' on.
    template <typename ParseOne>
    void parseUntilBrace(std::vector<Node*>& members, ParseOne parseOne, AccessBlocks blocks)
    {
        const uint32_t open = position;
        advance();
        while (!at(TokenKind::RightBrace) && !at(TokenKind::EndOfFile))
        {
            const uint32_t start = position;
            parseInto(members, parseOne, blocks);
            recover(start);
        }
        if (accept(TokenKind::RightBrace))
        {
            panicking = false;
        }
        else
        {
            error(tokens[open].range, "this '{' is never closed", "add the missing '}'");
        }
    }

    /// Declarations between braces, recovering after each one.
    template <typename ParseOne>
    List<Node*> parseBraced(ParseOne parseOne, AccessBlocks blocks = AccessBlocks::Allowed)
    {
        if (!at(TokenKind::LeftBrace))
        {
            expect(TokenKind::LeftBrace);
            return {};
        }
        std::vector<Node*> members;
        const uint32_t around = std::exchange(accessBlock, blocks == AccessBlocks::GoOn ? accessBlock : None);
        parseUntilBrace(members, parseOne, blocks);
        accessBlock = around;
        return arena.copy(members);
    }

    List<GenericParameter> parseGenericParameters()
    {
        std::vector<GenericParameter> parameters;
        if (!accept(TokenKind::Less))
        {
            return {};
        }
        do
        {
            GenericParameter parameter;
            const TokenKind next = peek();
            if (at(TokenKind::Name) &&
                (next == TokenKind::Colon || next == TokenKind::Comma || next == TokenKind::Greater || next == TokenKind::Assign))
            {
                parameter.name = takeName();
                if (accept(TokenKind::Colon))
                {
                    std::vector<Node*> bounds;
                    do
                    {
                        bounds.push_back(parseNamedType());
                    } while (accept(TokenKind::Plus));
                    parameter.bounds = arena.copy(bounds);
                }
            }
            else
            {
                parameter.type = parseType();
                parameter.name = parseName("a parameter name");
            }
            if (accept(TokenKind::Assign))
            {
                parameter.defaultValue = parseGenericArgument();
            }
            else if (!parameters.empty() && parameters.back().defaultValue != nullptr && parameter.name && !panicking)
            {
                error(tokens[parameter.name.token].range, std::format("'{}' needs a default, because the one before it has one", parameter.name.text),
                    "add one, or move it to the front")
                    .explain("generic-arguments");
                panicking = false;
            }
            parameters.push_back(parameter);
        } while (accept(TokenKind::Comma));
        expect(TokenKind::Greater);
        return arena.copy(parameters);
    }

    List<Parameter> parseParameters()
    {
        std::vector<Parameter> parameters;
        expect(TokenKind::LeftParen);
        while (!at(TokenKind::RightParen))
        {
            if (at(TokenKind::Ellipsis))
            {
                if (parameters.empty())
                {
                    errorHere(
                        "'...' must follow at least one parameter", "add a parameter before it, as in 'printf(raw *uint8 format, ...)'");
                }
                advance();
                Parameter variadic;
                variadic.isVariadic = true;
                parameters.push_back(variadic);
                break;
            }
            parameters.push_back(parseParameter());
            if (!accept(TokenKind::Comma))
            {
                break;
            }
        }
        expect(TokenKind::RightParen);
        return arena.copy(parameters);
    }

    Parameter parseParameter()
    {
        Parameter parameter;
        std::vector<Name> attributes;
        while (at(TokenKind::Attribute))
        {
            if (adjacent(position) && peek() == TokenKind::LeftParen)
            {
                errorHere("an attribute of a parameter takes no arguments",
                    "remove the arguments, or put a space before '(' if it begins a type");
            }
            attributes.push_back(takeName());
        }
        parameter.attributes = arena.copy(attributes);
        if (at(TokenKind::This))
        {
            parameter.thisToken = position;
            advance();
        }
        parameter.mode = parseMode();
        if (at(TokenKind::Name) && text(position) == "const" && peek() == TokenKind::Name && peek(2) != TokenKind::Comma &&
            peek(2) != TokenKind::RightParen)
        {
            errorHere("a parameter is written without 'const'", "remove it")
                .note("a function can only read a parameter without 'var' or 'own'")
                .explain("mutable-argument");
            panicking = false;
            advance();
        }
        const uint32_t type = position;
        parameter.type = parseType();
        explainBadParameter(type, parameter.mode);
        parameter.name = parseName("a parameter name");
        if (accept(TokenKind::Assign))
        {
            parameter.defaultValue = parseExpr();
        }
        return parameter;
    }

    /// Signs behind a type, where other languages have them.
    void explainBadParameter(uint32_t type, PassMode mode)
    {
        if (panicking || position == type)
        {
            return;
        }
        const std::string_view written = file.text({tokens[type].range.begin, tokens[position - 1].range.end});
        if (at(TokenKind::Amp) && peek() == TokenKind::Name)
        {
            errorHere("a parameter is written without '&'",
                std::format("write 'var {0} {1}' if the function changes it, or '{0} {1}' if it only reads", written, text(position + 1)))
                .note("nothing is copied in either case")
                .explain("mutable-argument");
            panicking = false;
            advance();
        }
        else if (at(TokenKind::Star) && peek() == TokenKind::Name)
        {
            errorHere("the '*' of a pointer type comes before the type",
                std::format("write '*{}{} {}'", mode == PassMode::Change ? "var " : "", written, text(position + 1)))
                .explain("type-syntax");
            panicking = false;
            advance();
        }
        else if (at(TokenKind::LeftBracket) && closingOf(position) != None && kind(closingOf(position) + 1) == TokenKind::Name)
        {
            const uint32_t close = closingOf(position);
            errorHere("the brackets of an array type come before the type of the elements",
                std::format(
                    "write '{}{} {}'", file.text({tokens[position].range.begin, tokens[close].range.end}), written, text(close + 1)))
                .explain("type-syntax");
            panicking = false;
            position = close + 1;
        }
    }

    enum class FunctionPlace
    {
        Module,
        Type,
        Interface,
    };

    /// A function or a method, a computed value, or an operator.
    Node* parseFunction(const Modifiers& modifiers, uint32_t first, uint32_t externToken, FunctionPlace place)
    {
        auto* node = make<FunctionDecl>();
        node->modifiers = modifiers;
        node->externToken = externToken;
        node->isUnsafe = accept(TokenKind::Unsafe);
        node->result = parseType();
        if (at(TokenKind::Operator))
        {
            advance();
            node->function = FunctionKind::Operator;
            node->name = parseOperatorName();
        }
        else
        {
            node->name = parseName("a function name");
            if (place != FunctionPlace::Module && (at(TokenKind::Arrow) || (place == FunctionPlace::Interface && at(TokenKind::Semicolon))))
            {
                return parseComputed(node, first);
            }
            node->generics = parseGenericParameters();
        }
        node->parameters = parseParameters();
        parseAfterParameters(*node, place);
        if (at(TokenKind::Arrow))
        {
            if (modifiers.method == MethodKind::Abstract)
            {
                errorHere("an 'abstract' method cannot have a body", "replace the body with ';', or write 'virtual' instead of 'abstract'")
                    .explain("abstract-class");
                panicking = false;
            }
            advance();
            if (at(TokenKind::LeftBrace))
            {
                error(tokens[position - 1].range, "a body in braces has no '=>' in front of it", "remove '=>'").explain("function-syntax");
                panicking = false;
                node->body = parseBlock();
                if (at(TokenKind::Semicolon))
                {
                    advance();
                }
                return finish(node, first);
            }
            if (startsJump())
            {
                errorExpected("an expression after '=>'", at(TokenKind::Return) ? "remove 'return'" : "put the body in braces")
                    .explain("function-syntax");
                panicking = false;
                advance();
            }
            node->body = parseExprOrAssignment();
            return withSemicolon(node, first);
        }
        const bool needsBody = place == FunctionPlace::Type && modifiers.method != MethodKind::Abstract;
        if (!panicking && at(TokenKind::Semicolon))
        {
            if (needsBody)
            {
                errorHere("this method has no body", "add one in braces")
                    .note("only 'abstract' methods and those of an interface have none")
                    .explain("missing-body");
                panicking = false;
            }
            advance();
            return finish(node, first);
        }
        if (!needsBody && place == FunctionPlace::Type && at(TokenKind::LeftBrace))
        {
            errorHere("an 'abstract' method cannot have a body", "replace the body with ';', or write 'virtual' instead of 'abstract'")
                .explain("abstract-class");
            panicking = false;
        }
        node->body = parseBlock();
        return finish(node, first);
    }

    /// `var` or `own` for `this`, and `from` with what the result points into.
    void parseAfterParameters(FunctionDecl& node, FunctionPlace place)
    {
        if (at(TokenKind::Var) || at(TokenKind::Own))
        {
            if (place == FunctionPlace::Module || node.modifiers.method == MethodKind::Static)
            {
                errorHere(std::format("{} after the parameters is only for methods", describe(current())), "remove it")
                    .note("it says what the method does with 'this'");
                panicking = false;
            }
            node.receiver = at(TokenKind::Var) ? PassMode::Change : PassMode::Take;
            advance();
        }
        if (at(TokenKind::Name) && text(position) == "const")
        {
            errorHere("a method is written without 'const'", "remove it")
                .note("a method can change its object only if 'var' follows its parameters")
                .explain("immutable");
            panicking = false;
            advance();
        }
        if (atOldMember())
        {
            errorHere("the type of the result is written before the name", "write it as in 'int32 count()'").explain("function-syntax");
        }
        if (at(TokenKind::Name) && text(position) == "from")
        {
            advance();
            std::vector<Name> sources;
            do
            {
                sources.push_back(at(TokenKind::This) ? takeName() : parseName("the name of a parameter"));
            } while (accept(TokenKind::Comma));
            node.sources = arena.copy(sources);
        }
    }

    Node* parseComputed(FunctionDecl* node, uint32_t first)
    {
        node->function = FunctionKind::Computed;
        if (accept(TokenKind::Arrow))
        {
            if (at(TokenKind::LeftBrace))
            {
                node->body = parseBlock();
                return finish(node, first);
            }
            node->body = parseExpr();
        }
        return withSemicolon(node, first);
    }

    Name parseOperatorName()
    {
        const uint32_t start = position;
        uint32_t count = 1;
        switch (current())
        {
        case TokenKind::LeftBracket: count = isSlice(position) ? 2 : 0; break;
        case TokenKind::Greater: count = adjacent(position) && peek() == TokenKind::Greater ? 2 : 0; break;
        case TokenKind::EqualEqual:
        case TokenKind::Compare:
        case TokenKind::ShiftLeft:
        case TokenKind::Plus:
        case TokenKind::Minus:
        case TokenKind::Star:
        case TokenKind::Slash:
        case TokenKind::Percent:
        case TokenKind::Amp:
        case TokenKind::Pipe:
        case TokenKind::Caret:
        case TokenKind::Tilde: break;
        default: count = 0;
        }
        if (count == 0)
        {
            const bool isEquality = at(TokenKind::NotEqual);
            const bool isOrder = at(TokenKind::Less) || at(TokenKind::LessEqual) || at(TokenKind::Greater) || at(TokenKind::GreaterEqual);
            errorHere(std::format("a type cannot define the operator {}", describe(current())),
                isEquality    ? "define 'operator==', and '!=' is its opposite"
                    : isOrder ? "define 'operator<=>', which gives all comparisons"
                              : "");
            return {};
        }
        position += count;
        return {file.text({tokens[start].range.begin, tokens[position - 1].range.end}), start};
    }

    List<Node*> parseBases()
    {
        std::vector<Node*> bases;
        if (accept(TokenKind::Colon))
        {
            do
            {
                const bool isVouched = accept(TokenKind::Unsafe);
                if (at(TokenKind::Public) || at(TokenKind::Protected))
                {
                    errorHere(std::format("a base class is written without {}", describe(current())), "remove it");
                    panicking = false;
                    advance();
                }
                Node* base = parseNamedType();
                static_cast<NamedType*>(base)->isVouched = isVouched;
                bases.push_back(base);
            } while (accept(TokenKind::Comma));
        }
        return arena.copy(bases);
    }

    /// Whether `packed struct` or `open class` starts here. The first words are names elsewhere.
    bool atStructWord() const
    {
        return at(TokenKind::Name) &&
            ((text(position) == "packed" && peek() == TokenKind::Struct) || (text(position) == "open" && peek() == TokenKind::Class));
    }

    Node* parseStruct(const Modifiers& modifiers, uint32_t first)
    {
        auto* node = make<StructDecl>();
        node->modifiers = modifiers;
        node->structure = at(TokenKind::Ref) ? StructKind::Ref
            : at(TokenKind::Extern)          ? StructKind::Extern
            : at(TokenKind::Union)           ? StructKind::Union
            : at(TokenKind::Class)           ? StructKind::Class
            : at(TokenKind::Abstract)        ? StructKind::AbstractClass
            : !at(TokenKind::Name)           ? StructKind::Plain
            : text(position) == "open"       ? StructKind::OpenClass
                                             : StructKind::Packed;
        if (node->structure != StructKind::Plain && node->structure != StructKind::Class && node->structure != StructKind::Union)
        {
            advance();
        }
        if (node->structure == StructKind::Union)
        {
            advance();
        }
        else
        {
            expect(node->isClass() ? TokenKind::Class : TokenKind::Struct);
        }
        node->name = parseName("a type name");
        node->generics = parseGenericParameters();
        if (node->structure != StructKind::Union)
        {
            node->bases = parseBases();
        }
        node->members = parseMembers(node);
        return finish(node, first);
    }

    Node* parseEnum(const Modifiers& modifiers, uint32_t first)
    {
        advance();
        auto* node = make<EnumDecl>();
        node->modifiers = modifiers;
        node->name = parseName("a type name");
        node->generics = parseGenericParameters();
        node->bases = parseBases();
        node->members = parseEnumMembers();
        return finish(node, first);
    }

    /// `owner` is null for a struct without a name.
    List<Node*> parseMembers(const StructDecl* owner)
    {
        const DepthGuard guard(depth);
        if (tooDeep())
        {
            return {};
        }
        return parseBraced([this, owner] { return parseMember(owner); });
    }

    /// The end of the type that starts here if the name of a function, or a computed value, follows.
    bool atFunction() const
    {
        const uint32_t end = scanType(position);
        if (at(TokenKind::Unsafe) || (end != None && kind(end) == TokenKind::Operator))
        {
            return true;
        }
        const TokenKind after = end != None && kind(end) == TokenKind::Name ? kind(end + 1) : TokenKind::EndOfFile;
        return after == TokenKind::LeftParen || after == TokenKind::Less || after == TokenKind::Arrow;
    }

    /// Whether a constructor starts here, with or without an error type.
    bool atConstructor() const
    {
        uint32_t index = position;
        if (kind(index) == TokenKind::Unsafe)
        {
            ++index;
        }
        if (kind(index) == TokenKind::Name)
        {
            index = scanNamed(index);
            return kind(index) == TokenKind::Bang && kind(index + 1) == TokenKind::This;
        }
        return kind(kind(index) == TokenKind::Bang ? index + 1 : index) == TokenKind::This;
    }

    Node* parseMember(const StructDecl* owner)
    {
        const uint32_t first = position;
        const Modifiers modifiers = parseModifiers();
        if (explainForeign(false))
        {
            return errorNode();
        }
        const bool isClass = owner != nullptr && owner->isClass();
        const bool isUnion = owner != nullptr && owner->structure == StructKind::Union;
        if (at(TokenKind::Tilde) || atConstructor() || atFunction())
        {
            if (isUnion)
            {
                errorHere("a union can contain only fields", "move the function out of the union").explain("union");
                panicking = false;
            }
            if (!isClass && (modifiers.access == Access::Protected || modifiers.method > MethodKind::Static))
            {
                const uint32_t token = modifiers.method > MethodKind::Static ? modifiers.methodToken : modifiers.accessToken;
                error(tokens[token].range, std::format("{} is only for classes", describe(kind(token))),
                    std::format("remove {}, or make this a 'class'", describe(kind(token))));
                panicking = false;
            }
            return at(TokenKind::Tilde) ? parseDestructor(modifiers, first)
                : atConstructor()       ? parseConstructor(modifiers, isClass, first)
                                        : parseFunction(modifiers, first, 0, FunctionPlace::Type);
        }
        checkPlain(modifiers, isClass);
        if (at(TokenKind::Struct) || at(TokenKind::Class) || at(TokenKind::Ref) || at(TokenKind::Abstract) || at(TokenKind::Union) ||
            at(TokenKind::Extern) || atStructWord())
        {
            return parseStruct(modifiers, first);
        }
        if (at(TokenKind::Enum))
        {
            return parseEnum(modifiers, first);
        }
        if (at(TokenKind::Type))
        {
            return parseAlias(modifiers, first);
        }
        if (at(TokenKind::Var) || at(TokenKind::Val))
        {
            errorHere(std::format("a field is declared without {}", describe(current())), "remove it")
                .note("a field can change whenever the variable that holds the struct can")
                .explain("immutable");
        }
        auto* node = make<FieldDecl>();
        node->modifiers = modifiers;
        node->type = parseType();
        node->name = parseName("a field name");
        if (at(TokenKind::Comma))
        {
            errorExpected("';'", "declare each field in a statement of its own");
        }
        if (accept(TokenKind::Assign))
        {
            node->defaultValue = parseExpr();
        }
        return withSemicolon(node, first);
    }

    Node* parseConstructor(const Modifiers& modifiers, bool isClass, uint32_t first)
    {
        auto* node = make<FunctionDecl>();
        node->function = FunctionKind::Constructor;
        node->modifiers = modifiers;
        if (modifiers.method != MethodKind::Plain)
        {
            error(tokens[modifiers.methodToken].range, std::format("a constructor cannot be {}", describe(kind(modifiers.methodToken))),
                std::format("remove {}", describe(kind(modifiers.methodToken))));
            panicking = false;
        }
        node->isUnsafe = accept(TokenKind::Unsafe);
        if (at(TokenKind::Name))
        {
            node->result = parseNamedType();
        }
        node->isFallible = accept(TokenKind::Bang);
        node->name = takeName();
        node->parameters = parseParameters();
        if (accept(TokenKind::Colon))
        {
            const uint32_t begin = position;
            if (accept(TokenKind::This))
            {
                node->delegation.target = finish(make<ThisExpr>(), begin);
            }
            else
            {
                if (!isClass)
                {
                    errorExpected("'this(...)'", "write 'this(...)' to call another constructor").note("a struct has no base class");
                }
                else if (!at(TokenKind::Base))
                {
                    errorExpected("'base(...)' or 'this(...)'");
                }
                accept(TokenKind::Base);
                node->delegation.target = finish(make<BaseExpr>(), begin);
            }
            node->delegation.arguments = parseArguments();
        }
        node->body = parseBlock();
        return finish(node, first);
    }

    Node* parseDestructor(const Modifiers& modifiers, uint32_t first)
    {
        if (modifiers.accessToken != 0 || modifiers.methodToken != 0)
        {
            error(tokens[first].range, "a destructor takes no modifiers", "remove everything before '~this()'")
                .note("it runs by itself when the object ends, and for each class of the object")
                .explain("destructor");
            panicking = false;
        }
        advance();
        auto* node = make<FunctionDecl>();
        node->function = FunctionKind::Destructor;
        node->modifiers = modifiers;
        node->modifiers.access = Access::File; // Also in a block, since nobody calls it.
        node->modifiers.isFromBlock = false;
        node->name = at(TokenKind::This) ? takeName() : Name{};
        if (!node->name)
        {
            errorExpected("'this'", "write it as '~this() { ... }'").explain("destructor");
        }
        node->receiver = PassMode::Change;
        node->parameters = parseParameters();
        if (!node->parameters.empty())
        {
            error(tokens[position - 1].range, "a destructor cannot have parameters", "write '~this()'")
                .note("it runs by itself, so nobody could pass them")
                .explain("destructor");
            panicking = false;
        }
        node->body = parseBlock();
        return finish(node, first);
    }

    List<Node*> parseEnumMembers()
    {
        bool hasValues = false;
        bool inMethods = false;
        bool needsComma = false;
        return parseBraced(
            [&, this]() -> Node*
            {
                const uint32_t first = position;
                const bool hasModifiers =
                    at(TokenKind::Attribute) || at(TokenKind::Public) || at(TokenKind::Internal) || at(TokenKind::Static);
                if (hasModifiers || atFunction())
                {
                    if (needsComma || (!inMethods && !hasValues))
                    {
                        errorHere(
                            needsComma ? "expected ',' before the first method" : "the values of an enum must come before its methods",
                            needsComma ? "write ',' after the last value" : "move this method below the values");
                    }
                    inMethods = true;
                    needsComma = false;
                    return parseMemberFunction();
                }
                if (accessBlock != None)
                {
                    errorHere(std::format("the values of an enum cannot be in a {} block", describe(kind(accessBlock))),
                        "move this value out of the block")
                        .note("whoever can use the enum can use all of its values");
                }
                else if (inMethods)
                {
                    errorHere("the values of an enum must come before its methods", "move this value up");
                }
                else if (needsComma)
                {
                    errorExpected("',' or '}'", "separate the values of an enum with ','");
                    if (accept(TokenKind::Semicolon))
                    {
                        panicking = false;
                    }
                }
                hasValues = true;
                auto* node = make<VariantDecl>();
                node->name = parseName("the name of an enum value");
                if (at(TokenKind::LeftParen))
                {
                    node->payload = parseParameters();
                    if (node->payload.empty())
                    {
                        error(tokens[position - 1].range, "these parentheses are empty", "remove them");
                    }
                }
                if (accept(TokenKind::Assign))
                {
                    node->value = parseExpr();
                }
                finish(node, first);
                needsComma = !accept(TokenKind::Comma);
                return node;
            });
    }

    Node* parseMemberFunction()
    {
        const uint32_t first = position;
        const Modifiers modifiers = parseModifiers();
        if (modifiers.access == Access::Protected || modifiers.method > MethodKind::Static)
        {
            const uint32_t token = modifiers.method > MethodKind::Static ? modifiers.methodToken : modifiers.accessToken;
            error(tokens[token].range, std::format("{} is only for classes", describe(kind(token))),
                std::format("remove {}", describe(kind(token))));
            panicking = false;
        }
        return parseFunction(modifiers, first, 0, FunctionPlace::Type);
    }

    Node* parseInterface(const Modifiers& modifiers, uint32_t first)
    {
        advance();
        auto* node = make<InterfaceDecl>();
        node->modifiers = modifiers;
        node->name = parseName("a type name");
        node->generics = parseGenericParameters();
        node->bases = parseBases();
        node->members = parseBraced(
            [this]
            {
                const uint32_t start = position;
                const Modifiers own = parseModifiers();
                if (own.accessToken != 0 || own.methodToken != 0)
                {
                    const uint32_t token = own.accessToken != 0 ? own.accessToken : own.methodToken;
                    error(tokens[token].range, std::format("{} is not used on methods of an interface", describe(kind(token))),
                        std::format("remove {}", describe(kind(token))))
                        .note("whoever can use the interface can call all of its methods");
                    panicking = false;
                }
                return parseFunction(own, start, 0, FunctionPlace::Interface);
            },
            AccessBlocks::Refused);
        return finish(node, first);
    }

    Node* parseAlias(const Modifiers& modifiers, uint32_t first)
    {
        advance();
        auto* node = make<AliasDecl>();
        node->modifiers = modifiers;
        node->name = parseName("a type name");
        node->generics = parseGenericParameters();
        expect(TokenKind::Assign);
        node->isComputed = accept(TokenKind::Comptime);
        node->target = node->isComputed ? parsePostfix() : parseType();
        return withSemicolon(node, first);
    }

    Node* parseGlobal(const Modifiers& modifiers, uint32_t first, bool isExtern)
    {
        auto* node = make<GlobalDecl>();
        node->modifiers = modifiers;
        const bool isVal = accept(TokenKind::Val);
        node->isMutable = !isVal && accept(TokenKind::Var);
        const bool inferred =
            isVal || (node->isMutable && at(TokenKind::Name) && (peek() == TokenKind::Assign || peek() == TokenKind::Semicolon));
        if (!inferred)
        {
            node->type = parseType();
        }
        node->name = parseName("a name");
        if (at(TokenKind::LeftParen))
        {
            errorHere("a function cannot be 'var' or 'val'", "remove the word. Write only the type of the result");
        }
        // Without a value, C has the variable.
        if (!isExtern || inferred || !at(TokenKind::Semicolon))
        {
            parseInitializer(node->name, node->value, isVal);
        }
        return withSemicolon(node, first);
    }
};

} // namespace

void parse(const SourceFile& file, Diagnostics& diagnostics, SyntaxTree& tree, ParseMode mode)
{
    tree.file = &file;
    tree.source = lex(file, diagnostics);
    Parser parser(file, diagnostics, tree);
    tree.items = mode == ParseMode::File ? parser.parseFile() : parser.parseStatements();
}

Node* parseInText(const SourceFile& file, Diagnostics& diagnostics, SyntaxTree& tree, uint32_t first)
{
    return Parser(file, diagnostics, tree, first).parseInText();
}

} // namespace tempra
