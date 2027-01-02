#include "server/Answers.h"
#include "server/Methods.h"
#include "syntax/Declarations.h"

#include <llvm/ADT/StringExtras.h>

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>

namespace tempra
{

namespace json = llvm::json;

/// Finds the braces after a place, and what to write in front of the last one.
static void addMissing(const Module& module, uint32_t place, const std::vector<std::string>& lines,
    const std::function<void(uint32_t, const std::string&)>& add)
{
    const std::vector<Token>& tokens = module.tree.source.tokens;
    const std::string_view text = module.file->text();
    size_t i = static_cast<size_t>(
        std::ranges::lower_bound(tokens, place, {}, [](const Token& token) { return token.range.begin; }) - tokens.begin());
    int round = 0;
    for (; i < tokens.size() && (tokens[i].kind != TokenKind::LeftBrace || round > 0); ++i)
    {
        round += tokens[i].kind == TokenKind::LeftParen ? 1 : tokens[i].kind == TokenKind::RightParen ? -1 : 0;
    }
    const size_t first = i;
    for (int depth = 0; i < tokens.size(); ++i)
    {
        depth += tokens[i].kind == TokenKind::LeftBrace ? 1 : tokens[i].kind == TokenKind::RightBrace ? -1 : 0;
        if (depth == 0)
        {
            break;
        }
    }
    if (i >= tokens.size())
    {
        return;
    }
    const uint32_t end = tokens[i].range.begin;
    const uint32_t before = tokens[i - 1].range.end;
    const bool isEmpty = i == first + 1;
    const bool needsComma = !isEmpty && tokens[i - 1].kind != TokenKind::Comma && lines.front().ends_with(',');
    const size_t lineStart = text.rfind('\n', end) + 1;
    const std::string_view indentation = text.substr(lineStart, end - lineStart);
    if (indentation.find_first_not_of(" \t") != std::string_view::npos)
    { // All in one line.
        std::string written = needsComma ? "," : "";
        for (const std::string& line : lines)
        {
            written += " " + line;
        }
        if (written.ends_with(','))
        {
            written.pop_back();
        }
        add(before, written + (before == end ? " " : ""));
        return;
    }
    std::string written = needsComma ? "," : "";
    for (const std::string& line : lines)
    {
        written += std::format("\n{}    {}", indentation, line);
    }
    add(needsComma ? before : static_cast<uint32_t>(text.find('\n', before)), written); // Behind a comment in the last line.
}

namespace
{

struct TextEdit
{
    const Module* module = nullptr;
    SourceRange range;
    std::string text;
};

/// Something that may help against a problem.
struct Fix
{
    std::string title;
    std::vector<TextEdit> edits;
    /// Whether it changes a declaration, so that other files can break.
    bool isWide = false;
    /// Whether it is right whatever else is wrong, and needs no test.
    bool isSure = false;
    /// Whether it is likely enough to be offered if nothing else helps, even if it shows another
    /// problem: the right name of a method can reveal that its object cannot change.
    bool isLikely = false;
};

/// How many letters have to change to get from one name to the other. Two that are swapped count once.
size_t distanceBetween(std::string_view a, std::string_view b)
{
    std::vector<std::vector<size_t>> cost(a.size() + 1, std::vector<size_t>(b.size() + 1));
    for (size_t i = 0; i <= a.size(); ++i)
    {
        for (size_t k = 0; k <= b.size(); ++k)
        {
            if (i == 0 || k == 0)
            {
                cost[i][k] = i + k;
                continue;
            }
            const bool isSame = llvm::toLower(a[i - 1]) == llvm::toLower(b[k - 1]);
            cost[i][k] = std::min({cost[i - 1][k] + 1, cost[i][k - 1] + 1, cost[i - 1][k - 1] + (isSame ? 0 : 1)});
            if (i > 1 && k > 1 && a[i - 1] == b[k - 2] && a[i - 2] == b[k - 1])
            {
                cost[i][k] = std::min(cost[i][k], cost[i - 2][k - 2] + 1);
            }
        }
    }
    return cost[a.size()][b.size()];
}

/// The text between a word and the next quotation mark.
std::string between(std::string_view text, std::string_view before)
{
    const size_t start = text.find(before);
    if (start == std::string_view::npos)
    {
        return {};
    }
    text.remove_prefix(start + before.size());
    return std::string(text.substr(0, text.find('\'')));
}

/// The same for messages that only count something else.
std::string withoutNumbers(std::string text)
{
    std::erase_if(text, [](char c) { return llvm::isDigit(c); });
    return text;
}

std::string changed(std::string_view text, std::vector<TextEdit> edits)
{
    std::ranges::stable_sort(edits, {}, [](const TextEdit& edit) { return edit.range.begin; });
    std::string result;
    uint32_t position = 0;
    for (const TextEdit& edit : edits)
    {
        if (edit.range.begin < position || edit.range.end > text.size())
        {
            return {}; // They are in each other's way.
        }
        result += text.substr(position, edit.range.begin - position);
        result += edit.text;
        position = edit.range.end;
    }
    result += text.substr(position);
    return result;
}

/// Finds what may help against one problem.
class FixFinder
{
public:
    FixFinder(Workspace& workspace, const View& view, const Module& module, const std::string& path, const Diagnostic& problem)
        : workspace(workspace), view(view), module(module), path(path), problem(problem), tokens(module.tree.source.tokens),
          text(module.file->text())
    {
        first = tokenAt(problem.range.begin);
    }

    std::vector<Fix> find();

private:
    Workspace& workspace;
    const View& view;
    const Module& module;
    const std::string& path;
    const Diagnostic& problem;
    const std::vector<Token>& tokens;
    std::string_view text;
    size_t first = 0; ///< The token where the problem begins.
    std::vector<Fix> fixes;

    size_t tokenAt(uint32_t offset) const
    {
        const auto found = std::ranges::upper_bound(tokens, offset, {}, [](const Token& token) { return token.range.end; });
        return std::min<size_t>(static_cast<size_t>(found - tokens.begin()), tokens.size() - 1);
    }

    std::string_view textAt(size_t token) const { return textOf(tokens[token].range); }

    std::string_view textOf(SourceRange range) const { return text.substr(range.begin, range.end - range.begin); }

    TokenKind kindAt(size_t token) const { return token < tokens.size() ? tokens[token].kind : TokenKind::EndOfFile; }

    TextEdit insertAt(uint32_t offset, std::string written) const { return {&module, {offset, offset}, std::move(written)}; }

    void add(std::string title, std::vector<TextEdit> edits, bool isWide = false)
    {
        fixes.push_back({.title = std::move(title), .edits = std::move(edits), .isWide = isWide});
    }

    void replace(std::string title, SourceRange range, std::string written)
    {
        add(std::move(title), {{&module, range, std::move(written)}});
    }

    void insert(std::string title, uint32_t offset, std::string written) { add(std::move(title), {insertAt(offset, std::move(written))}); }

    /// Leaves out a token, and the space that kept it apart from the next one.
    void remove(size_t token)
    {
        if (kindAt(token) == TokenKind::EndOfFile)
        {
            return;
        }
        SourceRange range = tokens[token].range;
        while (range.end < text.size() && text[range.end] == ' ')
        {
            ++range.end;
        }
        replace(std::format("Remove '{}'", textAt(token)), range, "");
    }

    /// The token that closes the bracket at `open`, or the last one.
    size_t closing(size_t open) const
    {
        int depth = 0;
        for (size_t i = open; i < tokens.size(); ++i)
        {
            const TokenKind kind = tokens[i].kind;
            depth += kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket || kind == TokenKind::LeftBrace ? 1 : 0;
            depth -= kind == TokenKind::RightParen || kind == TokenKind::RightBracket || kind == TokenKind::RightBrace ? 1 : 0;
            if (depth == 0)
            {
                return i;
            }
        }
        return tokens.size() - 1;
    }

    /// The first token of the statement or declaration around another one.
    size_t startOfStatement(size_t token) const
    {
        while (token > 0 && kindAt(token - 1) != TokenKind::Semicolon && kindAt(token - 1) != TokenKind::LeftBrace &&
            kindAt(token - 1) != TokenKind::RightBrace)
        {
            --token;
        }
        return token;
    }

    /// The semicolon that ends a statement, or 0.
    size_t endOfStatement(size_t token) const
    {
        for (; token < tokens.size(); ++token)
        {
            const TokenKind kind = tokens[token].kind;
            if (kind == TokenKind::Semicolon)
            {
                return token;
            }
            if (kind == TokenKind::RightParen || kind == TokenKind::RightBracket || kind == TokenKind::RightBrace)
            {
                return 0;
            }
            token = kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket || kind == TokenKind::LeftBrace ? closing(token) : token;
        }
        return 0;
    }

