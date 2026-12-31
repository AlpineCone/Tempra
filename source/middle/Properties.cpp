#include "middle/Properties.h"

#include "semantic/Layout.h"
#include "semantic/Module.h"

#include <algorithm>

namespace tempra
{

namespace
{

bool promises(const Type* parameter, std::string_view interface)
{
    return std::ranges::any_of(
        parameter->info->interfaces, [&](const TypeInfo* each) { return each->name == interface && each->module->isLibrary; });
}

} // namespace

template <typename Test>
bool Properties::anyPart(const Type* type, Known& known, const Test& test)
{
    if (const auto [found, isNew] = known.types.try_emplace(type, false); !isNew)
    {
        return found->second;
    }
    ++known.depth;
    bool result = false;
    switch (type->kind)
    {
    case TypeKind::Array: result = type->length != 0 && test(type->element); break;
    case TypeKind::Optional: result = test(type->element); break;
    case TypeKind::Result: result = test(type->element) || test(type->failure); break;
    case TypeKind::Struct:
        result = std::ranges::any_of(type->structure->fields, [&](const Field& field) { return !field.isShared && test(field.type); });
        break;
    case TypeKind::Enum:
        result = std::ranges::any_of(
            type->enumeration->variants, [&](const Variant& variant) { return std::ranges::any_of(variant.payload, test); });
        break;
    default: break;
    }
    known.types[type] = result;
    if (!result)
    {
        known.without.push_back(type);
    }
    if (--known.depth == 0)
    {
        if (result)
        {
            // Types that contain each other: those without the property may have met this one
            // before it was known to have it. They are looked at again when somebody asks.
            for (const Type* each : known.without)
            {
                known.types.erase(each);
            }
        }
        known.without.clear();
    }
    return result;
}

void Properties::finish(const Type* type) const
{
    if (resolve && (type->is(TypeKind::Struct) || type->is(TypeKind::Enum)))
    {
        resolve(type);
    }
}

bool Properties::isScalar(const Type* type)
{
    return type->isNumber() || type->is(TypeKind::Character) || type->is(TypeKind::Bool);
}

bool Properties::isByAddress(const Type* type, PassMode mode)
{
    if (mode != PassMode::Read)
    {
        return mode == PassMode::Change;
    }
    if (type->isReference() || type->isNullable())
    {
        // An owned pointer that is only read can come from a generic function. It stays with the caller.
        return (type->isNullable() ? type->element : type)->isOwned();
    }
    return !isScalar(type);
}

bool Properties::isLent(const Type* type)
{
    if (type->isNullable())
    {
        type = type->element;
    }
    return type->isReference() && type->ownership == Ownership::Borrowed && (type->isMutable || type->is(TypeKind::Function));
}

bool Properties::isView(const Type* type)
{
    return (type->is(TypeKind::Struct) && type->structure->isRef) || (type->is(TypeKind::Enum) && holdsBorrow(type));
}

bool Properties::isCopyable(const Type* type)
{
    finish(type);
    switch (type->kind)
    {
    case TypeKind::Parameter: return promises(type, "Copyable");
    case TypeKind::Pointer:
    case TypeKind::Slice:
    case TypeKind::InterfacePointer: return type->isRaw() || (!type->isOwned() && !type->isMutable);
    case TypeKind::Function: return type->isRaw();
    case TypeKind::Interface: return false;
    case TypeKind::Struct:
        if (type->structure->isClass || type->structure->destructor != nullptr)
        {
            return false;
        }
        break;
    default: break;
    }
    return !anyPart(type, copyable, [this](const Type* part) { return !isCopyable(part); });
}

bool Properties::needsDrop(const Type* type)
{
    finish(type);
    switch (type->kind)
    {
    case TypeKind::Parameter: return !promises(type, "Copyable");
    case TypeKind::Pointer:
    case TypeKind::Slice:
    case TypeKind::InterfacePointer:
    case TypeKind::Function: return type->isOwned();
    case TypeKind::Interface: return true;
    case TypeKind::Struct:
        if (type->structure->destructor != nullptr || Layouts::hasHeader(*type->structure))
        {
            return true;
        }
        break;
    default: break;
    }
    return anyPart(type, dropped, [this](const Type* part) { return needsDrop(part); });
}

bool Properties::holdsBorrow(const Type* type)
{
    finish(type);
    switch (type->kind)
    {
    case TypeKind::Pointer:
    case TypeKind::Slice:
    case TypeKind::InterfacePointer:
    case TypeKind::Function:
        return type->ownership == Ownership::Borrowed || (type->isOwned() && !type->is(TypeKind::Function) && holdsBorrow(type->element));
    case TypeKind::Struct:
        return type->structure->isRef ||
            std::ranges::any_of(type->structure->arguments,
                [this](const GenericArgument& argument) { return argument.type != nullptr && holdsBorrow(argument.type); });
    default: return anyPart(type, borrowing, [this](const Type* part) { return holdsBorrow(part); });
    }
}

bool Properties::leadsToKeeper(const Type* type)
{
    finish(type);
    switch (type->kind)
    {
    case TypeKind::Pointer:
    case TypeKind::Slice:
        return type->isOwned() ? leadsToKeeper(type->element)
                               : type->ownership == Ownership::Borrowed && type->isMutable && holdsBorrow(type->element);
    // Neither a method of an interface nor a short function may keep what it gets.
    case TypeKind::InterfacePointer:
    case TypeKind::Interface:
    case TypeKind::Function: return false;
    case TypeKind::Struct:
        if (std::ranges::any_of(type->structure->arguments,
                [this](const GenericArgument& argument) { return argument.type != nullptr && leadsToKeeper(argument.type); }))
        {
            return true;
        }
        break;
    default: break;
    }
    return anyPart(type, leading, [this](const Type* part) { return leadsToKeeper(part); });
}

bool Properties::keepsAtEnd(const Type* type)
{
    finish(type);
    switch (type->kind)
    {
    case TypeKind::Pointer:
    case TypeKind::Slice: return type->isOwned() && keepsAtEnd(type->element);
    case TypeKind::Struct:
        if ((type->structure->destructor != nullptr && leadsToKeeper(type)) ||
            std::ranges::any_of(type->structure->arguments,
                [this](const GenericArgument& argument) { return argument.type != nullptr && keepsAtEnd(argument.type); }))
        {
            return true;
        }
        break;
    default: break;
    }
    return anyPart(type, keeping, [this](const Type* part) { return keepsAtEnd(part); });
}

} // namespace tempra
