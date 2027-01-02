#include "semantic/Layout.h"

#include <algorithm>
#include <array>
#include <bit>
#include <numeric>
#include <utility>
#include <vector>

namespace tempra
{

Layout Layouts::of(const Type* type)
{
    const uint64_t address = types.addressSize();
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
        const uint64_t whole = std::bit_ceil(size);
        const uint64_t alignment = whole == 8 ? types.alignmentOfEight : std::min<uint64_t>(whole, 16);
        return {padded(size, alignment), alignment};
    }
    case TypeKind::Function: return {type->isRaw() ? address : 2 * address, address};
    case TypeKind::InterfacePointer:
    case TypeKind::Slice: return {2 * address, address};
    case TypeKind::Array:
    {
        const Layout element = of(type->element);
        const bool isHuge = element.size != 0 && type->length > largest / element.size;
        return {isHuge ? largest : element.size * type->length, element.alignment};
    }
    case TypeKind::Vector:
    {
        const uint64_t size = std::bit_ceil(type->length * of(type->element).size);
        return {size, size};
    }
    case TypeKind::Optional:
    {
        const Layout value = of(type->element);
        if (type->isNullable())
        {
            return value;
        }
        return {std::min(padded(value.size + 1, value.alignment), largest), value.alignment};
    }
    case TypeKind::Enum:
    {
        const EnumInfo& info = *type->enumeration;
        if (resolve)
        {
            resolve(type);
        }
        sawUnfinished |= info.state != State::Done;
        if (info.state != State::Done)
        {
            return {1, 1};
        }
        const Layout tag = of(info.tag);
        if (!info.hasPayload)
        {
            return tag;
        }
        Layout data{0, tag.alignment};
        for (const Variant& variant : info.variants)
        {
            uint64_t unused = 0;
            const Layout layout = ofRow(variant.payload, 0, unused);
            data.size = std::max(data.size, layout.size);
            data.alignment = std::max(data.alignment, layout.alignment);
        }
        const uint64_t size = padded(padded(tag.size, data.alignment) + data.size, data.alignment);
        return {std::min(size, largest), data.alignment};
    }
    case TypeKind::Result:
    {
        uint64_t unused = 0;
        const Layout parts = ofRow(std::array{type->element, type->failure}, 0, unused);
        return {std::min(padded(parts.size + 1, parts.alignment), largest), parts.alignment};
    }
    case TypeKind::Void:
    case TypeKind::Never: return {0, 1};
    case TypeKind::Struct:
        if (resolve)
        {
            resolve(type);
        }
        return of(*type->structure);
    default: return {address, address};
    }
}

Layout Layouts::of(StructInfo& info)
{
    if (info.isPlaced)
    {
        return {info.size, info.alignment};
    }
    const bool before = std::exchange(sawUnfinished, info.state != State::Done);
    Layout whole{0, info.alignment};
    if (hasHeader(info))
    {
        // The address of the class table, in front of the fields.
        const uint64_t header = types.addressSize();
        whole = {header, std::max(info.alignment, header)};
    }
    if (info.base != nullptr)
    {
        // The object starts with one of the base class.
        const Layout base = of(*info.base);
        whole = {std::max(whole.size, base.size), std::max(whole.alignment, base.alignment)};
        for (size_t i = 0; i < std::min(info.inheritedFields, info.base->fields.size()); ++i)
        {
            info.fields[i].offset = info.base->fields[i].offset;
        }
    }
    std::vector<Layout> layouts;
    for (const Field& field : info.fields)
    {
        layouts.push_back(of(field.type));
        layouts.back().alignment = info.isPacked ? 1 : layouts.back().alignment;
    }
    std::vector<size_t> order(info.fields.size() - info.inheritedFields);
    std::iota(order.begin(), order.end(), info.inheritedFields);
    if (!info.isExtern && !info.isForeign && !info.isPacked && !info.isUnion)
    {
        // The largest alignment first, which leaves no unused space in between.
        std::ranges::stable_sort(order, std::greater(), [&](size_t i) { return layouts[i].alignment; });
    }
    for (const size_t i : order)
    {
        Field& field = info.fields[i];
        field.offset = info.isUnion ? 0 : std::min(padded(whole.size, layouts[i].alignment), largest);
        whole.size = std::min(std::max(whole.size, field.offset + layouts[i].size), largest);
        whole.alignment = std::max(whole.alignment, layouts[i].alignment);
    }
    whole.size = padded(whole.size, whole.alignment);
    if (!sawUnfinished && isComplete && !info.isAbstract)
    {
        info.isPlaced = true;
        info.size = whole.size;
        info.alignment = whole.alignment;
    }
    sawUnfinished |= before;
    return whole;
}

Layout Layouts::ofRow(std::span<const Type* const> parts, size_t index, uint64_t& offset)
{
    Layout result;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const Layout layout = of(parts[i]);
        const uint64_t start = padded(result.size, layout.alignment);
        offset = i == index ? start : offset;
        result.size = std::min(start + layout.size, largest);
        result.alignment = std::max(result.alignment, layout.alignment);
    }
    return result;
}

uint64_t Layouts::dataOffset(const Type* enumeration, uint32_t variant, uint32_t index)
{
    uint64_t offset = 0;
    ofRow(enumeration->enumeration->variants[variant].payload, index, offset);
    return padded(of(enumeration->enumeration->tag).size, of(enumeration).alignment) + offset;
}

uint64_t Layouts::resultOffset(const Type* result, size_t part)
{
    uint64_t offset = 0;
    const Layout parts = ofRow(std::array{result->element, result->failure}, part, offset);
    return part == 2 ? parts.size : offset;
}

} // namespace tempra
