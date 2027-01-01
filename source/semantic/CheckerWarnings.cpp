#include "semantic/Checker.h"

#include <llvm/ADT/StringExtras.h>

#include <algorithm>
#include <format>
#include <set>
#include <span>

namespace tempra
{

namespace
{

/// Whether a token is this name, or a text with it between its braces.
bool says(const Module& item, const Token& token, std::string_view name)
{
    const std::string_view text = item.file->text(token.range);
    if (token.kind == TokenKind::Name)
    {
        return text == name;
    }
    if (token.kind != TokenKind::String && token.kind != TokenKind::RawString)
    {
        return false;
    }
    const auto isInName = [&](size_t place) { return place < text.size() && (llvm::isAlnum(text[place]) || text[place] == '_'); };
    for (size_t place = text.find('{'); (place = text.find(name, place)) != std::string_view::npos; place += name.size())
    {
        if (!isInName(place - 1) && !isInName(place + name.size()))
        {
            return true;
        }
    }
    return false;
}

/// Skips the value of a declaration, which can have others with the same name inside.
std::span<const Token>::iterator afterValue(std::span<const Token> tokens, std::span<const Token>::iterator token)
{
    if (token == tokens.end() || token->kind != TokenKind::Assign)
    {
        return token;
    }
    int depth = 0;
    bool endsWithBlock = false;
    for (; token != tokens.end() && depth >= 0 && (depth > 0 || (token->kind != TokenKind::Semicolon && token->kind != TokenKind::AndAnd)); ++token)
    {
        switch (token->kind)
        {
        case TokenKind::LeftBrace:
            // No ';' follows the block in `val name = call() catch (error) { ... }`.
            endsWithBlock |= depth == 0 && (token - 4)->kind == TokenKind::Catch;
            ++depth;
            break;
        case TokenKind::LeftParen:
        case TokenKind::LeftBracket: ++depth; break;
        case TokenKind::RightBrace:
            if (--depth == 0 && endsWithBlock)
            {
                return token + 1;
            }
            break;
        case TokenKind::RightParen:
        case TokenKind::RightBracket: --depth; break;
        default: break;
        }
    }
    return token;
}

/// The tokens of a file up to its end. Those from inside its texts follow behind that.
std::span<const Token> tokensOf(const Module& item)
{
    const std::span<const Token> all = item.tree.source.tokens;
    return all.first(static_cast<size_t>(std::ranges::find(all, TokenKind::EndOfFile, &Token::kind) - all.begin()));
}

} // namespace

bool Checker::isMentioned(const Module& module, std::string_view name)
{
    const auto& tokens = module.tree.source.tokens;
    for (size_t i = 1; i < tokens.size(); ++i)
    {
        // The end of 'import std.name.other;' does not count.
        if (tokens[i].kind == TokenKind::Dot && module.file->text(tokens[i - 1].range) == name &&
            (i < 2 || (tokens[i - 2].kind != TokenKind::Dot && tokens[i - 2].kind != TokenKind::Import)))
        {
            return true;
        }
    }
    return false;
}

bool Checker::isWatched(const Module& item) const
{
    const bool isOfPackage = item.package != nullptr && !item.package->name.empty();
    return item.file != nullptr && !item.isLibrary && !item.isSample && !isOfPackage;
}

bool Checker::cleansUp(const Type* type)
{
    if (type == nullptr || type->isError())
    {
        return true;
    }
    switch (type->kind)
    {
    case TypeKind::Optional:
    case TypeKind::Result:
    case TypeKind::Array: return cleansUp(type->element);
    case TypeKind::Slice:
    case TypeKind::Pointer: return type->ownership == Ownership::Owned && cleansUp(type->element);
    case TypeKind::InterfacePointer: return type->ownership == Ownership::Owned;
    case TypeKind::Struct:
    {
        const StructInfo& info = *type->structure;
        if (const auto [found, isNew] = cleaningTypes.try_emplace(&info, false); !isNew)
        {
            return found->second; // Also in the middle of its own fields.
        }
        // What every module can use only gives memory back.
        const bool isOfCore = info.module == &set.core;
        return cleaningTypes[&info] = (info.destructor != nullptr && !isOfCore) || info.isCpp || info.isOpen ||
            std::ranges::any_of(info.arguments, [&](const GenericArgument& each) { return each.type != nullptr && cleansUp(each.type); }) ||
            (!isOfCore && std::ranges::any_of(info.fields, [&](const Field& each) { return cleansUp(each.type); }));
    }
    case TypeKind::Enum:
    {
        const EnumInfo& info = *type->enumeration;
        if (const auto [found, isNew] = cleaningTypes.try_emplace(&info, false); !isNew)
        {
            return found->second; // Also in the middle of its own values, as in a tree.
        }
        return cleaningTypes[&info] = info.module != &set.core &&
            std::ranges::any_of(info.variants,
                [&](const Variant& each) { return std::ranges::any_of(each.payload, [&](const Type* inner) { return cleansUp(inner); }); });
    }
    case TypeKind::Parameter: return true;
    default: return false;
    }
}

void Checker::reportUnusedLocals()
{
    for (const auto& [place, named] : namedLocals)
    {
        const auto& [item, begin] = place;
        const std::span<const Token> tokens = tokensOf(*item);
        const auto declared = std::ranges::lower_bound(tokens, begin, {}, [](const Token& token) { return token.range.begin; });
        if (declared == tokens.end() || declared->range.begin != begin)
        {
            continue; // It is inside of a text.
        }
        bool isMentioned = false;
        bool isRead = false;
        int depth = 0;
        for (auto token = afterValue(tokens, declared + 1); token != tokens.end() && depth >= 0 && !isRead; ++token)
        {
            depth += token->kind == TokenKind::LeftBrace ? 1 : token->kind == TokenKind::RightBrace ? -1 : 0;
            if (!says(*item, *token, named.local->name))
            {
                continue;
            }
            if (namedLocals.contains({item, token->range.begin}))
            {
                break; // Another one with the same name, so the first one has ended.
            }
            isMentioned = true;
            isRead = named.local->isAlias || !isAssigned(tokens, static_cast<size_t>(token - tokens.begin()));
        }
        if (isRead || (isMentioned && named.cleansUp))
        {
            continue;
        }
        if (isMentioned)
        {
            item->diagnostics
                .warning(declared->range, std::format("the value of '{}' is never read", named.local->name), "use it, or remove it")
                .explain("unused");
        }
        else if (!named.cleansUp)
        {
            item->diagnostics
                .warning(declared->range, std::format("'{}' is not used", named.local->name), "remove it, or write '_' instead of the name")
                .explain("unused");
        }
    }
}

bool Checker::isAssigned(std::span<const Token> tokens, size_t index)
{
    if (tokens[index].kind != TokenKind::Name)
    {
        return false;
    }
    switch (tokens[std::min(index + 1, tokens.size() - 1)].kind)
    {
    case TokenKind::Assign:
    case TokenKind::PlusAssign:
    case TokenKind::MinusAssign:
    case TokenKind::StarAssign:
    case TokenKind::SlashAssign: break;
    default: return false;
    }
    switch (tokens[index - 1].kind)
    {
    case TokenKind::Semicolon:
    case TokenKind::LeftBrace:
    case TokenKind::RightBrace: return true;
    default: return false; // It may be a field in a literal.
    }
}

void Checker::reportUnusedParameters()
{
    const auto look = [](const Module& item, const List<Parameter>& parameters, const Node* body, const auto& warn)
    {
        const auto& tokens = item.tree.source.tokens;
        for (const Parameter& parameter : parameters)
        {
            if (!parameter.name || parameter.name.text == "_")
            {
                continue;
            }
            bool isUsed = false;
            for (uint32_t i = body->firstToken; i < body->endToken && !isUsed; ++i)
            {
                isUsed = says(item, tokens[i], parameter.name.text);
            }
            if (!isUsed)
            {
                warn(parameter);
            }
        }
    };
    std::set<const FunctionDecl*> seen;
    for (const Function& function : program.functions)
    {
        const FunctionDecl* declaration = function.declaration;
        if (declaration == nullptr || declaration->body == nullptr || function.module == nullptr || !isWatched(*function.module) ||
            !seen.insert(declaration).second)
        {
            continue;
        }
        // What others call decides about the parameters of these.
        const bool isFixed = function.isVirtual || function.isExported || function.kind == FunctionKind::Operator ||
            (function.owner != nullptr && !function.owner->interfaces.empty());
        if (!isFixed)
        {
            look(*function.module, declaration->parameters, declaration->body,
                [&](const Parameter& parameter)
                {
                    function.module->diagnostics
                        .warning(function.module->tree.source.tokens[parameter.name.token].range,
                            std::format("the parameter '{}' is not used", parameter.name.text),
                            "remove it, or write '_' instead of the name")
                        .explain("unused");
                });
        }
    }
}

void Checker::reportUnusedNames()
{
    for (Module& item : set.modules)
    {
        if (!isWatched(item) || item.projects != nullptr)
        {
            continue;
        }
        const auto& tokens = item.tree.source.tokens;
        for (const auto& [name, symbol] : symbolsOf[&item])
        {
            const bool isFunction = !symbol.functions.empty();
            const bool isKept = symbol.import != nullptr || symbol.source != nullptr || symbol.access != Access::File || name == "main" ||
                std::ranges::any_of(symbol.functions, [](const Function* each) { return each->isExported || each->isExtern; });
            if (isKept)
            {
                continue;
            }
            // Each of them is said once where it is declared, and may call itself.
            std::vector<SourceRange> own;
            for (const Function* function : symbol.functions)
            {
                if (function->declaration != nullptr)
                {
                    own.push_back({tokens[function->declaration->firstToken].range.begin, tokens[function->declaration->endToken - 1].range.end});
                }
            }
            if (!isFunction)
            {
                own.push_back(symbol.range);
            }
            const bool isUsed = std::ranges::any_of(tokens,
                [&](const Token& token)
                {
                    return says(item, token, name) &&
                        std::ranges::none_of(own, [&](SourceRange each) { return each.begin <= token.range.begin && token.range.begin < each.end; });
                });
            if (!isUsed)
            {
                item.diagnostics
                    .warning(symbol.range, std::format("nothing in this file uses '{}'", name),
                        "remove it, or make it 'public' so that other files can use it")
                    .explain("unused");
            }
        }
    }
}

void Checker::reportUnusedImports()
{
    for (Module& item : set.modules)
    {
        for (const auto& [name, symbol] : symbolsOf[&item])
        {
            if (symbol.access == Access::Public || !isWatched(item))
            {
                continue;
            }
            const auto isIt = [&](const Token& token) { return token.range.begin != symbol.range.begin && says(item, token, name); };
            if (symbol.source != nullptr ? std::ranges::none_of(item.tree.source.tokens, isIt)
                                         : symbol.import != nullptr && !symbol.isUsed && !isMentioned(item, name))
            {
                item.diagnostics.warning(symbol.range, std::format("the import '{}' is not used", name), "remove it").explain("unused");
            }
        }
    }
}

void Checker::reportWarnings()
{
    // With an error somewhere, the use may just not have been reached.
    if (set.warnings == WarningLevel::None || set.hasErrors())
    {
        return;
    }
    reportUnusedImports();
    reportUnusedLocals();
    if (set.warnings == WarningLevel::All)
    {
        reportUnusedParameters();
        reportUnusedNames();
    }
}

} // namespace tempra