    /// The whole lines of something, if nothing else is in them.
    SourceRange linesOf(SourceRange range) const
    {
        const size_t start = range.begin == 0 ? 0 : text.rfind('\n', range.begin - 1) + 1;
        const size_t end = std::min(text.find('\n', range.end), text.size() - 1);
        if (text.substr(start, range.begin - start).find_first_not_of(" \t") == std::string_view::npos &&
            text.substr(range.end, end - range.end).find_first_not_of(" \t\r") == std::string_view::npos)
        {
            return {static_cast<uint32_t>(start), static_cast<uint32_t>(end + 1)};
        }
        while (range.end < text.size() && text[range.end] == ' ')
        {
            ++range.end;
        }
        return range;
    }

    std::string indentationAt(uint32_t offset) const
    {
        const size_t start = offset == 0 ? 0 : text.rfind('\n', offset - 1) + 1;
        return std::string(text.substr(start, std::min(text.find_first_not_of(" \t", start), text.size()) - start));
    }

    static const FunctionDecl* functionAround(const Module& where, uint32_t offset);
    /// The parameter whose name begins at a place, with its function.
    static std::pair<const FunctionDecl*, size_t> parameterAt(const Module& where, uint32_t offset);
    /// Where every call of a function has one of its arguments.
    std::vector<std::pair<const Module*, SourceRange>> argumentsFor(const Module& where, const FunctionDecl& function, size_t index) const;
    static uint32_t startOfParameter(const Module& where, const Parameter& parameter);
    /// Where the result of a function begins, behind words such as `public`.
    static uint32_t startOfResult(const Module& where, const FunctionDecl& function);
    /// What is declared with a name in the module that a message names.
    std::pair<const Module*, const Node*> declarationOf(std::string_view name) const;
    static std::string bodyFor(const std::string& indentation, std::string_view name, bool hasResult);
    std::vector<std::string> variablesNear(std::string_view name, uint32_t offset, uint32_t end) const;

