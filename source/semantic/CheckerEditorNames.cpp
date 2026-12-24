#include "semantic/Checker.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

SourceRange Checker::placeOf(std::string_view name, const Module* where)
{
    if (where == nullptr || where->file == nullptr || name.empty())
    {
        return {};
    }
    const std::string_view text = where->file->text();
    const std::less<> isBefore;
    if (isBefore(name.data(), text.data()) || !isBefore(name.data(), text.data() + text.size()))
    {
        return {};
    }
    const auto begin = static_cast<uint32_t>(name.data() - text.data());
    return {begin, begin + static_cast<uint32_t>(name.size())};
}

void Checker::noteUse(SourceRange range, Definition definition)
{
    if (range.begin == range.end ||
        (definition.range.begin == definition.range.end && definition.module != nullptr && !definition.module->isHeader))
    {
        return;
    }
    noted->use(module, range, noted->define(std::move(definition)));
}

void Checker::noteLocal(SourceRange range, const Local& local)
{
    if (noted != nullptr)
    {
        noteUse(range,
            {.kind = local.isParameter ? NameKind::Parameter : NameKind::Local,
                .name = std::string(local.name),
                .module = module,
                .range = local.range,
                .type = local.type,
                .isMutable = local.isMutable});
    }
}

Definition Checker::definitionOf(std::string_view name, const Symbol& symbol, Module* where)
{
    Definition made{.kind = NameKind::Type, .name = std::string(name), .module = where, .range = symbol.range, .type = symbol.type};
    if (!symbol.functions.empty())
    {
        made.kind = NameKind::Function;
        made.function = symbol.functions[0];
        made.type = symbol.functions[0]->type;
    }
    else if (symbol.global != nullptr || symbol.value != nullptr)
    {
        made.kind = NameKind::Global;
        made.type = symbol.global != nullptr ? symbol.global->type : symbol.value->type;
        made.isMutable = symbol.global != nullptr && symbol.global->isMutable;
    }
    else if (symbol.import != nullptr)
    {
        made.kind = NameKind::Module;
        const auto target = where->imports.find(symbol.import);
        made.target = target != where->imports.end() ? target->second : nullptr;
    }
    else if (symbol.generic != nullptr)
    {
        made.generics = symbol.generic->parameters;
    }
    return made;
}

void Checker::noteSymbol(const Name& name, const Symbol& symbol, Module* where)
{
    if (noted != nullptr)
    {
        noteUse(rangeOf(name), definitionOf(name.text, symbol, where));
    }
}

void Checker::noteArgument(const Name& name, const GenericArgument& argument)
{
    if (noted != nullptr)
    {
        noteUse(rangeOf(name),
            {.kind = argument.value != nullptr ? NameKind::ValueParameter : NameKind::TypeParameter,
                .name = std::string(name.text),
                .module = module,
                .range = placeOf(argument.name, module),
                .type = argument.value != nullptr ? argument.value->type : argument.type});
    }
}

Definition Checker::definitionOf(const Function& method)
{
    return {.kind = NameKind::Method,
        .name = std::string(method.name),
        .module = method.module,
        .range = placeOf(method.name, method.module),
        .type = method.type,
        .function = &method};
}

void Checker::noteMethod(const Name& name, const Function& method)
{
    if (noted != nullptr)
    {
        noteUse(rangeOf(name), definitionOf(method));
    }
}

Definition Checker::definitionOf(const Field& field, const TypeInfo& info)
{
    return {.kind = NameKind::Field,
        .name = std::string(field.name),
        .module = info.module,
        .range = placeOf(field.name, info.module),
        .type = field.type};
}

void Checker::noteField(const Name& name, const Field& field, const TypeInfo& info)
{
    if (noted != nullptr)
    {
        noteUse(rangeOf(name), definitionOf(field, info));
    }
}

Definition Checker::definitionOf(const Variant& variant)
{
    const Module* const where = variant.origin->enumeration->module;
    return {.kind = NameKind::Variant,
        .name = std::string(variant.name),
        .module = where,
        .range = placeOf(variant.name, where),
        .type = variant.origin};
}

void Checker::noteVariant(const Name& name, const Variant& variant)
{
    if (noted != nullptr)
    {
        noteUse(rangeOf(name), definitionOf(variant));
    }
}

void Checker::noteBuiltin(const Name& name, NameKind kind, const Type* type)
{
    if (noted != nullptr)
    {
        noteUse(rangeOf(name), {.kind = kind, .name = std::string(name.text), .type = type});
    }
}

bool Checker::isSuggested(const Name& name) const
{
    return noted != nullptr && noted->suggestions.module == module && name && noted->suggestions.place == Suggestions::Place::Nowhere &&
        rangeOf(name).begin == noted->suggestions.offset;
}

