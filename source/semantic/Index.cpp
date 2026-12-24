#include "semantic/Index.h"

namespace tempra
{

std::vector<std::string> parametersOf(const Function& function)
{
    std::vector<std::string> result;
    // The memory for an object that a function of C++ makes is nothing to write.
    for (const Local* parameter : std::span(function.parameters).subspan(function.made != nullptr ? 1 : 0))
    {
        const bool showsOwner = parameter->mode == PassMode::Take && !parameter->type->isOwned();
        const char* const mode = parameter->mode == PassMode::Change ? "var " : showsOwner ? "own " : "";
        result.push_back(mode + toString(parameter->type) + (parameter->name.empty() ? "" : " ") + std::string(parameter->name));
    }
    if (function.isVariadic)
    {
        result.emplace_back("...");
    }
    return result;
}

std::string resultOf(const Function& function)
{
    std::string text = std::string(function.isStatic ? "static " : "") + (function.isUnsafe ? "unsafe " : "");
    if (function.kind == FunctionKind::Constructor && function.declaration == nullptr)
    {
        return text;
    }
    if (function.made != nullptr)
    {
        text += function.isFallible ? toString(function.result->failure) + "!" : "";
        return text + "own *" + toString(function.made) + " ";
    }
    return text + (function.type != nullptr ? toString(function.result) : "!" + toString(function.success)) + " ";
}

const Definition* Index::define(Definition definition)
{
    const auto [found, isNew] = known.try_emplace({definition.module, definition.range.begin, definition.name}, nullptr);
    if (isNew)
    {
        found->second = &definitions.emplace_back(std::move(definition));
    }
    return found->second;
}

void Index::use(const Module* module, SourceRange range, const Definition* definition)
{
    // Generic code is checked for all arguments first, and that is what a reader wants to see.
    uses[module].try_emplace(range.begin, NameUse{range, definition});
}

const NameUse* Index::find(const Module* module, uint32_t offset) const
{
    const auto names = uses.find(module);
    if (names == uses.end())
    {
        return nullptr;
    }
    auto next = names->second.upper_bound(offset);
    if (next == names->second.begin())
    {
        return nullptr;
    }
    const NameUse& before = std::prev(next)->second;
    return offset <= before.range.end ? &before : nullptr;
}

} // namespace tempra
