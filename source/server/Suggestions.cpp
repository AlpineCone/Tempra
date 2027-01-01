#include "server/Answers.h"
#include "server/Keywords.h"
#include "server/Methods.h"
#include "syntax/Declarations.h"

#include <llvm/ADT/StringExtras.h>

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <regex>
#include <set>

namespace tempra
{

namespace json = llvm::json;

namespace
{

/// The numbers that the protocol gives to kinds of suggestions.
int suggestionKind(const Definition& item)
{
    switch (item.kind)
    {
    case NameKind::Module: return 9;
    case NameKind::Type:
        return item.type != nullptr && item.type->is(TypeKind::Struct) && item.type->structure->isClass ? 7
            : item.type != nullptr && item.type->is(TypeKind::Enum)                                     ? 13
            : item.type != nullptr && item.type->is(TypeKind::Interface)                                ? 8
                                                                                                        : 22;
    case NameKind::TypeParameter: return 25;
    case NameKind::Function: return 3;
    case NameKind::Builtin: return item.type != nullptr ? 5 : 3;
    case NameKind::Method: return 2;
    case NameKind::Field: return 5;
    case NameKind::Variant: return 20;
    case NameKind::Global: return item.isMutable ? 6 : 21;
    default: return 6;
    }
}

/// The most usual ones first, because an editor shows them in this order.
constexpr std::string_view TypeNames[] = {
    "int32",
    "int64",
    "int16",
    "int8",
    "int128",
    "isize",
    "uint8",
    "uint32",
    "uint64",
    "uint16",
    "uint128",
    "usize",
    "float32",
    "float64",
    "float16",
    "float128",
    "bfloat16",
    "bool",
    "str",
    "char8",
    "char32",
    "char16",
    "void",
    "never",
    "vector",
};

/// The type arguments around a place, such as those of `Map<string, List<`.
struct OpenArguments
{
    size_t depth = 0; ///< How many of them still need a '>'.
    bool isAfterOwn = false; ///< Only a type of functions can follow, if this is a type.
    bool isAfterNew = false;
    bool isAmbiguous = false; ///< Behind a '*' for example, which begins a type as well as a value.
};

/// Built-in functions that have type arguments. Other names of functions could also be compared.
constexpr std::string_view WithTypeArguments[] = {
    "cast", "truncate", "bitCast", "sizeOf", "alignOf", "typeInfo", "typeName", "uninitialized", "vector"};

OpenArguments argumentsAround(std::string_view text, const TokenList& tokens, uint32_t place)
{
    OpenArguments result;
    const auto& all = tokens.tokens;
    size_t next = 0;
    while (next < all.size() && all[next].range.end <= place && all[next].kind != TokenKind::EndOfFile)
    {
        ++next;
    }
    result.isAfterOwn = next > 0 && all[next - 1].kind == TokenKind::Own;
    const size_t last = next > 0 && all[next - 1].kind == TokenKind::Question ? next - 1 : next;
    result.isAfterNew = last > 0 && all[last - 1].kind == TokenKind::New;
    size_t path = next; // Of modules, as in 'time.'.
    while (path > 1 && all[path - 1].kind == TokenKind::Dot && all[path - 2].kind == TokenKind::Name)
    {
        path -= 2;
    }
    constexpr TokenKind Starts[] = {TokenKind::Star, TokenKind::Bang, TokenKind::Var, TokenKind::LeftParen, TokenKind::Comma};
    result.isAmbiguous = path > 0 && std::ranges::contains(Starts, all[path - 1].kind);
    size_t closed = 0;
    while (next-- > 0)
    {
        switch (all[next].kind)
        {
        case TokenKind::Greater: ++closed; break;
        case TokenKind::Less:
        {
            if (closed > 0)
            {
                --closed;
                break;
            }
            if (next == 0 || all[next - 1].kind != TokenKind::Name)
            {
                return result;
            }
            const std::string_view name = text.substr(all[next - 1].range.begin, all[next - 1].range.end - all[next - 1].range.begin);
            if (!llvm::isUpper(name[0]) && !std::ranges::contains(WithTypeArguments, name))
            {
                return result;
            }
            ++result.depth;
            break;
        }
        case TokenKind::Name:
        case TokenKind::Dot:
        case TokenKind::Comma:
        case TokenKind::Question:
        case TokenKind::Star:
        case TokenKind::LeftBracket:
        case TokenKind::RightBracket:
        case TokenKind::Var:
        case TokenKind::Own:
        case TokenKind::Raw:
        case TokenKind::Integer: break;
        default: return result;
        }
    }
    return result;
}

/// What the compiler brings along, and what follows the name. `Type` becomes the
/// type that is wanted where it is written, if that is known.
constexpr std::pair<std::string_view, std::string_view> Builtins[] = {
    {"cast", "<${1:Type}>(${2:value})$0"},
    {"truncate", "<${1:Type}>(${2:value})$0"},
    {"bitCast", "<${1:Type}>(${2:value})$0"},
    {"sizeOf", "<${1:Type}>()$0"},
    {"alignOf", "<${1:Type}>()$0"},
    {"typeInfo", "<${1:Type}>()$0"},
    {"typeName", "<${1:Type}>()$0"},
    {"embed", "(\"${1:path}\")$0"},
    {"compileError", "(\"${1:message}\")$0"},
    {"uninitialized", "<${1:Type}>()$0"},
    {"offset", "(${1:pointer}, ${2:count})$0"},
    {"sliceFrom", "(${1:pointer}, ${2:length})$0"},
    {"volatileRead", "(${1:pointer})$0"},
    {"volatileWrite", "(${1:pointer}, ${2:value})$0"},
    {"expect", "(${1:condition})$0"},
    {"moveOut", "(${1:pointer})$0"},
    {"moveInto", "(${1:pointer}, ${2:value})$0"},
    {"destroy", "(${1:pointer})$0"},
    {"hashOf", "(${1:value})$0"},
    {"panic", "(\"${1:message}\")$0"},
};

constexpr std::pair<std::string_view, std::string_view> Attributes[] = {
    {"align", "@align(16): what the address of a struct is a multiple of"},
    {"escapes", "@escapes: a borrowed parameter that is kept after the call"},
    {"naked", "@naked: a function with only assembly"},
    {"name", "@name(\"text\"): how the linker knows it"},
    {"optionalResult", "@optionalResult: a call may ignore the result"},
    {"section", "@section(\".text\"): where the linker puts it"},
    {"sendable", "@sendable: a function that another thread calls"},
    {"shared", "@shared: a function that several threads call at once"},
    {"stepLimit", "@stepLimit(1000000): how much work a function may do while compiling"},
    {"trapHandler", "@trapHandler: called when a check fails"},
};

/// Characters that the name before the cursor consists of.
bool isPartOfName(char c)
{
    return llvm::isAlnum(c) || c == '_';
}

/// Places for these type arguments, such as `<${1:Key}, ${2:Value}>`.
std::string placesFor(const std::vector<std::string_view>& names)
{
    std::string places;
    for (size_t i = 0; i < names.size(); ++i)
    {
        places += std::format("{}${{{}:{}}}", i == 0 ? "" : ", ", i + 1, names[i]);
    }
    return places.empty() ? places : "<" + places + ">";
}

/// The type arguments that a call has to write, because no parameter tells them.
std::vector<std::string_view> neededArguments(const Function& function)
{
    std::vector<std::string_view> needed;
    if (!function.isTemplate || function.module == nullptr)
    {
        return needed;
    }
    const std::vector<Token>& tokens = function.module->tree.source.tokens;
    for (const GenericParameter& generic : function.declaration->generics)
    {
        const auto tells = [&](const Parameter& parameter)
        {
            for (uint32_t i = parameter.type != nullptr ? parameter.type->firstToken : 0;
                 parameter.type != nullptr && i < parameter.type->endToken; ++i)
            {
                const SourceRange range = tokens[i].range;
                if (function.module->file->text().substr(range.begin, range.end - range.begin) == generic.name.text)
                {
                    return true;
                }
            }
            return false;
        };
        if (std::ranges::none_of(function.declaration->parameters, tells))
        {
            needed.push_back(generic.name.text);
        }
    }
    // They are written from the first one on.
    if (!needed.empty())
    {
        needed.clear();
        for (const GenericParameter& generic : function.declaration->generics)
        {
            needed.push_back(generic.name.text);
        }
    }
    return needed;
}

} // namespace

uint32_t placeForImport(const Module& module)
{
    const std::string_view text = module.file->text();
    uint32_t place = 0;
    for (const Node* item : module.tree.items)
    {
        if (item->kind == NodeKind::ImportDecl || item->kind == NodeKind::HeaderImportDecl)
        {
            place = module.tree.source.tokens[item->endToken - 1].range.end;
        }
    }
    if (place != 0)
    {
        return static_cast<uint32_t>(std::min(text.find('\n', place), text.size() - 1) + 1);
    }
    // After the comment about the file.
    while (text.substr(place).starts_with("//"))
    {
        const size_t end = text.find('\n', place);
        if (end == std::string_view::npos)
        {
            return static_cast<uint32_t>(text.size());
        }
        place = static_cast<uint32_t>(end + 1);
    }
    return place;
}

std::string textForImport(const Module& module, const std::string& name)
{
    const bool hasImports = std::ranges::any_of(
        module.tree.items, [](const Node* item) { return item->kind == NodeKind::ImportDecl || item->kind == NodeKind::HeaderImportDecl; });
    const uint32_t place = placeForImport(module);
    const std::string_view text = module.file->text();
    const std::string before = place > 0 && text[place - 1] != '\n' ? "\n" : "";
    if (hasImports)
    {
        return before + "import " + name + ";\n";
    }
    return (place > 0 ? before + "\n" : "") + "import " + name + ";\n" + (text.substr(place).starts_with("\n") ? "" : "\n");
}

std::string textForImports(const Module& module, const std::vector<std::string>& names)
{
    std::string all;
    for (const std::string& name : names)
    {
        all += (all.empty() ? "" : ";\nimport ") + name;
    }
    return all.empty() ? all : textForImport(module, all);
}

/// What is behind the cursor, which decides how much of a keyword's code is still wanted.
struct Ahead
{
    std::string_view line; ///< The rest of the line, without spaces around it.
    std::string_view next; ///< The next line, without the spaces in front of it.

