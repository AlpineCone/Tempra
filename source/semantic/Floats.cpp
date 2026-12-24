#include "semantic/Floats.h"

#include <algorithm>

namespace tempra
{

using llvm::APFloat;

bool hasFormat(const Type* type)
{
    return type->bits == 16 || type->bits == 32 || type->bits == 64 || type->bits == 128;
}

const llvm::fltSemantics& semanticsOf(const Type* type)
{
    if (type->isBrain)
    {
        return APFloat::BFloat();
    }
    if (type->bits == 16)
    {
        return APFloat::IEEEhalf();
    }
    if (type->bits == 32)
    {
        return APFloat::IEEEsingle();
    }
    // The product of two fractions, and the exponent, must fit twice, so that
    // rounding a second time changes nothing.
    return type->bits <= 32 || type->bits == 64 ? APFloat::IEEEdouble() : APFloat::IEEEquad();
}

uint32_t fractionBitsOf(const Type* type)
{
    return type->bits - 1u - exponentBitsOf(type);
}

APFloat roundedTo(const Type* type, APFloat value)
{
    constexpr auto nearest = APFloat::rmNearestTiesToEven;
    bool lost = false;
    if (!hasFormat(type) && value.isFiniteNonZero())
    {
        value.convert(APFloat::IEEEquad(), nearest, &lost);
        const int largest = (1 << (exponentBitsOf(type) - 1)) - 1;
        // The distance between two neighbours, as a power of 2.
        const int step = std::max(ilogb(value), 1 - largest) - static_cast<int>(fractionBitsOf(type));
        value = scalbn(value, -step, nearest);
        value.roundToIntegral(nearest);
        value = scalbn(value, step, nearest);
        if (value.isFiniteNonZero() && ilogb(value) > largest)
        {
            value = APFloat::getInf(value.getSemantics(), value.isNegative());
        }
    }
    value.convert(semanticsOf(type), nearest, &lost);
    return value;
}

} // namespace tempra