    void addWords();
    void addVar();
    std::vector<Fix> declaredWithVar() const;
    void addConversions();
    void addSyntax();
    void addNames();
    void addNewDeclarations();
    void addMethods();
    void addMissingMethods();
    void addUnused();
    void addOwnership();
    void addImportsAndCases();
};

const FunctionDecl* FixFinder::functionAround(const Module& where, uint32_t offset)
{
    const auto isInside = [&](const Node* node)
    {
        const auto& all = where.tree.source.tokens;
        return node->endToken > node->firstToken && all[node->firstToken].range.begin <= offset &&
            offset <= all[node->endToken - 1].range.end;
    };
    for (const Node* item : where.tree.items)
    {
        if (!isInside(item))
        {
            continue;
        }
        if (const auto* const function = as<FunctionDecl>(item))
        {
            return function;
        }
        for (const Node* member : membersOf(item))
        {
            if (const auto* const function = as<FunctionDecl>(member); function != nullptr && isInside(member))
            {
                return function;
            }
        }
    }
    return nullptr;
}

std::pair<const FunctionDecl*, size_t> FixFinder::parameterAt(const Module& where, uint32_t offset)
{
    const FunctionDecl* const function = functionAround(where, offset);
    for (size_t i = 0; function != nullptr && i < function->parameters.size(); ++i)
    {
        const Name& name = function->parameters[i].name;
        if (name && where.tree.source.tokens[name.token].range.begin == offset)
        {
            return {function, i};
        }
    }
    return {nullptr, 0};
}

uint32_t FixFinder::startOfParameter(const Module& where, const Parameter& parameter)
{
    return where.tree.source.tokens[parameter.type != nullptr ? parameter.type->firstToken : parameter.name.token].range.begin;
}

uint32_t FixFinder::startOfResult(const Module& where, const FunctionDecl& function)
{
    const auto& all = where.tree.source.tokens;
    uint32_t token = function.result != nullptr ? function.result->firstToken : function.name.token;
    while (token > function.firstToken && (all[token - 1].kind == TokenKind::Unsafe || all[token - 1].kind == TokenKind::Bang))
    {
        --token;
    }
    return all[token].range.begin;
}

std::vector<std::pair<const Module*, SourceRange>> FixFinder::argumentsFor(
    const Module& where, const FunctionDecl& function, size_t index) const
{
    std::vector<std::pair<const Module*, SourceRange>> result;
    const uint32_t name = where.tree.source.tokens[function.name.token].range.begin;
    for (const auto& [user, uses] : view.index.uses)
    {
        if (user->file == nullptr || user->isHeader)
        {
            continue;
        }
        const auto& all = user->tree.source.tokens;
        for (const auto& [offset, use] : uses)
        {
            if (use.definition->module != &where || use.definition->range.begin != name || (user == &where && offset == name))
            {
                continue;
            }
            size_t i = static_cast<size_t>(
                std::ranges::lower_bound(all, offset, {}, [](const Token& token) { return token.range.begin; }) - all.begin());
            if (++i >= all.size() || all[i].kind != TokenKind::LeftParen)
            {
                continue;
            }
            size_t count = 0;
            size_t start = i + 1;
            int depth = 0;
            for (++i; i < all.size() && depth >= 0; ++i)
            {
                const TokenKind kind = all[i].kind;
                const bool closes = kind == TokenKind::RightParen || kind == TokenKind::RightBracket || kind == TokenKind::RightBrace;
                depth += kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket || kind == TokenKind::LeftBrace ? 1 : 0;
                depth -= closes ? 1 : 0;
                if (depth < 0 || (depth == 0 && kind == TokenKind::Comma))
                {
                    if (count == index && i > start)
                    {
                        result.emplace_back(user, SourceRange{all[start].range.begin, all[i - 1].range.end});
                    }
                    ++count;
                    start = i + 1;
                }
            }
        }
    }
    return result;
}

std::pair<const Module*, const Node*> FixFinder::declarationOf(std::string_view name) const
{
    std::pair<const Module*, const Node*> result{nullptr, nullptr};
    if (const NameUse* const use = view.index.find(&module, problem.range.begin); use != nullptr && use->definition->name == name)
    {
        if (const Definition& definition = *use->definition; definition.module != nullptr && definition.module->file != nullptr)
        {
            return {definition.module, findDeclaration(definition.module->tree, definition.range.begin)};
        }
    }
    size_t count = 0;
    const auto look = [&](const Module& where, const Node* node)
    {
        if (nameOf(node).text == name)
        {
            result = {&where, node};
            ++count;
        }
    };
    for (const Module& each : view.analysis.set.modules)
    {
        if (!each.isHeader && each.file != nullptr && workspace.canChange(view, each))
        {
            for (const Node* item : each.tree.items)
            {
                look(each, item);
                std::ranges::for_each(membersOf(item), [&](const Node* member) { look(each, member); });
            }
        }
    }
    return count == 1 ? result : std::pair<const Module*, const Node*>{nullptr, nullptr};
}

std::string FixFinder::bodyFor(const std::string& indentation, std::string_view name, bool hasResult)
{
    const std::string inner = hasResult ? std::format("\n{}    panic(\"'{}' is not written yet\");", indentation, name) : "";
    return std::format("\n{}{{{}\n{}}}", indentation, inner, indentation);
}

/// Names that fit at a place and look like another one, the closest first.
std::vector<std::string> FixFinder::variablesNear(std::string_view name, uint32_t offset, uint32_t end) const
{
    const std::string tried = std::string(text.substr(0, offset)) + "tempraName" + std::string(text.substr(end));
    const std::shared_ptr<const View> found = workspace.tryText(path, tried, offset);
    std::set<std::string> names;
    if (found != nullptr)
    {
        for (const Definition& item : found->index.suggestions.items)
        {
            names.insert(item.name);
        }
        const Type* const wanted = found->index.suggestions.wanted;
        if (wanted != nullptr && wanted->is(TypeKind::Enum) && offset > 0 && text[offset - 1] == '.')
        {
            for (const Variant& variant : wanted->enumeration->variants)
            {
                names.emplace(variant.name);
            }
        }
        if (found->index.suggestions.place == Suggestions::Place::Type)
        {
            for (const char* const each : {"int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64",
                     "bool", "char", "str", "string", "usize", "isize", "void"})
            {
                names.emplace(each);
            }
        }
    }
    std::vector<std::pair<size_t, std::string>> close;
    // What other languages say.
    static const std::multimap<std::string_view, std::string_view> SameElsewhere{{"append", "add"}, {"push", "add"}, {"push_back", "add"},
        {"Add", "add"}, {"pop", "removeLast"}, {"pop_back", "removeLast"}, {"size", "length"}, {"len", "length"}, {"count", "length"},
        {"Count", "length"}, {"Length", "length"}, {"empty", "isEmpty"}, {"has", "contains"}, {"includes", "contains"}, {"indexOf", "find"},
        {"println", "printLine"}, {"writeLine", "printLine"}, {"WriteLine", "printLine"}, {"log", "printLine"}, {"self", "this"},
        {"length", "count"}};
    for (auto [each, last] = SameElsewhere.equal_range(name); each != last; ++each)
    {
        if (names.contains(std::string(each->second)) &&
            !std::ranges::contains(close, each->second, &std::pair<size_t, std::string>::second))
        {
            close.emplace_back(0, each->second);
        }
    }
    // The help may already name one.
    for (const std::string_view start : {"did you mean '", "write '"})
    {
        const std::string meant = problem.hint.starts_with(start) ? between(problem.hint, start) : "";
        if (!meant.empty() && names.contains(meant))
        {
            close.emplace_back(0, meant);
        }
    }
    const size_t limit = std::max<size_t>(1, name.size() / 3);
    for (const std::string& each : names)
    {
        const size_t distance = distanceBetween(name, each);
        // With one or two letters, everything looks like everything else.
        const bool isThere = std::ranges::contains(close, each, &std::pair<size_t, std::string>::second);
        if (each != name && !isThere && distance <= limit && (name.size() > 2 || distance == 0))
        {
            // Upper and lower case tell types from values.
            close.emplace_back(2 * distance + (each[0] == name[0] ? 0 : 1), each);
        }
    }
    std::ranges::sort(close);
    std::vector<std::string> result;
    for (size_t i = 0; i < close.size() && i < 3; ++i)
    {
        result.push_back(std::move(close[i].second));
    }
    return result;
}

/// Words that the hint asks for, or that do not belong where they are.
void FixFinder::addWords()
{
    const std::string& hint = problem.hint;
    const std::string& message = problem.message;
    const uint32_t begin = problem.range.begin;
    const FunctionDecl* const function = functionAround(module, begin);
    if (hint.starts_with("write 'try' before") || hint.contains(". Write 'try' before"))
    {
        insert("Write 'try'", begin, "try ");
        if (function != nullptr && function->result != nullptr && function->function == FunctionKind::Plain)
        {
            add(std::format("Write 'try', and let '{}' fail", function->name.text),
                {insertAt(begin, "try "), insertAt(tokens[function->result->firstToken].range.begin, "!")}, true);
        }
    }
    if (hint == "write 'return try ...'" && kindAt(first) != TokenKind::Try)
    {
        insert("Write 'try'", begin, "try ");
        insert("Write 'return try'", begin, "return try ");
    }
    if (hint.starts_with("write 'unsafe' before") || hint.contains(". Write 'unsafe' before"))
    {
        insert("Write 'unsafe'", begin, "unsafe ");
    }
    if (message.contains(" cannot fail, so '") && hint.starts_with("write '!") && function != nullptr && function->result != nullptr)
    {
        add(std::format("Let '{}' fail", function->name.text), {insertAt(tokens[function->result->firstToken].range.begin, "!")}, true);
    }
    if (hint.starts_with("write 'new ") && hint.contains("(...)'"))
    {
        insert("Write 'new'", begin, "new ");
    }
    if (message == "this call can change the argument, so the argument needs 'var'")
    {
        insert("Write 'var'", begin, "var ");
        for (const Fix& fix : declaredWithVar())
        {
            std::vector<TextEdit> edits = fix.edits;
            edits.push_back(insertAt(begin, "var "));
            add("Write 'var' here and where it is declared", std::move(edits));
        }
    }
    if (hint.contains("write '_ = ") && hint.ends_with(" to discard it"))
    {
        insert("Ignore the result with '_ ='", begin, "_ = ");
    }
    if (message == "this expression has no effect")
    {
        for (size_t i = first; i < endOfStatement(first); ++i)
        {
            if (kindAt(i) == TokenKind::EqualEqual)
            {
                replace("Write '='", tokens[i].range, "=");
                break;
            }
        }
    }
    if (const std::string word = hint.starts_with("remove '") ? between(hint, "remove '") : ""; !word.empty())
    {
        // It is where the problem begins, in front of it, or somewhere in it.
        size_t found = textAt(first) == word ? first : first > 0 && textAt(first - 1) == word ? first - 1 : tokens.size();
        for (size_t i = first; found == tokens.size() && i < tokens.size() && tokens[i].range.begin < problem.range.end; ++i)
        {
            found = textAt(i) == word ? i : found;
        }
        if (found < tokens.size())
        {
            remove(found);
        }
    }
    const bool isWrongHere = hint.starts_with("remove it") &&
        (message.contains(" is only for ") || message.contains(" is written without ") || message.contains(" is declared without ") ||
            message == "there is no 'const'");
    if (isWrongHere || message == "'own' is written twice")
    {
        remove(first);
    }
    if (hint == "remove the parentheses" || message == "these parentheses are empty")
    {
        size_t open = first;
        while (open < tokens.size() && kindAt(open) != TokenKind::LeftParen && kindAt(open) != TokenKind::Semicolon)
        {
            ++open;
        }
        if (kindAt(open) == TokenKind::LeftParen)
        {
            replace("Remove the parentheses", {tokens[open].range.begin, tokens[closing(open)].range.end}, "");
        }
    }
    if (hint.starts_with("write 'defer'"))
    {
        for (size_t i = startOfStatement(first); i <= first; ++i)
        {
            if (textAt(i) == "errdefer")
            {
                replace("Write 'defer'", tokens[i].range, "defer");
            }
        }
    }
    if (const std::string call = between(hint, "call it as '"); message.contains("' is static and cannot be called") && call.contains('.'))
    {
        size_t name = first;
        while (name < tokens.size() && tokens[name].range.begin < problem.range.end && textAt(name) != between(message, "'"))
        {
            ++name;
        }
        size_t start = name;
        while (start > 1 && kindAt(start - 1) == TokenKind::Dot &&
            (kindAt(start - 2) == TokenKind::Name || kindAt(start - 2) == TokenKind::This))
        {
            start -= 2;
        }
        if (start < name && start > 0 && kindAt(start - 1) != TokenKind::Dot)
        {
            const std::string type = call.substr(0, call.find('.'));
            replace(std::format("Call it on '{}'", type), {tokens[start].range.begin, tokens[name].range.begin}, type + ".");
            fixes.back().isLikely = true;
        }
    }
    if (hint.starts_with("loop over '&"))
    {
        const bool changes = hint.starts_with("loop over '&var");
        insert(changes ? "Write '&var'" : "Write '&'", begin, changes ? "&var " : "&");
    }
}

/// Lets something change that is only read so far.
void FixFinder::addVar()
{
    const std::string& hint = problem.hint;
    if (hint.starts_with("write 'var' after the parameters of the method"))
    {
        const FunctionDecl* const function = functionAround(module, problem.range.begin);
        size_t open = function != nullptr ? function->name.token : tokens.size();
        while (open < tokens.size() && kindAt(open) != TokenKind::LeftParen)
        {
            ++open;
        }
        if (open < tokens.size())
        {
            add(std::format("Let '{}' change its object", function->name.text), {insertAt(tokens[closing(open)].range.end, " var")}, true);
        }
        return;
    }
    const NameUse* const use = view.index.find(&module, problem.range.begin);
    if (use == nullptr || use->definition->module == nullptr || use->definition->module->file == nullptr ||
        use->definition->module->isHeader)
    {
        return;
    }
    const Definition& definition = *use->definition;
    const Module& where = *definition.module;
    if (hint.starts_with("write 'var' before the type of '") || hint.starts_with("write 'own' before the type of the parameter"))
    {
        const std::string word = hint.starts_with("write 'own'") ? "own" : "var";
        const auto [function, index] = parameterAt(where, definition.range.begin);
        if (function == nullptr)
        {
            return;
        }
        std::vector<TextEdit> edits{{&where, {startOfParameter(where, function->parameters[index]), 0}, word + " "}};
        edits.back().range.end = edits.back().range.begin;
        size_t calls = 0;
        if (word == "var")
        {
            for (const auto& [user, range] : argumentsFor(where, *function, index))
            {
                edits.push_back({user, {range.begin, range.begin}, "var "});
                ++calls;
            }
        }
        const std::string also = calls == 0 ? "" : calls == 1 ? ", also in the call" : std::format(", also in the {} calls", calls);
        add(std::format("Write '{}' before the parameter '{}'{}", word, definition.name, also), std::move(edits), true);
        return;
    }
    if (hint.starts_with(std::format("declare '{}' with 'var'", definition.name)))
    {
        std::ranges::move(declaredWithVar(), std::back_inserter(fixes));
    }
}

/// Ways to let the variable change that the problem is about.
std::vector<Fix> FixFinder::declaredWithVar() const
{
    std::vector<Fix> result;
    const NameUse* const use = view.index.find(&module, problem.range.begin);
    if (use == nullptr || use->definition->module == nullptr || use->definition->module->file == nullptr ||
        use->definition->module->isHeader)
    {
        return result;
    }
    const Definition& definition = *use->definition;
    const Module& where = *definition.module;
    const auto& all = where.tree.source.tokens;
    size_t name = static_cast<size_t>(
        std::ranges::lower_bound(all, definition.range.begin, {}, [](const Token& token) { return token.range.begin; }) - all.begin());
    const std::string title = std::format("Declare '{}' with 'var'", definition.name);
    if (name == 0 || name >= all.size())
    {
        return result;
    }
    if (all[name - 1].kind == TokenKind::Val)
    {
        result.push_back({.title = title, .edits = {{&where, all[name - 1].range, "var"}}});
        return result;
    }
    // Behind the last thing that cannot be a part of its type.
    size_t start = name;
    while (start > 0 && all[start - 1].kind != TokenKind::Semicolon && all[start - 1].kind != TokenKind::LeftBrace &&
        all[start - 1].kind != TokenKind::RightBrace && all[start - 1].kind != TokenKind::LeftParen &&
        all[start - 1].kind != TokenKind::Comma && all[start - 1].kind != TokenKind::Public && all[start - 1].kind != TokenKind::Internal)
    {
        --start;
    }
    for (const size_t place : {start, name})
    {
        result.push_back({.title = title, .edits = {{&where, {all[place].range.begin, all[place].range.begin}, "var "}}});
    }
    return result;
}

/// Values that nearly fit.
void FixFinder::addConversions()
{
    const std::string& hint = problem.hint;
    const std::string& message = problem.message;
    const SourceRange range = problem.range;
    const std::string value(textOf(range));
    static const std::regex Call(R"(write '(\w+(?:<[^']*>)?)\(.*\)' to convert it)");
    static const std::regex Comparison(R"(write '.* ((?:!=|==) \w+)')");
    std::smatch match;
    int depth = 0;
    bool isSimple = kindAt(first) != TokenKind::Star && kindAt(first) != TokenKind::Minus && kindAt(first) != TokenKind::Amp;
    for (size_t i = first; i < tokens.size() && tokens[i].range.begin < range.end; ++i)
    {
        const TokenKind kind = tokens[i].kind;
        depth += kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket ? 1 : 0;
        depth -= kind == TokenKind::RightParen || kind == TokenKind::RightBracket ? 1 : 0;
        const bool isPart = kind == TokenKind::Name || kind == TokenKind::Dot || kind == TokenKind::This || kind == TokenKind::Integer ||
            kind == TokenKind::Float || kind == TokenKind::String || kind == TokenKind::RightParen || kind == TokenKind::RightBracket;
        isSimple = isSimple && (depth > 0 || isPart);
    }
    const std::string whole = isSimple ? value : "(" + value + ")";
    const bool isMismatch = message.starts_with("expected '") && message.contains("', found ");
    if (isMismatch && std::regex_search(hint, match, Call))
    {
        // Converting a part can be enough, but the whole value always fits.
        replace(std::format("Convert it with '{}'", match[1].str()), range, std::format("{}({})", match[1].str(), value));
    }
    if (std::regex_search(hint, match, Comparison) && kindAt(tokenAt(range.end)) != TokenKind::Assign)
    {
        replace(std::format("Write '{}'", match[1].str()), range, std::format("{} {}", whole, match[1].str()));
    }
    if (hint.starts_with("write '") && message.ends_with("must be called"))
    {
        insert("Call it with '()'", range.end, "()");
    }
    if (!isMismatch)
    {
        return;
    }
    const std::string wanted = between(message, "expected '");
    const std::string found = between(message, ", found '");
    const bool wantsText = wanted == "str" || wanted == "string";
    const std::string inside = value.size() > 2 ? value.substr(1, value.size() - 2) : "";
    if (kindAt(first) == TokenKind::Character && tokens[first].range.end == range.end && wantsText)
    {
        replace("Write it as a text", range, "\"" + (inside == "\"" ? "\\\"" : inside) + "\"");
        return;
    }
    if (kindAt(first) == TokenKind::String && tokens[first].range.end == range.end && wanted == "char")
    {
        replace("Write it as a character", range, "'" + (inside == "'" ? "\\'" : inside) + "'");
        return;
    }
    if (wantsText && !value.contains('"') && !value.contains('{'))
    {
        const bool isNumber = std::ranges::all_of(value, [](char c) { return llvm::isDigit(c) || c == '.'; });
        replace("Put it into a text", range, isNumber ? "\"" + value + "\"" : "\"{" + value + "}\"");
    }
    if (wanted == "string")
    {
        replace("Make a 'string' of it", range, std::format("string({})", value));
    }
    if (wanted.contains('*') || found.contains('*'))
    {
        replace("Write '&'", range, "&" + whole);
        replace("Write '&var'", range, "&var " + whole);
        replace("Write '*'", range, "*" + whole);
    }
    if (wanted.contains("[]"))
    {
        insert("Pass all of it with '[..]'", range.end, "[..]");
    }
    if (found.starts_with('?'))
    {
        const FunctionDecl* const function = functionAround(module, range.begin);
        const bool returnsNothing = function != nullptr && function->result != nullptr &&
            tempra::textOf(module.tree, function->result->firstToken, function->result->endToken).ends_with("void");
        if (returnsNothing)
        {
            replace("Return if it is null", range, whole + " ?? return");
        }
        for (const auto& [other, title] :
            {std::pair{"0", "Use 0 if it is null"}, {"\"\"", "Use an empty text if it is null"}, {"false", "Use 'false' if it is null"}})
        {
            replace(title, range, whole + " ?? " + other);
        }
    }
}

/// Signs that are missing or belong to another language.
void FixFinder::addSyntax()
{
    const std::string& hint = problem.hint;
    const std::string& message = problem.message;
    const SourceRange range = problem.range;
    const uint32_t before = first > 0 ? tokens[first - 1].range.end : 0;
    for (const std::string_view sign : {";", ")", "]"})
    {
        if (message.starts_with(std::format("expected '{}', found", sign)))
        {
            insert(std::format("Write '{}'", sign), sign == ";" ? range.begin : before, std::string(sign));
        }
    }
    if (hint == "end each case that is not a block with ','")
    {
        insert("Write ','", before, ",");
    }
    if (hint.starts_with("write 'new Node()'"))
    {
        insert("Write '()'", before, "()");
    }
    if (hint.starts_with("put the body in braces"))
    {
        // The place may be behind a condition whose parentheses are missing.
        if (const size_t end = endOfStatement(first); end != 0)
        {
            const std::string statement(textOf({tokens[first].range.begin, tokens[end].range.end}));
            replace("Write braces around it", {tokens[first].range.begin, tokens[end].range.end}, "{ " + statement + " }");
        }
    }
    if (hint == "write '==' to compare")
    {
        for (size_t i = first; i < tokens.size() && tokens[i].range.begin < std::max(range.end, range.begin + 1); ++i)
        {
            if (kindAt(i) == TokenKind::Assign)
            {
                replace("Write '=='", tokens[i].range, "==");
                break;
            }
        }
    }
    for (const char* const sign : {"+", "-"})
    {
        if (message == std::format("there is no '{}{}' operator", sign, sign))
        {
            // The problem is at one of the two signs.
            const size_t one = textAt(first) == sign && first > 0 && textAt(first - 1) == sign ? first - 1 : first;
            const size_t second = textAt(one) == sign && textAt(one + 1) == sign ? one + 1 : tokens.size();
            const TokenKind next = second < tokens.size() ? kindAt(second + 1) : TokenKind::EndOfFile;
            if (one > 0 && (next == TokenKind::Semicolon || next == TokenKind::RightParen || next == TokenKind::Comma))
            {
                replace(
                    std::format("Write '{}= 1'", sign), {tokens[one - 1].range.end, tokens[second].range.end}, std::format(" {}= 1", sign));
            }
            else if (next == TokenKind::Name || next == TokenKind::This)
            { // In front of the variable.
                const size_t end = endOfStatement(second);
                if (end != 0)
                {
                    const std::string name(textOf({tokens[second + 1].range.begin, tokens[end - 1].range.end}));
                    replace(std::format("Write '{}= 1'", sign), {tokens[one].range.begin, tokens[end - 1].range.end},
                        std::format("{} {}= 1", name, sign));
                }
            }
        }
    }
    if (message == "there is no '? :' operator" && kindAt(first) == TokenKind::Question)
    {
        size_t start = first;
        int depth = 0;
        while (start > 0)
        {
            const TokenKind kind = kindAt(start - 1);
            depth += kind == TokenKind::RightParen || kind == TokenKind::RightBracket ? 1 : 0;
            const bool isEnd = kind == TokenKind::Assign || kind == TokenKind::Return || kind == TokenKind::Arrow ||
                kind == TokenKind::Semicolon || kind == TokenKind::LeftBrace || kind == TokenKind::Comma || kind == TokenKind::LeftParen ||
                kind == TokenKind::LeftBracket;
            if (depth == 0 && isEnd)
            {
                break;
            }
            depth -= kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket ? 1 : 0;
            --start;
        }
        size_t colon = 0;
        size_t end = first + 1;
        for (; end < tokens.size(); ++end)
        {
            const TokenKind kind = kindAt(end);
            if (kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket || kind == TokenKind::LeftBrace)
            {
                end = closing(end);
                continue;
            }
            if (kind == TokenKind::Semicolon || kind == TokenKind::Comma || kind == TokenKind::RightParen ||
                kind == TokenKind::RightBracket || kind == TokenKind::RightBrace)
            {
                break;
            }
            colon = kind == TokenKind::Colon && colon == 0 ? end : colon;
        }
        if (colon > first + 1 && end > colon + 1 && end < tokens.size() && start < first)
        {
            std::string condition(textOf({tokens[start].range.begin, tokens[first - 1].range.end}));
            if (kindAt(start) != TokenKind::LeftParen || closing(start) != first - 1)
            {
                condition = "(" + condition + ")";
            }
            replace("Write it with 'if' and 'else'", {tokens[start].range.begin, tokens[end - 1].range.end},
                std::format("if {} {} else {}", condition, textOf({tokens[first + 1].range.begin, tokens[colon - 1].range.end}),
                    textOf({tokens[colon + 1].range.begin, tokens[end - 1].range.end})));
        }
    }
    if (message == "Tempra has no 'for' loop with three parts")
    {
        size_t open = first;
        while (open > 0 && kindAt(open) != TokenKind::LeftParen)
        {
            --open;
        }
        const SourceRange inside{tokens[open].range.end, tokens[closing(open)].range.begin};
        const std::string parts(textOf(inside));
        static const std::regex Up(
            R"(\s*(?:\w+\s+)?(\w+)\s*=\s*([^;]+?)\s*;\s*(\w+)\s*(<=|<)\s*([^;]+?)\s*;\s*(?:(\w+)\s*\+\+|\+\+\s*(\w+)|(\w+)\s*\+=\s*(\w+))\s*)");
        static const std::regex Down(
            R"(\s*(?:\w+\s+)?(\w+)\s*=\s*([^;]+?)\s*(-\s*1)?\s*;\s*(\w+)\s*>=\s*([^;]+?)\s*;\s*(?:(\w+)\s*--|--\s*(\w+))\s*)");
        std::smatch match;
        if (std::regex_match(parts, match, Up) && match[1] == match[3] && match[1] == match[6].str() + match[7].str() + match[8].str())
        {
            const std::string step = match[9].matched && match[9] != "1" ? " by " + match[9].str() : "";
            replace("Loop over a range", inside,
                std::format("{} in {}{}{}{}", match[1].str(), match[2].str(), match[4] == "<" ? ".." : "..=", match[5].str(), step));
        }
        else if (std::regex_match(parts, match, Down) && match[1] == match[4] && match[1] == match[6].str() + match[7].str())
        {
            replace("Loop over a range", inside,
                std::format("{} in {}{}{} reversed", match[1].str(), match[5].str(), match[3].matched ? ".." : "..=", match[2].str()));
        }
    }
    if (message == "comparisons cannot be chained" && first > 1)
    {
        size_t start = first;
        while (start > 0 &&
            !std::ranges::contains(std::array{TokenKind::Less, TokenKind::LessEqual, TokenKind::Greater, TokenKind::GreaterEqual,
                                       TokenKind::EqualEqual, TokenKind::NotEqual},
                kindAt(start - 1)))
        {
            --start;
        }
        if (start > 0 && start < first)
        {
            const std::string middle(textOf({tokens[start].range.begin, before}));
            insert("Compare both with '&&'", tokens[first].range.begin, "&& " + middle + " ");
        }
    }
    if (message == "the '*' of a pointer type comes before the type" && first > 0)
    {
        replace(std::format("Write '*{}'", textAt(first - 1)), {tokens[first - 1].range.begin, tokens[first].range.end},
            std::format("*{}", textAt(first - 1)));
    }
    if (hint.starts_with("write '..='"))
    {
        replace("Write '..='", tokens[first].range, "..=");
    }
    if (hint == "use \"...\" for text" && range.end > range.begin + 2 && !textOf(range).contains('"'))
    {
        replace("Write it as a text", range, "\"" + std::string(text.substr(range.begin + 1, range.end - range.begin - 2)) + "\"");
    }
    if (message == "this method has no body" || message.ends_with("' has no body"))
    {
        const FunctionDecl* const function = functionAround(module, range.begin);
        size_t end = function != nullptr ? function->name.token : tokens.size();
        while (end < tokens.size() && kindAt(end) != TokenKind::Semicolon && kindAt(end) != TokenKind::LeftBrace)
        {
            ++end;
        }
        if (kindAt(end) == TokenKind::Semicolon)
        {
            const bool hasResult = function->result != nullptr &&
                !tempra::textOf(module.tree, function->result->firstToken, function->result->endToken).ends_with("void");
            replace("Write a body", tokens[end].range,
                bodyFor(indentationAt(tokens[function->firstToken].range.begin), function->name.text, hasResult));
        }
    }
    if (message == "an 'abstract' method cannot have a body" || message == "an abstract method cannot have a body")
    {
        for (size_t i = startOfStatement(first > 0 ? first - 1 : 0); i <= first; ++i)
        {
            if (kindAt(i) == TokenKind::Abstract)
            {
                replace("Make it 'virtual'", tokens[i].range, "virtual");
            }
        }
    }
}

/// Names that nothing has, but something similar.
void FixFinder::addNames()
{
    const std::string& hint = problem.hint;
    const std::string& message = problem.message;
    // One word instead of another, as in "write 'null'".
    if (const std::string word = between(hint, "write '"); hint == std::format("write '{}'", word) && message.starts_with("there is no") &&
        std::ranges::all_of(word, [](char c) { return llvm::isAlnum(c); }) && kindAt(first) == TokenKind::Name)
    {
        replace(std::format("Write '{}'", word), tokens[first].range, word);
    }
    std::string missing;
    if (!fixes.empty())
    {
        return; // Something better than a guess is known.
    }
    for (const std::string_view start :
        {"there is nothing named '", "there is no type named '", " named '", " has no member '", "' has no '", "there is no '"})
    {
        missing = missing.empty() ? between(message, start) : missing;
    }
    if (missing.empty())
    {
        return;
    }
    // It may be a value in a text, which has no token of its own.
    const size_t place = text.find(missing, problem.range.begin);
    if (place == std::string_view::npos || place > problem.range.end)
    {
        return;
    }
    const SourceRange name{static_cast<uint32_t>(place), static_cast<uint32_t>(place + missing.size())};
    for (const std::string& each : variablesNear(missing, name.begin, name.end))
    {
        replace(std::format("Change to '{}'", each), name, each);
        fixes.back().isLikely = fixes.size() == 1;
    }
}

/// Declares what nobody has declared yet.
void FixFinder::addNewDeclarations()
{
    const std::string& message = problem.message;
    if (message.ends_with("' is declared without a value") && first > 1)
    {
        const std::string_view type = textAt(startOfStatement(first - 1));
        const std::string_view start = type.contains("int") || type.contains("size") ? "0"
            : type.starts_with("float")                                              ? "0.0"
            : type == "bool"                                                         ? "false"
            : type == "str" || type == "string"                                      ? "\"\""
            : type == "?"                                                            ? "null"
                                                                                     : "";
        if (!start.empty())
        {
            insert(std::format("Start with '{}'", start), tokens[first - 1].range.end, std::format(" = {}", start));
        }
    }
    const std::string name = between(message, "there is nothing named '");
    const FunctionDecl* const around = functionAround(module, problem.range.begin);
    if (name.empty() || message != std::format("there is nothing named '{}' here", name) || around == nullptr || textAt(first) != name)
    {
        return;
    }
    if (kindAt(first + 1) == TokenKind::Assign && startOfStatement(first) == first)
    {
        insert(std::format("Declare '{}' as a variable", name), tokens[first].range.begin, "var ");
        return;
    }
    if (kindAt(first + 1) != TokenKind::LeftParen)
    {
        return;
    }
    // A function for the arguments that are given.
    SignatureWriter writer(module);
    std::string parameters;
    const size_t end = closing(first + 1);
    size_t count = 0;
    std::set<std::string> taken; // By arguments that give their own name.
    std::set<std::string> names;
    for (size_t i = first + 2; i < end; i += 2)
    {
        if (kindAt(i) == TokenKind::Name)
        {
            taken.emplace(textAt(i));
        }
    }
    for (size_t i = first + 2; i < end; i += 2)
    {
        const bool isAlone = kindAt(i + 1) == TokenKind::Comma || i + 1 == end;
        const NameUse* const use = view.index.find(&module, tokens[i].range.begin);
        std::string type;
        std::string parameter;
        for (char letter = 'a'; letter <= 'z' && (parameter.empty() || names.contains(parameter) || taken.contains(parameter)); ++letter)
        {
            parameter = letter;
        }
        switch (kindAt(i))
        {
        case TokenKind::Integer: type = "int32"; break;
        case TokenKind::Float: type = "float64"; break;
        case TokenKind::String: type = "str"; break;
        case TokenKind::True:
        case TokenKind::False: type = "bool"; break;
        case TokenKind::Name:
            if (use != nullptr && use->definition->type != nullptr && !use->definition->type->is(TypeKind::Function))
            {
                type = writer.typeOf(use->definition->type);
                parameter = textAt(i);
            }
            break;
        default: break;
        }
        if (!isAlone || type.empty() || !names.insert(parameter).second)
        {
            return; // Nobody could tell what it takes.
        }
        parameters += std::format("{}{} {}", count == 0 ? "" : ", ", type, parameter);
        ++count;
    }
    std::string result = "void";
    if (startOfStatement(first) != first || kindAt(end + 1) != TokenKind::Semicolon)
    {
        const uint32_t offset = tokens[first].range.begin;
        const std::string tried = std::string(text.substr(0, offset)) + "tempraName" + std::string(text.substr(tokens[end].range.end));
        const std::shared_ptr<const View> found = workspace.tryText(path, tried, offset);
        const Type* const wanted = found != nullptr ? found->index.suggestions.wanted : nullptr;
        if (wanted == nullptr)
        {
            return;
        }
        result = writer.typeOf(wanted);
    }
    for (const Node* item : module.tree.items)
    {
        if (item->endToken > item->firstToken && tokens[item->firstToken].range.begin <= problem.range.begin &&
            problem.range.begin <= tokens[item->endToken - 1].range.end)
        {
            uint32_t last = item->endToken;
            for (const AccessBlock& block : module.tree.accessBlocks)
            { // Not into the block around it, which could make it public.
                last = block.firstToken < item->firstToken ? std::max(last, block.endToken) : last;
            }
            std::vector<TextEdit> edits{insertAt(tokens[last - 1].range.end,
                std::format("\n\n{} {}({}){}", result, name, parameters, bodyFor("", name, result != "void")))};
            if (const std::string imports = textForImports(module, writer.imports()); !imports.empty())
            {
                edits.push_back(insertAt(placeForImport(module), imports));
            }
            add(std::format("Write the function '{}'", name), std::move(edits));
        }
    }
}

/// Methods that do not go together with those of a base class.
void FixFinder::addMethods()
{
    const std::string& message = problem.message;
    if (message.ends_with("' is not open, so it cannot be a base class"))
    {
        const std::string name = between(message, "'");
        const auto [where, node] = declarationOf(name);
        if (const auto* const declaration = as<StructDecl>(node); declaration != nullptr && declaration->structure == StructKind::Class)
        {
            const auto& all = where->tree.source.tokens;
            size_t word = declaration->name.token;
            while (word > declaration->firstToken && all[word].kind != TokenKind::Class)
            {
                --word;
            }
            add(std::format("Make '{}' an 'open class'", name), {{where, {all[word].range.begin, all[word].range.begin}, "open "}}, true);
        }
    }
    if (problem.hint.starts_with("write 'public' or 'internal' before its declaration"))
    {
        const std::string name = between(message, "'");
        const auto [where, node] = declarationOf(name);
        const Modifiers* const modifiers = node != nullptr ? modifiersOf(node) : nullptr;
        if (modifiers != nullptr && !modifiers->isFromBlock)
        {
            const auto& all = where->tree.source.tokens;
            const uint32_t start = all[modifiers->startToken].range.begin;
            const SourceRange range = modifiers->access != Access::File ? all[modifiers->accessToken].range : SourceRange{start, start};
            for (const std::string_view word : {"internal", "public"})
            {
                add(std::format("Make '{}' '{}'", name, word), {{where, range, std::string(word) + (range.begin == range.end ? " " : "")}},
                    true);
            }
        }
    }
    const FunctionDecl* const function = functionAround(module, problem.range.begin);
    if (function == nullptr || tokens[function->name.token].range.begin != problem.range.begin)
    {
        return;
    }
    if (problem.hint == "write 'override' before it")
    {
        const Modifiers& modifiers = function->modifiers;
        if (modifiers.methodToken != 0)
        {
            replace("Write 'override'", tokens[modifiers.methodToken].range, "override");
        }
        else
        {
            insert("Write 'override'", startOfResult(module, *function), "override ");
        }
        return;
    }
    const bool hasNothing = message.ends_with("' has nothing to override");
    const bool isTaken = message.ends_with("' already has these parameters");
    if (!hasNothing && !isTaken && !message.ends_with("' does not match the method that it overrides"))
    {
        return;
    }
    const Node* const around = typeAround(module.tree, problem.range.begin);
    const TypeInfo* const info = around != nullptr ? findType(view.analysis.program, module, around) : nullptr;
    const StructInfo* const structure =
        info != nullptr && info->type != nullptr && info->type->is(TypeKind::Struct) ? info->type->structure : nullptr;
    if (structure == nullptr)
    {
        return;
    }
    // One that was meant, with the names that the parameters have here.
    for (const Function* const slot : structure->base != nullptr ? structure->base->slots : std::vector<Function*>())
    {
        if (isTaken || slot->name != function->name.text || slot->declaration == nullptr)
        {
            continue;
        }
        SignatureWriter writer(module);
        std::vector<std::string> names;
        for (size_t i = 0; i < std::min(function->parameters.size(), slot->declaration->parameters.size()); ++i)
        {
            names.emplace_back(function->parameters[i].name.text);
        }
        const uint32_t head = endOfHead(module.tree, function);
        const std::string signature = writer.signatureOf(*slot, names);
        std::vector<TextEdit> edits;
        if (const std::string imports = textForImports(module, writer.imports()); !imports.empty())
        {
            edits.push_back(insertAt(placeForImport(module), imports));
        }
        edits.push_back({&module, {startOfResult(module, *function), tokens[head - 1].range.end}, signature});
        add(std::format("Change it to '{}'", signature), std::move(edits));
    }
    for (const StructInfo* base = structure->base; base != nullptr; base = base->base)
    {
        const auto found = base->methods.find(function->name.text);
        if (found == base->methods.end())
        {
            continue;
        }
        for (const Function* const method : found->second)
        {
            const FunctionDecl* const declaration = method->declaration;
            if (!method->isVirtual && declaration != nullptr && declaration->modifiers.methodToken == 0 && method->module->file != nullptr)
            {
                const uint32_t place = startOfResult(*method->module, *declaration);
                std::vector<TextEdit> edits{{method->module, {place, place}, "virtual "}};
                if (isTaken)
                {
                    edits.push_back(insertAt(startOfResult(module, *function), "override "));
                }
                add(std::format("Make '{}' of '{}' 'virtual'", method->name, base->name), std::move(edits), true);
            }
        }
        break;
    }
    if (hasNothing && function->modifiers.methodToken != 0)
    {
        const uint32_t next = tokens[function->modifiers.methodToken + 1].range.begin;
        replace("Remove 'override'", {tokens[function->modifiers.methodToken].range.begin, next}, "");
    }
}

/// Everything that a type still has to have, because of its base class and its interfaces.
void FixFinder::addMissingMethods()
{
    const bool isAbstract = problem.message.contains("' does not implement the abstract method '");
    if (!isAbstract && !problem.message.contains("' does not implement the method '"))
    {
        return;
    }
    const Node* const declaration = typeAround(module.tree, problem.range.begin);
    const TypeInfo* const info = declaration != nullptr ? findType(view.analysis.program, module, declaration) : nullptr;
    if (info == nullptr || info->type == nullptr)
    {
        return;
    }
    std::vector<const Function*> missing;
    if (info->type->is(TypeKind::Struct))
    {
        std::ranges::copy_if(info->type->structure->slots, std::back_inserter(missing), [](const Function* slot) { return slot->isPure; });
    }
    for (const Diagnostic& each : module.diagnostics.all())
    {
        const std::string name = between(each.message, "' does not implement the method '");
        if (name.empty() || each.range.begin != problem.range.begin)
        {
            continue;
        }
        for (const TypeInfo* const interface : info->interfaces)
        {
            const auto wanted = interface->methods.find(name);
            if (wanted == interface->methods.end() || !each.message.ends_with(std::format("of '{}'", interface->name)))
            {
                continue;
            }
            for (const Function* const method : wanted->second)
            {
                const auto own = info->methods.find(name);
                const bool isThere = own != info->methods.end() &&
                    std::ranges::any_of(own->second, [&](const Function* mine) { return mine->type == method->type; });
                if (!isThere && method->declaration != nullptr && method->declaration->body == nullptr &&
                    !std::ranges::contains(missing, method))
                {
                    missing.push_back(method);
                }
            }
        }
    }
    size_t open = tokenAt(problem.range.begin);
    while (open < declaration->endToken && kindAt(open) != TokenKind::LeftBrace)
    {
        ++open;
    }
    const size_t close = closing(open);
    if (missing.empty() || kindAt(close) != TokenKind::RightBrace)
    {
        return;
    }
    sortAsWritten(missing);
    SignatureWriter writer(module);
    const std::string outer = indentationAt(tokens[declaration->firstToken].range.begin);
    const std::string inner = outer + "    ";
    std::string written;
    for (const Function* const method : missing)
    {
        const std::string signature = writer.signatureOf(*method);
        const bool hasResult = !method->result->is(TypeKind::Void) && !(method->success != nullptr && method->success->is(TypeKind::Void));
        written += std::format("{}{}{}{}{}{}", written.empty() ? "" : "\n\n", inner, accessBefore(method->access),
            method->isPure ? "override " : "", signature,
            method->kind == FunctionKind::Computed ? std::format(" => panic(\"'{}' is not written yet\");", method->name)
                                                   : bodyFor(inner, method->name, hasResult));
    }
    std::vector<TextEdit> edits;
    if (const std::string imports = textForImports(module, writer.imports()); !imports.empty())
    {
        edits.push_back(insertAt(placeForImport(module), imports));
    }
    const std::string_view inside = text.substr(tokens[open].range.end, tokens[close].range.begin - tokens[open].range.end);
    if (close == open + 1 && inside.find_first_not_of(" \t\r\n") == std::string_view::npos)
    {
        const bool isOwnLine = tokens[open].range.begin > 0 &&
            text.substr(0, tokens[open].range.begin).find_last_not_of(" \t") != std::string_view::npos &&
            text[text.substr(0, tokens[open].range.begin).find_last_not_of(" \t")] == '\n';
        edits.push_back({&module, {isOwnLine ? tokens[open].range.begin : tokens[open - 1].range.end, tokens[close].range.end},
            std::format("{}{{\n{}\n{}}}", isOwnLine ? "" : "\n" + outer, written, outer)});
    }
    else
    {
        // Behind the last member, and behind a comment in its line.
        const size_t lineEnd = inside.contains('\n') ? text.rfind('\n', tokens[close].range.begin) : std::string_view::npos;
        const size_t last = lineEnd != std::string_view::npos ? text.find_last_not_of(" \t\r\n", lineEnd) + 1 : tokens[close - 1].range.end;
        edits.push_back({&module, {static_cast<uint32_t>(last), tokens[close].range.begin}, std::format("\n\n{}\n{}", written, outer)});
    }
    add(missing.size() == 1 ? std::format("Write the method '{}'", missing.front()->name)
                            : std::format("Write the {} missing methods", missing.size()),
        std::move(edits));
}

/// Takes away what nothing uses.
void FixFinder::addUnused()
{
    const std::string& message = problem.message;
    const std::string name(textAt(first));
    if (message == std::format("'{}' is not used", name))
    {
        const size_t start = startOfStatement(first);
        const size_t end = endOfStatement(first);
        if (end != 0 && kindAt(first + 1) == TokenKind::Assign && start < first && kindAt(first - 1) != TokenKind::Comma)
        {
            bool mayDoSomething = false;
            for (size_t i = first + 2; i < end; ++i)
            {
                mayDoSomething = mayDoSomething || kindAt(i) == TokenKind::LeftParen || kindAt(i) == TokenKind::New;
            }
            if (mayDoSomething)
            {
                replace("Keep only the call", {tokens[start].range.begin, tokens[first].range.end}, "_");
            }
            else
            {
                replace(std::format("Remove '{}'", name), linesOf({tokens[start].range.begin, tokens[end].range.end}), "");
            }
            return;
        }
        replace("Write '_' instead", tokens[first].range, "_");
        return;
    }
    if (message == std::format("the parameter '{}' is not used", name))
    {
        const auto [function, index] = parameterAt(module, tokens[first].range.begin);
        if (function == nullptr || function->modifiers.method != MethodKind::Plain)
        {
            return;
        }
        const auto withComma = [&](const Module& where, SourceRange range) { // Together with the comma that kept it apart.
            const auto& all = where.tree.source.tokens;
            size_t i = static_cast<size_t>(
                std::ranges::lower_bound(all, range.begin, {}, [](const Token& token) { return token.range.begin; }) - all.begin());
            if (index > 0)
            {
                range.begin = all[i - 1].range.begin;
                return range;
            }
            while (all[i].range.begin < range.end)
            {
                ++i;
            }
            range.end = all[i].kind == TokenKind::Comma ? all[i + 1].range.begin : range.end;
            return range;
        };
        size_t start = function->parameters[index].type != nullptr ? function->parameters[index].type->firstToken : first;
        while (start > 0 && kindAt(start - 1) != TokenKind::LeftParen && kindAt(start - 1) != TokenKind::Comma)
        {
            --start;
        }
        std::vector<TextEdit> edits{{&module, withComma(module, {tokens[start].range.begin, tokens[first].range.end}), ""}};
        size_t calls = 0;
        for (const auto& [user, range] : argumentsFor(module, *function, index))
        {
            if (user->file->text().substr(range.begin, range.end - range.begin).contains('('))
            {
                return; // The call that is an argument may do something.
            }
            edits.push_back({user, withComma(*user, range), ""});
            ++calls;
        }
        const std::string also = calls == 0 ? "" : calls == 1 ? ", also from the call" : std::format(", also from the {} calls", calls);
        add(std::format("Remove the parameter '{}'{}", name, also), std::move(edits), true);
        return;
    }
    if (const std::string unused = between(message, "nothing in this file uses '"); !unused.empty())
    {
        const Node* const node = findDeclaration(module.tree, problem.range.begin);
        if (node == nullptr || node->endToken <= node->firstToken)
        {
            return;
        }
        SourceRange range = linesOf({tokens[node->firstToken].range.begin, tokens[node->endToken - 1].range.end});
        // With its documentation, and the empty line behind it.
        while (range.begin > 1)
        {
            const size_t start = text.rfind('\n', range.begin - 2) == std::string_view::npos ? 0 : text.rfind('\n', range.begin - 2) + 1;
            const std::string_view line = text.substr(start, range.begin - start);
            const size_t letter = line.find_first_not_of(" \t");
            if (letter == std::string_view::npos || !line.substr(letter).starts_with("///"))
            {
                break;
            }
            range.begin = static_cast<uint32_t>(start);
        }
        range.end += range.end < text.size() && text[range.end] == '\n' && range.begin > 0 ? 1 : 0;
        replace(std::format("Remove '{}'", unused), range, "");
        insert("Make it 'public'", tokens[node->firstToken].range.begin, "public ");
    }
}

/// What pointers may point to, and who has to clean up.
void FixFinder::addOwnership()
{
    const std::string& message = problem.message;
    if (message.contains("' would keep a pointer to something that it does not own"))
    {
        const size_t type = startOfStatement(first);
        for (size_t i = type; i < first; ++i)
        {
            if (textAt(i) == "str")
            {
                replace("Own the text with 'string'", tokens[i].range, "string");
            }
            else if (kindAt(i) == TokenKind::Star || kindAt(i) == TokenKind::LeftBracket)
            {
                insert("Own it with 'own'", tokens[i].range.begin, "own ");
                break;
            }
        }
        const Node* const around = typeAround(module.tree, problem.range.begin);
        const auto* const structure = around != nullptr ? as<StructDecl>(around) : nullptr;
        if (structure != nullptr && structure->structure == StructKind::Plain)
        {
            const uint32_t word = tokens[structure->name.token - 1].range.begin;
            add(std::format("Make '{}' a 'ref struct'", structure->name.text), {insertAt(word, "ref ")}, true);
        }
    }
    if (message.ends_with("' can point into more than one parameter"))
    {
        if (const FunctionDecl* const function = functionAround(module, problem.range.begin))
        {
            const uint32_t head = endOfHead(module.tree, function);
            for (const Parameter& parameter : function->parameters)
            {
                insert(std::format("It points into '{}'", parameter.name.text), tokens[head - 1].range.end,
                    std::format(" from {}", parameter.name.text));
            }
        }
    }
}

/// What is known to be missing.
void FixFinder::addImportsAndCases()
{
    const auto import = [&](const std::string& name)
    {
        const uint32_t place = placeForImport(module);
        insert(std::format("Import '{}'", name), place, textForImport(module, name));
        fixes.back().isSure = true;
    };
    for (const std::string_view start : {"there is no module named '", "there is nothing named '", "there is no type named '"})
    {
        const std::string missing = between(problem.message, start);
        for (const std::string& name : missing.empty() ? std::vector<std::string>() : workspace.importableModules(path))
        {
            if (name == missing || name.ends_with("." + missing))
            {
                import(name);
            }
        }
    }
    if (const std::string needed = between(problem.hint, "write 'import "); needed.ends_with(';'))
    {
        import(needed.substr(0, needed.size() - 1));
    }
    if (problem.message.starts_with("the import '") && problem.severity == Severity::Warning)
    {
        for (const Node* item : module.tree.items)
        {
            const SourceRange whole{tokens[item->firstToken].range.begin, tokens[item->endToken - 1].range.end};
            const bool isImport = item->kind == NodeKind::ImportDecl || item->kind == NodeKind::HeaderImportDecl;
            if (isImport && whole.begin <= problem.range.begin && problem.range.end <= whole.end)
            {
                replace("Remove the import", {whole.begin, whole.end + (whole.end < text.size() && text[whole.end] == '\n' ? 1 : 0)}, "");
                fixes.back().isSure = true;
            }
        }
    }
    const bool isSwitch = problem.message.starts_with("this 'switch' ");
    if (const auto missing = view.index.missing.find({&module, problem.range.begin}); missing != view.index.missing.end())
    {
        const bool areCases = problem.message.starts_with("this 'switch' has no case for ");
        if (areCases || problem.message.starts_with("the field '"))
        {
            addMissing(module, problem.range.begin, missing->second,
                [&](uint32_t where, const std::string& written)
                {
                    insert(areCases                       ? "Add the missing cases"
                            : missing->second.size() == 1 ? "Add the missing field"
                                                          : "Add the missing fields",
                        where, written);
                    fixes.back().isSure = true;
                });
        }
    }
    if (isSwitch && problem.hint.contains("'else"))
    {
        addMissing(module, problem.range.begin, {"else => {},"},
            [&](uint32_t where, const std::string& written) { insert("Add 'else' for all others", where, written); });
    }
}

std::vector<Fix> FixFinder::find()
{
    addImportsAndCases();
    addWords();
    addVar();
    addConversions();
    addSyntax();
    addNames();
    addNewDeclarations();
    addMethods();
    addMissingMethods();
    addUnused();
    addOwnership();
    return std::move(fixes);
}

/// Tells which changes help, by checking the program with them.
class FixTester
{
public:
    FixTester(Workspace& workspace, const View& view, const Module& module, const std::string& path)
        : workspace(workspace), view(view), module(module), path(path)
    {
    }

