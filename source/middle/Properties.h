#pragma once

#include "semantic/Ir.h"

#include <functional>
#include <map>
#include <set>

namespace tempra
{

/// What holds for values of a type, once all types are known.
class Properties
{
public:
    /// Makes sure that the parts of a struct or enum are known. Only needed while
    /// the program is still being checked.
    std::function<void(const Type*)> resolve{};

    /// Numbers, characters and bools.
    static bool isScalar(const Type* type);
    /// Whether a parameter gets an address instead of a value.
    static bool isByAddress(const Type* type, PassMode mode);
    /// A borrowed reference that only one can use at a time, and that is lent on
    /// instead of moved. Also if it may be null.
    static bool isLent(const Type* type);
    /// A type that exists to point somewhere, so its results do so too.
    bool isView(const Type* type);
    /// Whether a second value with the same bytes does no harm.
    bool isCopyable(const Type* type);
    /// Whether something happens when a value ends.
    bool needsDrop(const Type* type);
    /// Whether a value may point into memory that belongs to others.
    bool holdsBorrow(const Type* type);
    /// Whether who has a value can put something borrowed into a place that belongs to others,
    /// because a pointer in it leads there.
    bool leadsToKeeper(const Type* type);
    /// Whether the end of a value can do so, in a destructor.
    bool keepsAtEnd(const Type* type);

private:
    /// What is known about types so far. While a type is looked at, it counts as one without
    /// the property, which breaks circles.
    struct Known
    {
        std::map<const Type*, bool> types;
        std::vector<const Type*> without; ///< Found while another type was looked at, so it may depend on that one.
        size_t depth = 0;
    };
    Known copyable;
    Known dropped;
    Known borrowing;
    Known leading;
    Known keeping;

    /// Whether something holds for any part of a type.
    template <typename Test>
    static bool anyPart(const Type* type, Known& known, const Test& test);

    void finish(const Type* type) const;
};

} // namespace tempra