    /// Whether nothing but closing brackets and the like follows.
    bool isFree() const { return line.find_first_not_of(")];,} ") == std::string_view::npos; }
};

Ahead aheadOf(std::string_view text, size_t place)
{
    const auto withoutSpaces = [](std::string_view part)
    {
        const size_t first = part.find_first_not_of(" \t\r");
        return first == std::string_view::npos ? std::string_view() : part.substr(first, part.find_last_not_of(" \t\r") + 1 - first);
    };
    const size_t end = std::min(text.find('\n', place), text.size());
    std::string_view line = text.substr(place, end - place);
    line = withoutSpaces(line.substr(0, line.find("//")));
    const std::string_view below = end < text.size() ? text.substr(end + 1) : std::string_view();
    return {.line = line, .next = withoutSpaces(below.substr(0, below.find('\n')))};
}

/// What a keyword puts in: its code if there is nothing ahead that would be doubled, or else
/// only its own letters. Nothing if it is no use here.
std::optional<std::string> codeBefore(const Keyword& keyword, const Ahead& ahead)
{
    std::string code(keyword.code);
    // As in 'packed struct' in front of a struct.
    const size_t space = keyword.name.find(' ');
    const std::string_view second = space != std::string_view::npos ? keyword.name.substr(space + 1) : std::string_view();
    const auto begins = [&](std::string_view rest)
    { return !second.empty() && rest.starts_with(second) && (rest.size() == second.size() || !isPartOfName(rest[second.size()])); };
    if (code.starts_with(keyword.name) && (begins(ahead.line) || (ahead.line.empty() && begins(ahead.next))))
    {
        return std::string(keyword.name.substr(0, space));
    }
    if (code.empty())
    {
        return code;
    }
    if (!ahead.isFree())
    {
        return code.starts_with(keyword.name) ? std::optional(std::string(keyword.name)) : std::nullopt;
    }
    if (const size_t block = code.find("\n{"); block != std::string::npos && ahead.line.empty() && ahead.next.starts_with('{'))
    {
        code = code.substr(0, block) + "$0"; // It gets the block that is there.
    }
    if (ahead.line.starts_with(';'))
    {
        for (const std::string_view ending : {std::string_view("$0;"), std::string_view(";$0"), std::string_view(";")})
        {
            if (code.ends_with(ending))
            {
                code = code.substr(0, code.size() - ending.size()) + "$0";
                break;
            }
        }
    }
    return code;
}

/// The value that somebody writes a cast next to, such as `count` in `cast count + 1`.
struct ValueNextTo
{
    uint32_t begin = 0;
    uint32_t end = 0; ///< Of the first value, with its fields and calls.
    uint32_t endOfAll = 0; ///< Of everything that is computed with it.
    bool isBefore = false; ///< Whether the value comes first.
};

constexpr std::array<std::string_view, 3> CastNames{"cast", "truncate", "bitCast"};

static bool isCastName(std::string_view name)
{
    return std::ranges::contains(CastNames, name);
}

static bool isOpeningBracket(TokenKind kind)
{
    return kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket || kind == TokenKind::LeftBrace;
}

static bool isClosingBracket(TokenKind kind)
{
    return kind == TokenKind::RightParen || kind == TokenKind::RightBracket || kind == TokenKind::RightBrace;
}

/// Behind the bracket that closes the one at `from`, or 0.
static size_t behindBrackets(const std::vector<Token>& all, size_t from)
{
    int depth = 0;
    for (; from < all.size() && all[from].kind != TokenKind::EndOfFile; ++from)
    {
        depth += isOpeningBracket(all[from].kind) ? 1 : isClosingBracket(all[from].kind) ? -1 : 0;
        if (depth == 0)
        {
            return from + 1;
        }
    }
    return 0;
}

/// Whether a value can stand behind this.
static bool mayPrecedeValue(TokenKind kind)
{
    constexpr TokenKind Kinds[] = {TokenKind::Assign, TokenKind::PlusAssign, TokenKind::MinusAssign, TokenKind::StarAssign,
        TokenKind::SlashAssign, TokenKind::PercentAssign, TokenKind::Return, TokenKind::LeftParen, TokenKind::LeftBracket,
        TokenKind::Comma, TokenKind::Arrow, TokenKind::Plus, TokenKind::Minus, TokenKind::Star, TokenKind::Slash, TokenKind::Percent,
        TokenKind::EqualEqual, TokenKind::NotEqual, TokenKind::Less, TokenKind::LessEqual, TokenKind::Greater, TokenKind::GreaterEqual,
        TokenKind::QuestionQuestion, TokenKind::AndAnd, TokenKind::OrOr, TokenKind::Amp, TokenKind::Pipe, TokenKind::Caret,
        TokenKind::Range, TokenKind::RangeInclusive, TokenKind::Else};
    return std::ranges::contains(Kinds, kind);
}

/// The value right behind a word such as `cast`, or right in front of it.
static std::optional<ValueNextTo> valueNextTo(std::string_view text, const std::vector<Token>& all, uint32_t begin, uint32_t end)
{
    size_t next = 0;
    while (all[next].kind != TokenKind::EndOfFile && all[next].range.begin < end)
    {
        ++next;
    }
    size_t word = next;
    while (word > 0 && all[word - 1].range.end > begin)
    {
        --word;
    }
    if (word == 0)
    {
        return std::nullopt;
    }
    const bool isWhole = isCastName(text.substr(begin, end - begin));
    const auto isApart = [&](uint32_t from, uint32_t to)
    { return text.substr(from, to - from).find_first_not_of(" \t") != std::string_view::npos; };
    if (!mayPrecedeValue(all[word - 1].kind))
    {
        // Such as in `count cast`.
        size_t first = word;
        while (true)
        {
            const TokenKind kind = first > 0 ? all[first - 1].kind : TokenKind::EndOfFile;
            if (kind == TokenKind::RightParen || kind == TokenKind::RightBracket)
            {
                size_t open = first - 1;
                while (open > 0 && behindBrackets(all, open) != first)
                {
                    --open;
                }
                first = open;
                const TokenKind before = first > 0 ? all[first - 1].kind : TokenKind::EndOfFile;
                if (before == TokenKind::Name || before == TokenKind::RightParen || before == TokenKind::RightBracket)
                {
                    continue; // The arguments of a call.
                }
            }
            else if (kind == TokenKind::Name || kind == TokenKind::Integer || kind == TokenKind::Float ||
                kind == TokenKind::Character || kind == TokenKind::This)
            {
                --first;
            }
            else
            {
                return std::nullopt;
            }
            if (first == 0 || all[first - 1].kind != TokenKind::Dot)
            {
                break;
            }
            --first;
        }
        if (first == 0 || !mayPrecedeValue(all[first - 1].kind) || isApart(all[word - 1].range.end, begin))
        {
            return std::nullopt;
        }
        return ValueNextTo{all[first].range.begin, all[word - 1].range.end, all[word - 1].range.end, true};
    }
    size_t i = next;
    // While somebody still writes a name, these are a part of `count - 1` or `count(1)`.
    const bool isUnclear = all[i].kind == TokenKind::Minus || all[i].kind == TokenKind::Star || all[i].kind == TokenKind::Amp ||
        all[i].kind == TokenKind::LeftParen;
    if ((isUnclear && !isWhole) || isApart(end, all[i].range.begin))
    {
        return std::nullopt;
    }
    ValueNextTo result{.begin = all[i].range.begin};
    while (all[i].kind == TokenKind::Minus || all[i].kind == TokenKind::Star || all[i].kind == TokenKind::Amp)
    {
        ++i;
    }
    switch (all[i].kind)
    {
    case TokenKind::Name:
    case TokenKind::Integer:
    case TokenKind::Float:
    case TokenKind::Character:
    case TokenKind::This: ++i; break;
    case TokenKind::LeftParen: i = behindBrackets(all, i); break;
    default: return std::nullopt;
    }
    while (i > 0)
    {
        if (all[i].kind == TokenKind::Dot && all[i + 1].kind == TokenKind::Name)
        {
            i += 2;
        }
        else if (all[i].kind == TokenKind::LeftParen || all[i].kind == TokenKind::LeftBracket)
        {
            i = behindBrackets(all, i);
        }
        else
        {
            break;
        }
    }
    if (i == 0)
    {
        return std::nullopt; // A bracket is never closed.
    }
    result.end = result.endOfAll = all[i - 1].range.end;
    while (all[i].kind != TokenKind::EndOfFile && all[i].kind != TokenKind::Semicolon && all[i].kind != TokenKind::Comma &&
        all[i].kind != TokenKind::LeftBrace && !isClosingBracket(all[i].kind))
    {
        i = isOpeningBracket(all[i].kind) ? behindBrackets(all, i) : i + 1;
        if (i == 0)
        {
            break;
        }
        result.endOfAll = all[i - 1].range.end;
    }
    return result;
}

/// Text for a snippet, in which some characters would mean something else.
static std::string escaped(std::string code)
{
    for (size_t i = code.find_first_of("$\\}"); i != std::string::npos; i = code.find_first_of("$\\}", i + 2))
    {
        code.insert(i, "\\");
    }
    return code;
}

json::Array Answers::castsOf(const std::string& path, uint32_t begin, uint32_t end)
{
    json::Array items;
    const SourceFile file(path, workspace.textOf(path).value_or(""));
    std::string text(file.text());
    // Somebody can write the word right in front of a name, as in 'castcount'.
    const bool isJoined = end < text.size() && isPartOfName(text[end]);
    if (isJoined)
    {
        text.insert(end, " ");
    }
    Diagnostics ignored;
    const SourceFile parted(path, text);
    const TokenList tokens = lex(parted, ignored);
    const std::optional<ValueNextTo> value = valueNextTo(text, tokens.tokens, begin, end);
    if (!value)
    {
        return items;
    }
    // Both the word and the value are replaced.
    const uint32_t start = std::min(begin, value->begin);
    const auto tried = [&](const std::string& written, uint32_t endOfValue, bool withSuggestions)
    {
        return workspace.tryText(path, text.substr(0, start) + written + text.substr(std::max(end, endOfValue)),
            withSuggestions ? std::optional(start) : std::nullopt);
    };
    const auto errorsOf = [&](const std::string& written, uint32_t endOfValue)
    {
        const std::shared_ptr<const View> view = tried(written, endOfValue, false);
        const Module* const module = view != nullptr ? workspace.moduleAt(*view, path) : nullptr;
        return module != nullptr ? std::ranges::count(module->diagnostics.all(), Severity::Error, &Diagnostic::severity) : INT64_MAX;
    };
    const auto valueUntil = [&](uint32_t endOfValue)
    {
        const std::string written = text.substr(value->begin, endOfValue - value->begin);
        // The cast has parentheses of its own.
        const bool isWrapped = written.starts_with('(') && written.find(')') == written.size() - 1;
        return isWrapped ? written.substr(1, written.size() - 2) : written;
    };
    // What is wanted in the place of the value, or of all that is computed with it.
    std::string type;
    uint32_t chosen = value->end;
    std::vector<uint32_t> ends{value->end};
    if (value->endOfAll != value->end)
    {
        ends.push_back(value->endOfAll);
    }
    const int64_t errorsBefore = errorsOf(valueUntil(value->end), value->end);
    int64_t fewest = INT64_MAX;
    for (const uint32_t each : ends)
    {
        const std::shared_ptr<const View> view = tried("tempraName", each, true);
        const Module* const module = view != nullptr ? workspace.moduleAt(*view, path) : nullptr;
        const Type* wanted = view != nullptr ? view->index.suggestions.wanted : nullptr;
        if (wanted != nullptr && wanted->is(TypeKind::Optional))
        {
            wanted = wanted->element;
        }
        if (module == nullptr || wanted == nullptr ||
            !(wanted->isNumber() || wanted->is(TypeKind::Character) || wanted->is(TypeKind::Enum)))
        {
            continue;
        }
        const std::string name = SignatureWriter(*module).typeOf(wanted);
        const int64_t errors = errorsOf("cast<" + name + ">(" + valueUntil(each) + ")", each);
        if (errors < fewest)
        {
            fewest = errors;
            type = name;
            chosen = each;
        }
        if (errors < errorsBefore)
        {
            break; // This part was wrong.
        }
    }
    if (value->isBefore && type.empty())
    {
        return items; // This may be a type, and the word a name.
    }
    const auto at = [&](uint32_t offset)
    { return positionToJson(workspace.positionOf(file, offset - (isJoined && offset > end ? 1 : 0))); };
    const uint32_t from = value->isBefore ? value->begin : end;
    const uint32_t to = value->isBefore ? begin : chosen;
    for (const std::string_view name : CastNames)
    {
        const std::string written = valueUntil(chosen);
        json::Array edits{json::Object{{"range", json::Object{{"start", at(from)}, {"end", at(to)}}}, {"newText", ""}}};
        items.push_back(json::Object{{"label", std::string(name)}, {"kind", 3}, {"sortText", std::format("0{}", items.size())},
            {"detail", json::fixUTF8(written)}, {"insertTextFormat", 2},
            {"insertText",
                json::fixUTF8(std::format("{}<{}>({})$0", name, type.empty() ? "${1:Type}" : escaped(type), escaped(written)))},
            {"additionalTextEdits", std::move(edits)}});
    }
    return items;
}

json::Array Answers::methodsToOverride(
    const std::string& path, const SourceFile& file, const TokenList& tokens, uint32_t begin, uint32_t end)
{
    json::Array items;
    const std::string_view text = file.text();
    const auto& all = tokens.tokens;
    size_t word = 0; // The one behind 'override'.
    while (word < all.size() && all[word].range.end <= begin && all[word].kind != TokenKind::EndOfFile)
    {
        ++word;
    }
    const Ahead ahead = aheadOf(text, end);
    if (word == 0 || all[word - 1].kind != TokenKind::Override || !(ahead.line.empty() || ahead.line.starts_with('}')))
    {
        return items;
    }
    const uint32_t place = all[word - 1].range.begin;
    size_t first = word - 1;
    bool hasAccess = false;
    while (first > 0 && (all[first - 1].kind == TokenKind::Public || all[first - 1].kind == TokenKind::Protected ||
                            all[first - 1].kind == TokenKind::Internal))
    {
        hasAccess = true;
        --first;
    }
    // Without the words that are there, the class can be read.
    const uint32_t start = all[first].range.begin;
    const std::string changed = std::string(text.substr(0, start)) + std::string(text.substr(end));
    const std::shared_ptr<const View> view = workspace.tryText(path, changed, std::nullopt);
    const Module* const module = view != nullptr ? workspace.moduleAt(*view, path) : nullptr;
    const Node* const around = module != nullptr ? typeAround(module->tree, start) : nullptr;
    const TypeInfo* const info = around != nullptr ? findType(view->analysis.program, *module, around) : nullptr;
    if (info == nullptr || info->type == nullptr || !info->type->is(TypeKind::Struct))
    {
        return items;
    }
    // In a `public` block, the word is not written again.
    hasAccess = hasAccess || std::ranges::any_of(module->tree.accessBlocks, [&](const AccessBlock& block) {
        const auto& read = module->tree.source.tokens;
        return read[block.firstToken].range.begin < start && start < read[block.endToken - 1].range.end;
    });
    suggestedMethods = {view, {}};
    const auto editAt = [&](uint32_t where, const std::string& written)
    {
        const json::Object there = positionToJson(workspace.positionOf(file, where));
        return json::Object{{"range", json::Object{{"start", json::Object(there)}, {"end", json::Object(there)}}}, {"newText", written}};
    };
    for (const Function* const method : overridableMethods(*info->type->structure))
    {
        SignatureWriter writer(*module);
        const std::string signature = writer.signatureOf(*method);
        const bool isComputed = method->kind == FunctionKind::Computed;
        const bool hasBlock = ahead.next.starts_with('{');
        const char* const body = isComputed ? " => $0;" : hasBlock ? "$0" : "\n{\n    $0\n}";
        const SourceRange name = method->module->tree.source.tokens[method->declaration->name.token].range;
        suggestedMethods.items.push_back({.kind = NameKind::Method,
            .name = std::string(method->name),
            .module = method->module,
            .range = name,
            .type = method->type,
            .function = method});
        json::Object made{{"label", std::string(method->name)}, {"kind", isComputed ? 10 : 2},
            {"detail", json::fixUTF8((method->isPure ? "abstract " : "") + signature)}, {"sortText", std::format("0{:04}", items.size())},
            {"insertTextFormat", 2}, {"insertText", json::fixUTF8(escaped(signature) + body)},
            {"data", -static_cast<int64_t>(suggestedMethods.items.size())}};
        json::Array edits;
        if (const std::string imports = textForImports(*module, writer.imports()); !imports.empty())
        {
            edits.push_back(editAt(placeForImport(*module), imports));
        }
        if (const std::string access = accessBefore(method->access); !hasAccess && !access.empty())
        {
            edits.push_back(editAt(place, access));
        }
        if (!edits.empty())
        {
            made["additionalTextEdits"] = std::move(edits);
        }
        items.push_back(std::move(made));
    }
    return items;
}

json::Value Answers::suggestions(const std::string& path, EditorPosition position, bool isAfterSpace)
{
    const std::optional<std::string> text = workspace.textOf(path);
    if (!text)
    {
        return nullptr;
    }
    const SourceFile file(path, *text);
    const uint32_t cursor = workspace.offsetOf(file, position);
    uint32_t begin = cursor;
    while (begin > 0 && isPartOfName((*text)[begin - 1]))
    {
        --begin;
    }
    uint32_t end = cursor;
    while (end < text->size() && isPartOfName((*text)[end]))
    {
        ++end;
    }
    json::Array items;
    const auto answer = [&] { return json::Object{{"isIncomplete", false}, {"items", std::move(items)}}; };
    if (begin < text->size() && llvm::isDigit((*text)[begin]) && begin < cursor)
    {
        return answer();
    }

    // Imports and attributes are only words.
    const std::string_view before = std::string_view(*text).substr(0, begin);
    const std::string_view line = before.substr(before.rfind('\n') + 1);
    const std::string_view start = line.substr(std::min(line.find_first_not_of(' '), line.size()));
    if (isAfterSpace && !start.ends_with("override "))
    {
        return answer();
    }
    if (start.ends_with('@'))
    {
        for (const auto& [name, about] : Attributes)
        {
            items.push_back(json::Object{{"label", std::string(name)}, {"kind", 14}, {"detail", std::string(about)}});
        }
        return answer();
    }
    std::string_view imported = start;
    for (const std::string_view word : {"public ", "internal ", "unsafe "})
    {
        imported.remove_prefix(imported.starts_with(word) ? word.size() : 0);
    }
    if (const size_t brace = imported.find('{'); imported.starts_with("import ") && brace != std::string_view::npos)
    {
        // The names of the module, which the line has without its braces.
        const size_t from = static_cast<size_t>(imported.data() - text->data()) + brace;
        const size_t to = std::min({text->find('\n', from), text->find(';', from), text->size()});
        const std::string changed = text->substr(0, from) + ";" + text->substr(text->substr(to, 1) == ";" ? to + 1 : to);
        const std::shared_ptr<const View> view = workspace.tryText(path, changed, std::nullopt);
        const Module* const module = view != nullptr ? workspace.moduleAt(*view, path) : nullptr;
        for (const auto& [node, target] : module != nullptr ? module->imports : decltype(module->imports)())
        {
            const bool isHere = target != nullptr && target->file != nullptr && !target->isHeader &&
                module->tree.source.tokens[node->endToken - 1].range.begin == from;
            for (const Node* item : isHere ? target->tree.items : List<Node*>())
            {
                const Modifiers* const modifiers = modifiersOf(item);
                const std::string_view name = nameOf(item).text;
                const bool isVisible = modifiers != nullptr && !name.empty() && item->kind != NodeKind::ImportDecl &&
                    (modifiers->access == Access::Public || (modifiers->access == Access::Internal && target->package == module->package));
                const std::string_view written = imported.substr(brace);
                const bool isKnown = std::ranges::any_of(items, [&](const json::Value& each)
                    { return each.getAsObject()->getString("label") == llvm::StringRef(name); });
                if (isVisible && !isKnown && !std::regex_search(std::string(written), std::regex(std::format("\\b{}\\b", name))))
                {
                    const int kind = item->kind == NodeKind::FunctionDecl ? 3 : item->kind == NodeKind::GlobalDecl ? 21 : 22;
                    items.push_back(json::Object{{"label", std::string(name)}, {"kind", kind}});
                }
            }
        }
        return answer();
    }
    if (imported.starts_with("import ") && !imported.contains(" as ") && !imported.contains('"'))
    {
        const std::string_view written = imported.substr(imported.find_last_of(' ') + 1);
        std::set<std::string> names;
        for (const std::string& name : workspace.importableModules(path))
        {
            if (name.starts_with(written))
            {
                names.insert(name.substr(written.size(), name.find('.', written.size()) - written.size()));
            }
        }
        for (const std::string& name : names)
        {
            items.push_back(json::Object{{"label", name}, {"kind", 9}, {"sortText", (name == "std" ? "0" : "1") + name}});
        }
        if (written.empty() && !imported.contains('.'))
        {
            items.push_back(json::Object{{"label", "c \"header.h\""}, {"kind", 14}, {"sortText", "0"}, {"detail", "a C header"},
                {"insertTextFormat", 2}, {"insertText", "c \"${1:header.h}\" as ${2:name};"}});
        }
        return answer();
    }

    const SourceFile now(path, *text);
    Diagnostics ignored;
    const TokenList tokens = lex(now, ignored);
    if (std::ranges::any_of(tokens.comments, [&](SourceRange range) { return range.begin < begin && begin <= range.end; }))
    {
        return answer();
    }
    // Values can stand inside of a text, such as "{name}".
    const bool isInText =
        std::ranges::any_of(tokens.tokens, [&](const Token& token) { return token.range.begin < begin && begin < token.range.end; });
    if (!isInText)
    {
        items = methodsToOverride(path, now, tokens, begin, end);
        // Somebody who types letters may also mean the type of the result.
        if (isAfterSpace || (!items.empty() && begin == cursor))
        {
            return answer();
        }
    }
    bool hasCasts = false;
    if (!isInText && begin < cursor && items.empty())
    {
        const std::string_view typed = std::string_view(*text).substr(begin, cursor - begin);
        if (std::ranges::any_of(CastNames, [&](std::string_view name) { return name.starts_with(typed); }))
        {
            items = castsOf(path, begin, cursor);
            hasCasts = !items.empty();
        }
    }
    KeywordsHere here = isInText ? KeywordsHere{} : keywordsAt(*text, tokens, begin);
    const OpenArguments around = isInText ? OpenArguments{} : argumentsAround(*text, tokens, begin);
    if (around.isAfterNew || (around.depth > 0 && !here.wantsTypes))
    {
        here = {};
        here.wantsTypes = true;
    }
    const Ahead ahead = aheadOf(*text, end);
    const auto addKeywords = [&]
    {
        for (size_t i = 0; i < here.keywords.size(); ++i)
        {
            const Keyword& keyword = here.keywords[i];
            if (keyword.name == "main" && text->contains(" main("))
            {
                continue;
            }
            const std::optional<std::string> code = codeBefore(keyword, ahead);
            if (!code)
            {
                continue;
            }
            json::Object made{
                {"label", std::string(keyword.name)}, {"kind", 14}, {"sortText", std::format("{}{:02}", here.prefersKeywords ? 1 : 3, i)}};
            if (!keyword.about.empty())
            {
                made["detail"] = std::string(keyword.about);
            }
            if (keyword.name == "override" && !code->empty() && *code != keyword.name)
            {
                made["command"] = json::Object{{"title", "Methods"}, {"command", "editor.action.triggerSuggest"}};
            }
            if (!code->empty())
            {
                made["insertTextFormat"] = 2;
                made["insertText"] = *code;
            }
            items.push_back(std::move(made));
        }
    };
    if (here.isNewName)
    {
        addKeywords();
        return answer();
    }

    // The checker tells what fits a name that is written here. What follows it
    // may be missing yet, so there are a few ways to complete the line.
    constexpr std::string_view placeholder = "tempraName";
    const size_t lineEnd = std::min(text->find('\n', end), text->size());
    const bool isLast = std::string_view(*text).substr(end, lineEnd - end).find_first_not_of(" \r") == std::string_view::npos;
    std::shared_ptr<const View> view;
    struct Ending
    {
        std::string text;
        std::string later = {}; ///< Stands at `place`.
        size_t place = 0;
    };
    std::vector<Ending> endings;
    if (around.depth > 0)
    {
        // What is behind the cursor may close them already.
        size_t closed = 0;
        size_t behind = end;
        for (; behind < lineEnd && ((*text)[behind] == '>' || (*text)[behind] == ' '); ++behind)
        {
            closed += (*text)[behind] == '>' ? 1 : 0;
        }
        const bool isRestMissing =
            closed > 0 && std::string_view(*text).substr(behind, lineEnd - behind).find_first_not_of(" \r") == std::string_view::npos;
        const std::string closing =
            (around.isAfterOwn ? "()" : "") + std::string(around.depth > closed ? around.depth - closed : 0, '>');
        for (const std::string_view rest : {" tempraOther;", "();", "(0);", ""})
        {
            if (isRestMissing)
            {
                endings.push_back({closing, std::string(rest), behind});
            }
            else if (isLast || (closed == 0 && rest.ends_with(';')) || rest.empty())
            {
                endings.push_back({closing + std::string(rest)});
            }
        }
        if (closed > 0 && behind < lineEnd && std::string_view(";,)").contains((*text)[behind]))
        {
            endings.push_back({closing, "()", behind});
        }
    }
    const size_t certain = endings.size();
    for (const std::string_view rest : {"();", " tempraOther;", "", " = 0"})
    {
        if (isLast || rest.empty() || rest == " = 0")
        {
            endings.push_back({std::string(rest)});
        }
    }
    if (around.isAfterOwn)
    {
        endings.push_back({"()"});
        endings.push_back({"() tempraOther;"});
    }
    const bool isAmbiguous = around.isAmbiguous && around.depth == 0;
    const size_t usual = endings.size();
    endings.push_back({"", ";", lineEnd});
    endings.push_back({" + 0", ";", lineEnd});
    endings.push_back({" = 0", ";", lineEnd});
    bool wasType = false;
    for (size_t i = 0; i < endings.size(); ++i)
    {
        if (wasType && i < usual)
        {
            continue; // Those that make a value are what is left to try.
        }
        const Ending& ending = endings[i];
        const size_t laterPlace = std::max<size_t>(ending.place, end);
        const std::string changed = text->substr(0, begin) + std::string(placeholder) + ending.text + text->substr(end, laterPlace - end) +
            ending.later + text->substr(laterPlace);
        const std::shared_ptr<const View> tried = workspace.tryText(path, changed, begin);
        const Suggestions::Place place = tried != nullptr ? tried->index.suggestions.place : Suggestions::Place::Nowhere;
        const bool isFound = place != Suggestions::Place::Nowhere;
        // A value can have a type in it, but a type has no values.
        if (view == nullptr || (isFound && !(wasType && place == Suggestions::Place::Type)))
        {
            view = tried;
        }
        wasType = wasType || place == Suggestions::Place::Type;
        const bool isEnough = i >= certain && !(isAmbiguous && place == Suggestions::Place::Type);
        if (isFound && (isEnough || (around.depth > 0 && place == Suggestions::Place::Type)))
        {
            break;
        }
    }
    here.wantsTypes = here.wantsTypes || (isAmbiguous && wasType);
    if (view == nullptr)
    {
        addKeywords();
        return answer();
    }
    const Suggestions& found = view->index.suggestions;
    const bool isValue = found.place == Suggestions::Place::Value;
    const Suggestions::Place wantedPlace = around.isAfterNew && isValue ? Suggestions::Place::Type : found.place;
    const Module* const module = workspace.moduleAt(*view, path);
    suggested = {view, found.items};
    if (found.header != nullptr)
    {
        for (Headers::Listed& each : view->analysis.headers->list(*found.header))
        {
            using Kind = Headers::Listed::Kind;
            // C and C++ keep such names for themselves.
            const bool isInner =
                each.name.starts_with("__") || (each.name.size() > 1 && each.name[0] == '_' && llvm::isUpper(each.name[1]));
            if (!isInner || (*text)[begin] == '_')
            {
                const NameKind kind = each.kind == Kind::Function ? NameKind::Function
                    : each.kind == Kind::Type                     ? NameKind::Type
                    : each.kind == Kind::Scope                    ? NameKind::Module
                                                                  : NameKind::Global;
                suggested.items.push_back(
                    {.kind = kind, .name = std::move(each.name), .module = found.header, .isMutable = each.kind == Kind::Variable});
            }
        }
    }
    // The values of an enum that is wanted here.
    const Type* wanted = found.wanted != nullptr && found.wanted->is(TypeKind::Optional) ? found.wanted->element : found.wanted;
    const bool wantsVariant = wantedPlace == Suggestions::Place::Value && wanted != nullptr && wanted->is(TypeKind::Enum);
    for (size_t i = 0; wantsVariant && i < wanted->enumeration->variants.size(); ++i)
    {
        const Variant& variant = wanted->enumeration->variants[i];
        json::Object made{{"label", std::format(".{}", variant.name)}, {"kind", 20}, {"sortText", std::format("0{:04}", i)}};
        const char* const ending = here.isPattern && ahead.isFree() ? " => $0," : "$0";
        std::string data;
        for (size_t k = 0; k < variant.payload.size() && !ahead.line.starts_with('('); ++k)
        {
            const auto& parameters = variant.origin->enumeration->variants[variant.originIndex].declaration->payload;
            data += std::format("{}${{{}:{}}}", k == 0 ? "(" : ", ", k + 1, k < parameters.size() ? parameters[k].name.text : "value");
        }
        made["insertTextFormat"] = 2;
        made["insertText"] = std::format(".{}{}{}", variant.name, data.empty() ? "" : data + ")", ending);
        items.push_back(std::move(made));
    }
    if (here.isPattern && wantsVariant)
    {
        addKeywords();
        return answer();
    }
    const bool isAfterDot = begin > 0 && (*text)[begin - 1] == '.';
    const bool isCalled = end < text->size() && (*text)[end] == '(';
    const bool hasArguments = end < text->size() && (*text)[end] == '<';
    std::set<std::string> seen;
    // Whether a module is in front of the dot, and not a value.
    const NameUse* const owner = isAfterDot && module != nullptr && begin > 1 ? view->index.find(module, begin - 2) : nullptr;
    const bool isOfModule = owner != nullptr && owner->definition->kind == NameKind::Module;
    // Fields that have their value already.
    if (wantedPlace == Suggestions::Place::Field)
    {
        int depth = 0;
        for (size_t i = tokens.tokens.size(); i-- > 0;)
        {
            const Token& token = tokens.tokens[i];
            if (token.range.end > begin)
            {
                continue;
            }
            const bool isClosed =
                token.kind == TokenKind::RightBrace || token.kind == TokenKind::RightParen || token.kind == TokenKind::RightBracket;
            const bool isOpened =
                token.kind == TokenKind::LeftBrace || token.kind == TokenKind::LeftParen || token.kind == TokenKind::LeftBracket;
            depth += isClosed ? 1 : isOpened ? -1 : 0;
            if (depth < 0)
            {
                break;
            }
            if (depth == 0 && token.kind == TokenKind::Name && tokens.tokens[i + 1].kind == TokenKind::Assign)
            {
                seen.emplace(text->substr(token.range.begin, token.range.end - token.range.begin));
            }
        }
    }
    for (size_t i = 0; i < suggested.items.size(); ++i)
    {
        const Definition& item = suggested.items[i];
        if (item.name.empty() || item.name.starts_with(placeholder) || item.name == "tempraOther" || !seen.insert(item.name).second)
        {
            continue;
        }
        const bool isType = item.kind == NameKind::Type || item.kind == NameKind::TypeParameter || item.kind == NameKind::Module;
        if (wantedPlace == Suggestions::Place::Type && !isType)
        {
            continue;
        }
        json::Object made{{"label", item.name}, {"kind", suggestionKind(item)}, {"data", static_cast<int64_t>(i)}};
        const bool hasValue = item.kind != NameKind::Type && item.kind != NameKind::Module && item.kind != NameKind::Function &&
            item.kind != NameKind::Method;
        if (item.type != nullptr && hasValue && !item.type->isError())
        {
            made["detail"] = json::fixUTF8(toString(item.type));
        }
        const Function* const function = item.function;
        if (function != nullptr && function->declaration != nullptr && function->kind == FunctionKind::Computed)
        {
            made["kind"] = 10;
            made["detail"] = json::fixUTF8(toString(function->result));
        }
        else if (function != nullptr && function->declaration != nullptr && !isCalled && !hasArguments)
        {
            const auto isWritten = [](const Parameter& parameter) { return !parameter.isVariadic && parameter.defaultValue == nullptr; };
            // The value in front of the dot is the first argument of an extension function.
            const bool hasReceiver = function->isExtension && isAfterDot && found.header == nullptr && !isOfModule;
            const bool needsMore = std::ranges::any_of(function->declaration->parameters.subspan(hasReceiver ? 1 : 0), isWritten);
            made["insertTextFormat"] = 2;
            const std::string places = placesFor(neededArguments(*function));
            made["insertText"] = item.name + places + (!needsMore ? (places.empty() ? "()" : "()$0") : "($0)");
            if (needsMore)
            {
                made["command"] = json::Object{{"title", "Parameters"}, {"command", "editor.action.triggerParameterHints"}};
            }
        }
        if (!item.generics.empty() && !hasArguments)
        {
            std::vector<std::string_view> names;
            for (const GenericParameter& generic : item.generics)
            {
                names.push_back(generic.name.text);
            }
            made["insertTextFormat"] = 2;
            made["insertText"] = item.name + placesFor(names) + "$0";
        }
        if (wantedPlace == Suggestions::Place::Field)
        {
            made["insertText"] = item.name + (ahead.line.starts_with('=') ? "" : " = ");
        }
        // What is close to the cursor, and what fits, comes first.
        const bool fits = found.wanted != nullptr && item.type != nullptr &&
            (item.type == found.wanted || (isCallable(item.type) && item.type->element == found.wanted));
        const bool isLocal = item.kind == NameKind::Local || item.kind == NameKind::Parameter || item.kind == NameKind::Field;
        const bool isOwn = item.module == module;
        const bool isImported =
            item.kind == NameKind::Module || item.kind == NameKind::TypeParameter; // The rest is always there, and rarely meant.
        const bool isInModule = item.kind == NameKind::Module && wantedPlace == Suggestions::Place::Type; // Types come first there.
        made["sortText"] = std::format("{}{}", fits ? 0 : isLocal ? 1 : isInModule ? 8 : isOwn ? 2 : isImported ? 4 : 7, item.name);
        items.push_back(std::move(made));
    }
    if (isAfterDot || wantedPlace == Suggestions::Place::Member || wantedPlace == Suggestions::Place::Field)
    {
        return answer();
    }

    if (isInText && wantedPlace == Suggestions::Place::Nowhere)
    {
        return answer();
    }
    addKeywords();
    if (wantedPlace == Suggestions::Place::Value && !here.isPattern)
    {
        for (const auto& [name, code] : Builtins)
        {
            if (hasCasts && isCastName(name))
            {
                continue;
            }
            suggested.items.push_back({.kind = NameKind::Builtin, .name = std::string(name)});
            json::Object made{{"label", std::string(name)}, {"kind", 3}, {"sortText", std::format("6{}", name)},
                {"data", static_cast<int64_t>(suggested.items.size() - 1)}};
            if (!isCalled && !hasArguments)
            {
                std::string places(code);
                const size_t type = places.find("Type");
                const bool isConversion = name == "cast" || name == "truncate" || name == "bitCast" || name == "uninitialized";
                if (isConversion && found.wanted != nullptr && !found.wanted->isError() && !found.wanted->is(TypeKind::Void))
                {
                    places.replace(type, 4, json::fixUTF8(toString(found.wanted)));
                }
                made["insertTextFormat"] = 2;
                made["insertText"] = std::string(name) + places;
            }
            items.push_back(std::move(made));
        }
    }
    if (wantedPlace == Suggestions::Place::Type || here.wantsTypes || start.ends_with('<'))
    {
        for (size_t i = 0; i < std::size(TypeNames); ++i)
        {
            const std::string_view name = TypeNames[i];
            suggested.items.push_back({.kind = NameKind::Type, .name = std::string(name), .type = view->analysis.program.types.find(name)});
            json::Object made{{"label", std::string(name)}, {"kind", 22}, {"sortText", std::format("5{:02}", i)},
                {"data", static_cast<int64_t>(suggested.items.size() - 1)}};
            if (name == "vector" && !hasArguments)
            {
                made["insertTextFormat"] = 2;
                made["insertText"] = "vector<${1:float32}, ${2:4}>$0";
            }
            items.push_back(std::move(made));
        }
    }
    // Modules that are not imported yet.
    if (module != nullptr && wantedPlace != Suggestions::Place::Nowhere)
    {
        const uint32_t place = placeForImport(*module);
        for (const std::string& name : place <= begin ? workspace.importableModules(path) : std::vector<std::string>())
        {
            const std::string shortName = name.substr(name.rfind('.') + 1);
            if (seen.insert(shortName).second)
            {
                const json::Object there = positionToJson(workspace.positionOf(file, place));
                json::Array edits{json::Object{{"range", json::Object{{"start", json::Object(there)}, {"end", json::Object(there)}}},
                    {"newText", textForImport(*module, name)}}};
                items.push_back(json::Object{{"label", shortName}, {"kind", 9}, {"detail", "import " + name}, {"sortText", "8" + shortName},
                    {"additionalTextEdits", std::move(edits)}});
            }
        }
    }
    return answer();
}

json::Value Answers::details(json::Object item)
{
    int64_t index = item.getInteger("data").value_or(INT64_MAX);
    const SuggestedView& from = index < 0 ? suggestedMethods : suggested;
    index = index < 0 ? -(index + 1) : index;
    if (from.view != nullptr && index < static_cast<int64_t>(from.items.size()))
    {
        const Definition& definition = from.items[static_cast<size_t>(index)];
        if (item.getString("label") == llvm::StringRef(definition.name))
        {
            const Explanation made = describe(*from.view, definition);
            item["documentation"] = markdown(made.text);
            item["links"] = rememberLinks(from.view, made);
        }
    }
    return item;
}

} // namespace tempra