    /// With `isLikely`, only the problem itself counts.
    bool helps(const Fix& fix, const Diagnostic& problem, bool isLikely = false)
    {
        std::map<const Module*, std::vector<TextEdit>> byModule;
        for (const TextEdit& edit : fix.edits)
        {
            if (!workspace.canChange(view, *edit.module))
            {
                return false;
            }
            byModule[edit.module].push_back(edit);
        }
        std::map<std::string, std::string> texts;
        for (const auto& [each, edits] : byModule)
        {
            const std::string text = changed(each->file->text(), edits);
            if (text.empty() || text == each->file->text())
            {
                return false;
            }
            texts[each == &module ? path : each->file->path()] = text;
        }
        if (const std::string wanted = withoutNumbers(problem.message); module.hasSyntaxErrors && texts.contains(path))
        {
            // If the parser has found the problem, it can tell alone whether that is gone.
            const std::map<std::string, size_t> before = syntaxErrors(std::string(module.file->text()));
            const std::map<std::string, size_t> now = syntaxErrors(texts.at(path));
            if (const auto known = before.find(wanted); known != before.end())
            {
                const auto left = now.find(wanted);
                return (left == now.end() || left->second < known->second) &&
                    std::ranges::all_of(
                        now, [&](const auto& each) { return before.contains(each.first) && each.second <= before.at(each.first); });
            }
        }
        const bool isWide = fix.isWide || texts.size() > 1 || !texts.contains(path);
        const std::shared_ptr<const View> after = isWide ? workspace.tryTexts(view, texts) : workspace.tryFiles(path, texts);
        if (after == nullptr)
        {
            return false;
        }
        const Counts& before = countsBefore(isWide);
        const Counts now = count(*after, isWide);
        const std::string wanted = withoutNumbers(problem.message);
        const auto numberOf = [](const std::map<std::string, size_t>& counts, const std::string& message)
        {
            const auto found = counts.find(message);
            return found != counts.end() ? found->second : 0;
        };
        const auto& changedKind = problem.severity == Severity::Error ? now.errors : now.warnings;
        const auto& knownKind = problem.severity == Severity::Error ? before.errors : before.warnings;
        if (numberOf(changedKind, wanted) >= numberOf(knownKind, wanted))
        {
            return false;
        }
        const Module* const own = workspace.moduleAt(*after, path);
        if (isLikely)
        {
            return true;
        }
        if (module.hasSyntaxErrors && own != nullptr)
        {

            // Most of the file could not be checked before, so other problems may show up now. They
            // are not the fault of the change unless they are where it is.
            uint32_t first = UINT32_MAX;
            uint32_t last = 0;
            for (const TextEdit& edit : fix.edits)
            {
                first = std::min(first, edit.range.begin);
                last = std::max(last, edit.range.begin + static_cast<uint32_t>(edit.text.size()));
            }
            const uint32_t from = workspace.positionOf(*own->file, first).line;
            const uint32_t to =
                workspace.positionOf(*own->file, std::min<uint32_t>(last, static_cast<uint32_t>(own->file->text().size()))).line;
            return std::ranges::none_of(own->diagnostics.all(),
                [&](const Diagnostic& each)
                {
                    const uint32_t line = workspace.positionOf(*own->file, each.range.begin).line;
                    const std::string message = withoutNumbers(each.message);
                    return each.severity == Severity::Error && from <= line && line <= to &&
                        numberOf(now.errors, message) > numberOf(before.errors, message);
                });
        }
        return std::ranges::all_of(now.errors, [&](const auto& each) { return each.second <= numberOf(before.errors, each.first); });
    }

private:
    struct Counts
    {
        std::map<std::string, size_t> errors;
        std::map<std::string, size_t> warnings;
    };