void Checker::suggestNames(Suggestions::Place place, const Type* wanted)
{
    Suggestions& suggestions = noted->suggestions;
    suggestions.place = place;
    suggestions.wanted = wanted;
    std::set<std::string_view> seen;
    for (size_t i = body.locals.size(); i-- > 0;)
    {
        const Local& local = *body.locals[i];
        if (local.range.begin != local.range.end && seen.insert(local.name).second)
        {
            suggestions.items.push_back({.kind = NameKind::Local,
                .name = std::string(local.name),
                .module = module,
                .range = local.range,
                .type = local.type,
                .isMutable = local.isMutable});
        }
    }
    const auto addArguments = [&](const GenericArguments& arguments)
    {
        for (const GenericArgument& argument : arguments)
        {
            suggestions.items.push_back({.kind = argument.value != nullptr ? NameKind::ValueParameter : NameKind::TypeParameter,
                .name = std::string(argument.name),
                .module = module,
                .range = placeOf(argument.name, module),
                .type = argument.value != nullptr ? argument.value->type : argument.type});
        }
    };
    if (currentArguments != nullptr)
    {
        addArguments(*currentArguments);
    }
    if (currentType != nullptr)
    {
        addArguments(currentType->arguments);
        suggestions.items.push_back({.kind = NameKind::TypeParameter, .name = "Self", .type = currentType->type});
    }
    suggestSymbols(*module, false);
    suggestSymbols(set.core, true);
    if (module->projects != nullptr)
    {
        suggestSymbols(*module->projects, true);
    }
}

void Checker::suggestSymbols(Module& where, bool onlyPublic)
{
    for (const auto& [name, symbol] : symbolsOf[&where])
    {
        if (!onlyPublic || symbol.access == Access::Public || (symbol.access == Access::Internal && where.package == module->package))
        {
            noted->suggestions.items.push_back(definitionOf(name, symbol, &where));
        }
    }
}

void Checker::suggestMethods(const TypeInfo& info, bool wantsSelf)
{
    for (const auto& [name, methods] : info.methods)
    {
        for (const Function* method : methods)
        {
            if (method->isStatic != wantsSelf && method->kind != FunctionKind::Operator &&
                (method->isRequirement || isVisible(method->access, *info.module)))
            {
                noted->suggestions.items.push_back(definitionOf(*method));
            }
        }
    }
    if (info.type->is(TypeKind::Struct) && info.type->structure->base != nullptr)
    {
        suggestMethods(*info.type->structure->base, wantsSelf);
    }
}

void Checker::suggestVariants(const Type* type)
{
    noted->suggestions.place = Suggestions::Place::Member;
    if (type != nullptr && type->is(TypeKind::Enum))
    {
        resolveEnum(*type->enumeration);
        for (const Variant& variant : type->enumeration->variants)
        {
            noted->suggestions.items.push_back(definitionOf(variant));
        }
    }
}

void Checker::suggestFields(const StructInfo& info, Suggestions::Place place)
{
    noted->suggestions.place = place;
    for (const Field& field : info.fields)
    {
        if (info.isForeign || isVisible(field.access, *info.module))
        {
            noted->suggestions.items.push_back(definitionOf(field, info));
        }
    }
}

void Checker::suggestMembers(const MemberExpr& node)
{
    Suggestions& suggestions = noted->suggestions;
    if (const ModulePath path = asModule(node.base); path.isModule)
    {
        suggestions.place = Suggestions::Place::Member;
        if (path.module != nullptr && path.module->isHeader)
        {
            suggestions.header = path.module;
        }
        else if (path.module != nullptr)
        {
            suggestSymbols(*path.module, true);
        }
        return;
    }
    if (const Type* named = asTypeName(node.base))
    {
        suggestions.place = Suggestions::Place::Member;
        if (const TypeInfo* info = infoOf(named))
        {
            suggestMethods(*info, false);
        }
        suggestVariants(named);
        return;
    }
    const Type* type = settle(checkValue(node.base, nullptr))->type;
    if (type->is(TypeKind::Pointer) || type->is(TypeKind::InterfacePointer))
    {
        type = type->element;
    }
    suggestions.place = Suggestions::Place::Member;
    if (type->is(TypeKind::Struct))
    {
        resolveStruct(*type->structure);
        suggestFields(*type->structure, Suggestions::Place::Member);
    }
    if (const TypeInfo* info = infoOf(type))
    {
        suggestMethods(*info, true);
    }
    const auto add = [&](std::string_view name, const Type* itsType)
    { suggestions.items.push_back({.kind = NameKind::Builtin, .name = std::string(name), .type = itsType}); };
    if (type->isRow() || type->is(TypeKind::Slice))
    {
        add("length", types.usize);
    }
    if (type->is(TypeKind::Slice))
    {
        add("pointer", types.pointer(type->element, type->isMutable, Ownership::Raw));
    }
    for (uint64_t i = 0; type->is(TypeKind::Vector) && i < std::min<uint64_t>(type->length, 4); ++i)
    {
        add(std::string_view("xyzw").substr(i, 1), type->element);
    }
}

} // namespace tempra
