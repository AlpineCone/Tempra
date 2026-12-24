#include "semantic/Checker.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

Expr* Checker::place(Expr* expr, SourceRange range)
{
    expr->range = range;
    return expr;
}

uint64_t Checker::padded(uint64_t size, uint64_t alignment)
{
    return (size + alignment - 1) / alignment * alignment;
}

Checker::Layout Checker::layoutOf(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Bool: return {1, 1};
    case TypeKind::Integer:
    case TypeKind::Float:
    case TypeKind::Character:
    {
        // A number of any width has whole bytes, and an alignment that every
        // processor likes.
        const uint64_t size = (type->bits + 7u) / 8u;
        const uint64_t alignment = std::min<uint64_t>(std::bit_ceil(size), 16);
        return {padded(size, alignment), alignment};
    }
    case TypeKind::Function: return {type->isRaw() ? 8u : 16u, 8};
    case TypeKind::InterfacePointer:
    case TypeKind::Slice: return {16, 8};
    case TypeKind::Array:
    {
        const Layout element = layoutOf(type->element);
        // Sizes stop growing here, so they cannot overflow.
        const bool isHuge = element.size != 0 && type->length > hugeSize / element.size;
        return {isHuge ? hugeSize : element.size * type->length, element.alignment};
    }
    case TypeKind::Vector:
    {
        const uint64_t size = std::bit_ceil(type->length * layoutOf(type->element).size);
        return {size, size};
    }
    case TypeKind::Optional:
    {
        if (type->isNullable())
        {
            return layoutOf(type->element);
        }
        const Layout value = layoutOf(type->element);
        return {std::min(padded(value.size + 1, value.alignment), hugeSize), value.alignment};
    }
    case TypeKind::Enum:
    {
        EnumInfo& info = *type->enumeration;
        resolveEnum(info);
        sawUnfinished |= info.state != State::Done;
        if (info.state != State::Done)
        {
            return {1, 1};
        }
        const uint64_t tag = layoutOf(info.tag).size;
        if (!info.hasPayload)
        {
            return {tag, tag};
        }
        Layout data{0, tag};
        for (const Variant& variant : info.variants)
        {
            const Layout layout = layoutOf(variant.payload);
            data.size = std::max(data.size, layout.size);
            data.alignment = std::max(data.alignment, layout.alignment);
        }
        const uint64_t size = padded(padded(tag, data.alignment) + data.size, data.alignment);
        return {std::min(size, hugeSize), data.alignment};
    }
    case TypeKind::Result: return layoutOf(std::vector{type->element, type->failure, types.boolean});
    case TypeKind::Void:
    case TypeKind::Never: return {0, 1};
    case TypeKind::Struct:
    {
        resolveStruct(*type->structure);
        return layoutOf(*type->structure);
    }
    default: return {8, 8};
    }
}

Checker::Layout Checker::layoutOf(StructInfo& info)
{
    if (info.isPlaced)
    {
        return {info.size, info.alignment};
    }
    const bool before = std::exchange(sawUnfinished, info.state != State::Done);
    Layout whole{0, info.alignment};
    for (Field& field : info.fields)
    {
        Layout layout = layoutOf(field.type);
        if (info.isPacked)
        {
            layout.alignment = 1;
        }
        field.offset = info.isUnion ? 0 : std::min(padded(whole.size, layout.alignment), hugeSize);
        whole.size = std::min(std::max(whole.size, field.offset + layout.size), hugeSize);
        whole.alignment = std::max(whole.alignment, layout.alignment);
    }
    whole.size = padded(whole.size, whole.alignment);
    if (!sawUnfinished && structsDone && !info.isAbstract)
    {
        info.isPlaced = true;
        info.size = whole.size;
        info.alignment = whole.alignment;
    }
    sawUnfinished |= before;
    return whole;
}

Checker::Layout Checker::layoutOf(std::span<const Type* const> fields)
{
    Layout result{0, 1};
    for (const Type* field : fields)
    {
        const Layout layout = layoutOf(field);
        result.size = std::min(padded(result.size, layout.alignment) + layout.size, hugeSize);
        result.alignment = std::max(result.alignment, layout.alignment);
    }
    result.size = padded(result.size, result.alignment);
    return result;
}

} // namespace tempra
