#include "semantic/Types.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <utility>

namespace tempra
{

uint32_t exponentBitsOf(const Type* type)
{
    constexpr std::pair<uint32_t, uint32_t> known[] = {{8, 4}, {16, 5}, {32, 8}, {64, 11}, {128, 15}};
    if (type->isBrain)
    {
        return 8;
    }
    for (size_t i = 1; i < std::size(known); ++i)
    {
        const auto [lowBits, lowExponent] = known[i - 1];
        const auto [highBits, highExponent] = known[i];
        if (type->bits <= highBits)
        {
            return lowExponent + (type->bits - lowBits) * (highExponent - lowExponent) / (highBits - lowBits);
        }
    }
    return known[std::size(known) - 1].second;
}

TypeTable::TypeTable()
{
    error = arena.create<Type>(Type{.kind = TypeKind::Error, .name = "<error>"});
    typeType = arena.create<Type>(Type{.kind = TypeKind::Type, .name = "Type"});
    voidType = builtin("void", {.kind = TypeKind::Void});
    never = builtin("never", {.kind = TypeKind::Never});
    boolean = builtin("bool", {.kind = TypeKind::Bool, .bits = 1});
    isize = builtin("isize", {.kind = TypeKind::Integer, .bits = 64, .isSigned = true, .isPointerSized = true});
    usize = builtin("usize", {.kind = TypeKind::Integer, .bits = 64, .isPointerSized = true});
    builtin("bfloat16", {.kind = TypeKind::Float, .bits = 16, .isBrain = true});
    char8 = builtin("char8", {.kind = TypeKind::Character, .bits = 8});
    builtin("char16", {.kind = TypeKind::Character, .bits = 16});
    char32 = builtin("char32", {.kind = TypeKind::Character, .bits = 32});
    int32 = find("int32");
    int64 = find("int64");
    float64 = find("float64");
    text = slice(char8, false);
    builtins.emplace("str", text);
}

void TypeTable::shortenAddresses()
{
    for (const Type* type : {usize, isize})
    {
        const_cast<Type*>(type)->bits = 32;
    }
}

const Type* TypeTable::builtin(std::string_view name, Type type) const
{
    type.name = name;
    const Type* made = arena.create<Type>(type);
    builtins.emplace(name, made);
    return made;
}

const Type* TypeTable::find(std::string_view name) const
{
    if (const auto found = builtins.find(name); found != builtins.end())
    {
        return found->second;
    }
    // Numbers have any width, so each of those types is made when it is used.
    const bool isUnsigned = name.starts_with("uint");
    const bool isFloat = name.starts_with("float");
    const std::string_view digits = name.substr(isFloat ? 5 : isUnsigned ? 4 : std::min<size_t>(3, name.size()));
    if ((!isFloat && !isUnsigned && !name.starts_with("int")) || digits.empty() || digits[0] == '0')
    {
        return nullptr;
    }
    uint32_t bits = 0;
    const auto [end, problem] = std::from_chars(digits.data(), digits.data() + digits.size(), bits);
    if (problem != std::errc{} || end != digits.data() + digits.size())
    {
        return nullptr;
    }
    if (isFloat ? bits < SmallestFloatBits || bits > LargestFloatBits : bits > LargestIntegerBits)
    {
        return nullptr;
    }
    const std::span<const char> kept = arena.copy(std::vector<char>(name.begin(), name.end()));
    return builtin({kept.data(), kept.size()},
        {.kind = isFloat ? TypeKind::Float : TypeKind::Integer, .bits = static_cast<uint16_t>(bits), .isSigned = !isFloat && !isUnsigned});
}

const Type* TypeTable::integer(uint32_t bits, bool isSigned) const
{
    return find(std::format("{}{}", isSigned ? "int" : "uint", bits));
}

const Type* TypeTable::unique(TypeKind kind, bool isMutable, Ownership ownership, const Type* element, uint64_t length)
{
    if (element->isError())
    {
        return element;
    }
    const Type*& type = compound[{kind, isMutable, ownership, element, length}];
    if (type == nullptr)
    {
        type = arena.create<Type>(Type{.kind = kind, .isMutable = isMutable, .ownership = ownership, .element = element, .length = length});
    }
    return type;
}

const Type* TypeTable::pointer(const Type* target, bool isMutable, Ownership ownership)
{
    return unique(TypeKind::Pointer, isMutable || ownership == Ownership::Owned, ownership, target, 0);
}

const Type* TypeTable::slice(const Type* element, bool isMutable, Ownership ownership)
{
    return unique(TypeKind::Slice, isMutable || ownership == Ownership::Owned, ownership, element, 0);
}

const Type* TypeTable::array(const Type* element, uint64_t length)
{
    return unique(TypeKind::Array, false, Ownership::Borrowed, element, length);
}

const Type* TypeTable::vector(const Type* element, uint64_t length)
{
    return unique(TypeKind::Vector, false, Ownership::Borrowed, element, length);
}

const Type* TypeTable::optional(const Type* value)
{
    return unique(TypeKind::Optional, false, Ownership::Borrowed, value, 0);
}

const Type* TypeTable::interfacePointer(const Type* interface, bool isMutable, Ownership ownership)
{
    return unique(TypeKind::InterfacePointer, isMutable || ownership == Ownership::Owned, ownership, interface, 0);
}

const Type* TypeTable::withOwnership(const Type* type, Ownership ownership)
{
    return type->is(TypeKind::Function)
        ? function(type->element, {type->parameters.begin(), type->parameters.end()}, {type->modes.begin(), type->modes.end()}, ownership,
              type->isOfWindows)
        : unique(type->kind, type->isMutable || ownership == Ownership::Owned, ownership, type->element, type->length);
}

const Type* TypeTable::function(
    const Type* result, const std::vector<const Type*>& parameters, const std::vector<PassMode>& wantedModes, Ownership ownership,
    bool isOfWindows)
{
    if (result->isError())
    {
        return result;
    }
    for (const Type* parameter : parameters)
    {
        if (parameter->isError())
        {
            return parameter;
        }
    }
    // Numbers are copied in any case.
    std::vector<PassMode> modes(wantedModes);
    for (size_t i = 0; i < modes.size(); ++i)
    {
        const bool isPlain = parameters[i]->isNumber() || parameters[i]->is(TypeKind::Character) || parameters[i]->is(TypeKind::Bool);
        modes[i] = isPlain && modes[i] == PassMode::Take ? PassMode::Read : modes[i];
    }
    const Type*& type = functions[{result, parameters, modes, ownership, isOfWindows}];
    if (type == nullptr)
    {
        type = arena.create<Type>(Type{.kind = TypeKind::Function,
            .ownership = ownership,
            .element = result,
            .parameters = arena.copy(parameters),
            .modes = arena.copy(modes),
            .isOfWindows = isOfWindows});
    }
    return type;
}

const Type* TypeTable::result(const Type* value, const Type* failure)
{
    if (value->isError() || failure->isError())
    {
        return error;
    }
    const Type*& type = results[{value, failure}];
    if (type == nullptr)
    {
        type = arena.create<Type>(Type{.kind = TypeKind::Result, .element = value, .failure = failure});
    }
    return type;
}

const Type* TypeTable::enumeration(std::string_view name, EnumInfo* info)
{
    return arena.create<Type>(Type{.kind = TypeKind::Enum, .enumeration = info, .name = name});
}

const Type* TypeTable::interface(std::string_view name, TypeInfo* info)
{
    return arena.create<Type>(Type{.kind = TypeKind::Interface, .info = info, .name = name});
}

const Type* TypeTable::parameter(std::string_view name, TypeInfo* info)
{
    return arena.create<Type>(Type{.kind = TypeKind::Parameter, .info = info, .name = name});
}

const Type* TypeTable::structure(std::string_view name, StructInfo* info)
{
    return arena.create<Type>(Type{.kind = TypeKind::Struct, .structure = info, .name = name});
}

std::string toString(const Type* type)
{
    // A function type inside a prefix needs parentheses, or the prefix would
    // belong to its result.
    const auto inner = [&]
    {
        const std::string text = toString(type->element);
        return type->element->is(TypeKind::Function) ? std::format("({})", text) : text;
    };
    const std::string_view owner = type->isOwned() ? "own " : type->isRaw() ? "raw " : "";
    const std::string_view change = type->isMutable && !type->isOwned() ? "var " : "";
    switch (type->kind)
    {
    case TypeKind::Pointer:
    case TypeKind::InterfacePointer: return std::format("{}*{}{}", owner, change, inner());
    case TypeKind::Slice:
        if (!type->isMutable && !type->isRaw() && type->element->is(TypeKind::Character) && type->element->bits == 8)
        {
            return "str";
        }
        return std::format("{}[]{}{}", owner, change, inner());
    case TypeKind::Array: return type->length >= UnknownLength ? "[?]" + inner() : std::format("[{}]{}", type->length, inner());
    case TypeKind::Vector:
        return std::format("vector<{}, {}>", toString(type->element), type->length >= UnknownLength ? "?" : std::to_string(type->length));
    case TypeKind::Optional: return "?" + inner();
    case TypeKind::Result: return std::format("{}!{}", type->failure->name, inner());
    case TypeKind::Function:
    {
        std::string text = toString(type->element) + "(";
        for (size_t i = 0; i < type->parameters.size(); ++i)
        {
            text += i == 0 ? "" : ", ";
            const bool isWritten = type->modes[i] != PassMode::Take || !type->parameters[i]->isOwned();
            text += type->modes[i] == PassMode::Change ? "var " : type->modes[i] == PassMode::Take && isWritten ? "own " : "";
            text += toString(type->parameters[i]);
        }
        text += type->isOfWindows && type->isRaw() ? ") of Windows" : ")";
        return owner.empty() ? text : std::format("{}({})", owner, text);
    }
    default: return std::string(type->name);
    }
}

std::string withArticle(const Type* type)
{
    const std::string name = toString(type);
    return (std::string_view("aeioAEIO").contains(name[0]) ? "an " : "a ") + name;
}

} // namespace tempra
