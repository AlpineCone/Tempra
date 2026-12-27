#include "semantic/Floats.h"

#include <llvm/ADT/APSInt.h>

#include <algorithm>

namespace tempra
{

using llvm::APFloat;

bool hasFormat(const Type* type)
{
    // Most processors cannot compute with a bfloat16, and LLVM would call functions that not every system has.
    if (type->isBrain)
    {
        return false;
    }
    return type->bits == 16 || type->bits == 32 || type->bits == 64 || type->bits == 128;
}

const llvm::fltSemantics& semanticsOf(const Type* type)
{
    if (type->bits == 16 && !type->isBrain)
    {
        return APFloat::IEEEhalf();
    }
    if (type->bits == 32 || type->isBrain)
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

int lowestPowerOf(const Type* type)
{
    return 2 - (1 << (exponentBitsOf(type) - 1)) - static_cast<int>(fractionBitsOf(type));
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

llvm::APInt packedBits(const APFloat& value, const Type* type)
{
    if (hasFormat(type))
    {
        return value.bitcastToAPInt();
    }
    const uint32_t fraction = fractionBitsOf(type);
    const uint32_t exponent = exponentBitsOf(type);
    llvm::APInt result(type->bits, 0);
    if (!value.isFinite())
    {
        result.setBits(fraction, fraction + exponent);
        result.setBitVal(fraction - 1, value.isNaN());
    }
    else if (!value.isZero())
    {
        const int bias = (1 << (exponent - 1)) - 1;
        const int power = std::max(ilogb(value), 1 - bias);
        // The number of steps between neighbours. Its highest bit is only there
        // in normal numbers, and becomes a part of the exponent.
        const APFloat steps = scalbn(abs(value), static_cast<int>(fraction) - power, APFloat::rmNearestTiesToEven);
        llvm::APSInt digits(fraction + 2, true);
        bool isExact = false;
        steps.convertToInteger(digits, APFloat::rmNearestTiesToEven, &isExact);
        result = digits.zextOrTrunc(type->bits) + (llvm::APInt(type->bits, static_cast<uint64_t>(power + bias - 1)) << fraction);
    }
    result.setBitVal(type->bits - 1u, value.isNegative());
    return result;
}

APFloat unpackedBits(const llvm::APInt& bits, const Type* type)
{
    if (hasFormat(type))
    {
        return {semanticsOf(type), bits};
    }
    const uint32_t fraction = fractionBitsOf(type);
    const uint32_t exponent = exponentBitsOf(type);
    const bool isNegative = bits[type->bits - 1u];
    const llvm::APInt digits = bits.extractBits(fraction, 0);
    const auto power = static_cast<int>(bits.extractBitsAsZExtValue(exponent, fraction));
    const int bias = (1 << (exponent - 1)) - 1;
    if (power == 2 * bias + 1)
    {
        return digits.isZero() ? APFloat::getInf(semanticsOf(type), isNegative) : APFloat::getNaN(semanticsOf(type), isNegative);
    }
    llvm::APInt whole = digits.zext(fraction + 2);
    whole.setBitVal(fraction, power != 0);
    APFloat result(semanticsOf(type));
    result.convertFromAPInt(whole, false, APFloat::rmNearestTiesToEven);
    result = scalbn(result, std::max(power, 1) - bias - static_cast<int>(fraction), APFloat::rmNearestTiesToEven);
    if (isNegative)
    {
        result.changeSign();
    }
    return result;
}

} // namespace tempra
