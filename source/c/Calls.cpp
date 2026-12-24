#include "c/Calls.h"

#include <algorithm>
#include <bit>

namespace tempra
{

bool existsInC(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Integer: return std::has_single_bit(type->bits) && type->bits >= 8 && type->bits <= 128;
    case TypeKind::Float: return !type->isBrain && std::has_single_bit(type->bits) && type->bits >= 16;
    case TypeKind::Bool:
    case TypeKind::Character: return true;
    case TypeKind::Pointer: return !type->isOwned();
    case TypeKind::Function: return type->isRaw();
    case TypeKind::Optional: return type->isNullable() && existsInC(type->element);
    case TypeKind::Enum: return !type->enumeration->hasPayload && type->enumeration->tag != nullptr;
    case TypeKind::Array: return type->length != 0 && existsInC(type->element);
    case TypeKind::Vector:
    {
        const uint64_t bytes = type->length * (type->element->is(TypeKind::Bool) ? 1 : type->element->bits / 8);
        return (bytes == 8 || bytes == 16 || bytes == 32 || bytes == 64) && type->element->bits != 128 &&
            (type->element->is(TypeKind::Bool) || existsInC(type->element));
    }
    case TypeKind::Struct:
    {
        const StructInfo& info = *type->structure;
        if (info.isForeign)
        {
            return !info.nameInC.empty() && !info.isOpaque;
        }
        return (info.isExtern || info.isUnion) && info.destructor == nullptr && !info.fields.empty() &&
            std::ranges::all_of(info.fields, [](const Field& field) { return existsInC(field.type); });
    }
    default: return false;
    }
}

bool holdsPointer(const Type* type)
{
    while (type->is(TypeKind::Array) || type->is(TypeKind::Optional))
    {
        type = type->element;
    }
    return type->is(TypeKind::Pointer) || type->is(TypeKind::Function) ||
        (type->is(TypeKind::Struct) &&
            (type->structure->hidesPointer ||
                std::ranges::any_of(type->structure->fields, [](const Field& field) { return holdsPointer(field.type); })));
}

} // namespace tempra