    Workspace& workspace;
    const View& view;
    const Module& module;
    const std::string& path;
    std::optional<Counts> narrow;
    std::optional<Counts> wide;

    std::map<std::string, size_t> syntaxErrors(const std::string& text) const
    {
        const SourceFile file(path, text);
        Diagnostics found;
        SyntaxTree tree;
        parse(file, found, tree);
        std::map<std::string, size_t> result;
        for (const Diagnostic& each : found.all())
        {
            ++result[withoutNumbers(each.message)];
        }
        return result;
    }

    Counts count(const View& checked, bool isWide)
    {
        Counts result;
        const auto add = [&](const Module& each)
        {
            for (const Diagnostic& diagnostic : each.diagnostics.all())
            {
                ++(diagnostic.severity == Severity::Error ? result.errors : result.warnings)[withoutNumbers(diagnostic.message)];
            }
        };
        const Module* const own = workspace.moduleAt(checked, path);
        if (own != nullptr)
        {
            add(*own);
        }
        for (const Module& each : checked.analysis.set.modules)
        {
            if (isWide && &each != own && !each.isLibrary && !each.isHeader)
            {
                add(each);
            }
        }
        return result;
    }

    const Counts& countsBefore(bool isWide)
    {
        std::optional<Counts>& known = isWide ? wide : narrow;
        if (!known)
        {
            // Read in the same way as with the changes, because that decides what gets reported.
            const std::map<std::string, std::string> same{{path, std::string(module.file->text())}};
            const std::shared_ptr<const View> checked = isWide ? workspace.tryTexts(view, same) : workspace.tryFiles(path, same);
            known = checked != nullptr ? count(*checked, isWide) : Counts{};
        }
        return *known;
    }
};

} // namespace

json::Value Answers::fixes(const std::string& path, EditorPosition from, EditorPosition to)
{
    const std::shared_ptr<const View> view = workspace.viewOf(path);
    const Module* const module = view != nullptr ? workspace.moduleAt(*view, path) : nullptr;
    if (module == nullptr)
    {
        return nullptr;
    }
    const uint32_t begin = workspace.offsetOf(*module->file, from);
    const uint32_t end = workspace.offsetOf(*module->file, to);
    json::Array result;
    std::set<std::string> known;
    FixTester tester(workspace, *view, *module, path);
    // Every test checks the program, so there is a limit for lines that are full of problems.
    constexpr size_t MostTests = 40;
    size_t tests = 0;
    for (const Diagnostic& each : module->diagnostics.all())
    {
        if (each.range.end < begin || each.range.begin > end)
        {
            continue;
        }
        const std::vector<Fix> found = FixFinder(workspace, *view, *module, path, each).find();
        std::vector<const Fix*> good;
        for (const Fix& fix : found)
        {
            if (fix.isSure || (tests++ < MostTests && tester.helps(fix, each)))
            {
                good.push_back(&fix);
            }
        }
        for (size_t i = 0; good.empty() && i < found.size(); ++i)
        {
            if (found[i].isLikely && tester.helps(found[i], each, true))
            {
                good.push_back(&found[i]);
            }
        }
        for (const Fix* const one : good)
        {
            const Fix& fix = *one;
            std::map<std::string, json::Array> changes;
            std::string key = fix.title;
            for (const TextEdit& edit : fix.edits)
            {
                const std::string address = edit.module == module ? addressOf(path) : addressOf(edit.module->file->path());
                changes[address].push_back(
                    json::Object{{"range", rangeOf(*edit.module, edit.range)}, {"newText", json::fixUTF8(edit.text)}});
                key += std::format("\n{} {}", address, edit.range.begin);
            }
            if (!known.insert(key).second)
            {
                continue;
            }
            json::Object all;
            for (auto& [address, edits] : changes)
            {
                all[address] = std::move(edits);
            }
            result.push_back(json::Object{
                {"title", json::fixUTF8(fix.title)}, {"kind", "quickfix"}, {"edit", json::Object{{"changes", std::move(all)}}}});
        }
    }
    return result;
}

} // namespace tempra
