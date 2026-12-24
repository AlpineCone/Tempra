#pragma once

#include "semantic/Ir.h"

#include <cstdint>
#include <functional>
#include <span>

namespace tempra
{

struct Layout
{
    uint64_t size = 0;
    uint64_t alignment = 1;
};

/// Where everything is in memory. Machine code, the interpreter and the checker
/// all ask here, so they cannot disagree.
class Layouts
{
public:
    /// Sizes stop growing here, so they cannot overflow.
    static constexpr uint64_t largest = uint64_t{1} << 60;
    /// The address of the class table, in front of the fields.
    static constexpr uint64_t headerSize = 8;

    /// Makes sure that the parts of a struct or enum are known. Only needed while
    /// the program is still being checked.
    std::function<void(const Type*)> resolve{};
    /// Whether all types are known, so that the layout of structs can be kept.
    bool isComplete = true;
    /// Set when a layout was asked for before all fields were known.
    bool sawUnfinished = false;

    Layout of(const Type* type);
    Layout of(StructInfo& info);

    /// Behind the value of an optional is a bool, unless the value is a reference.
    uint64_t flagOffset(const Type* optional) { return of(optional->element).size; }

    /// Whether objects of a class know their class.
    static bool hasHeader(const StructInfo& info) { return info.isClass && !info.isForeign && (info.isOpen || info.base != nullptr); }

    /// Of value `index` of a variant. The tag is at the start.
    uint64_t dataOffset(const Type* enumeration, uint32_t variant, uint32_t index);

    /// Results have the value, the error and a bool that is true for an error.
    uint64_t resultOffset(const Type* result, size_t part);

    static uint64_t padded(uint64_t size, uint64_t alignment) { return (size + alignment - 1) / alignment * alignment; }

private:
    /// Of values in a row, and where number `index` of them starts.
    Layout ofRow(std::span<const Type* const> parts, size_t index, uint64_t& offset);
};

} // namespace tempra
