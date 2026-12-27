#include "comptime/Machine.h"

#include "semantic/Floats.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>

namespace tempra
{

using llvm::APFloat;
using llvm::APInt;
using llvm::APSInt;

unsigned Machine::bitsOf(const Type* type) const
{
    switch (type->kind)
    {
    case TypeKind::Bool: return 1;
    case TypeKind::Integer:
    case TypeKind::Character:
    case TypeKind::Float: return type->bits;
    default: return static_cast<unsigned>(addressSize * 8);
    }
}

APSInt Machine::loadNumber(const uint8_t* from, const Type* type) const
{
    const unsigned bits = bitsOf(type);
    if (bits <= 64)
    {
        uint64_t word = 0;
        std::memcpy(&word, from, (bits + 7) / 8);
        return APSInt(APInt(bits, word, false, true), !type->isSigned);
    }
    std::vector<uint64_t> words((bits + 63) / 64);
    std::memcpy(words.data(), from, (bits + 7) / 8);
    return APSInt(APInt(bits, words), !type->isSigned);
}

void Machine::storeNumber(uint8_t* to, const APInt& number, const Type* type)
{
    // Numbers fill all the bytes that they have.
    const uint64_t size = sizeOf(type);
    const auto bits = static_cast<unsigned>(size * 8);
    const APInt wide = type->isSigned ? number.sextOrTrunc(bitsOf(type)).sextOrTrunc(bits) : number.zextOrTrunc(bitsOf(type)).zextOrTrunc(bits);
    std::memcpy(to, wide.getRawData(), size);
    memory.forget(to, size);
    if (size == addressSize && (type->isPointerSized || !type->isNumber()))
    {
        memory.note(to, wide.getZExtValue());
    }
}

APFloat Machine::loadReal(const uint8_t* from, const Type* type)
{
    return unpackedBits(loadNumber(from, type), type);
}

void Machine::storeReal(uint8_t* to, const APFloat& number, const Type* type)
{
    storeNumber(to, packedBits(number, type), type);
}

void Machine::unary(const Spot& to, const Value& value)
{
    const Type* type = plain(value.operands[0].type);
    const Type* lane = laneOf(type);
    const uint64_t size = sizeOf(lane);
    const uint64_t count = type->is(TypeKind::Vector) ? type->length : 1;
    std::vector<uint8_t> scratch;
    std::vector<uint8_t> made(sizeOf(type));
    const uint8_t* from = look(spotOf(value.operands[0]), scratch);
    for (uint64_t i = 0; i < count; ++i)
    {
        uint8_t* target = made.data() + i * size;
        if (value.unary != UnaryOperator::Negate)
        {
            storeNumber(target, ~loadNumber(from + i * size, lane), lane);
        }
        else if (lane->is(TypeKind::Float))
        {
            storeReal(target, neg(loadReal(from + i * size, lane)), lane);
        }
        else
        {
            const APSInt zero(bitsOf(lane), !lane->isSigned);
            storeNumber(target, calculate(BinaryOperator::Subtract, lane, type, zero, loadNumber(from + i * size, lane)), lane);
        }
    }
    put(to, made.data());
}

bool Machine::isOrdered(BinaryOperator op, const APSInt& left, const APSInt& right)
{
    switch (op)
    {
    case BinaryOperator::Less: return left < right;
    case BinaryOperator::LessEqual: return left <= right;
    case BinaryOperator::Greater: return left > right;
    case BinaryOperator::GreaterEqual: return left >= right;
    default: return left == right;
    }
}

bool Machine::isOrdered(BinaryOperator op, const APFloat& left, const APFloat& right)
{
    const APFloat::cmpResult order = left.compare(right);
    switch (op)
    {
    case BinaryOperator::Less: return order == APFloat::cmpLessThan;
    case BinaryOperator::LessEqual: return order == APFloat::cmpLessThan || order == APFloat::cmpEqual;
    case BinaryOperator::Greater: return order == APFloat::cmpGreaterThan;
    case BinaryOperator::GreaterEqual: return order == APFloat::cmpGreaterThan || order == APFloat::cmpEqual;
    default: return order == APFloat::cmpEqual;
    }
}

APSInt Machine::calculate(BinaryOperator op, const Type* type, const Type* whole, const APSInt& left, const APSInt& right)
{
    using enum BinaryOperator;
    const bool isSigned = type->isSigned;
    const auto made = [&](APInt number) { return APSInt(std::move(number), !isSigned); };
    const auto checked = [&](auto signedMethod, auto unsignedMethod)
    {
        bool isTooLarge = false;
        APInt number = isSigned ? (left.*signedMethod)(right, isTooLarge) : (left.*unsignedMethod)(right, isTooLarge);
        require(!isTooLarge || !program.target.checksOverflow, std::format("the result does not fit in {}", toString(whole)));
        return made(std::move(number));
    };
    switch (op)
    {
    case BitAnd: return left & right;
    case BitOr: return left | right;
    case BitXor: return left ^ right;
    case WrapAdd: return left + right;
    case WrapSubtract: return left - right;
    case WrapMultiply: return left * right;
    case Add: return checked(&APInt::sadd_ov, &APInt::uadd_ov);
    case Subtract: return checked(&APInt::ssub_ov, &APInt::usub_ov);
    case Multiply:
        return checked(static_cast<APInt (APInt::*)(const APInt&, bool&) const>(&APInt::smul_ov),
            static_cast<APInt (APInt::*)(const APInt&, bool&) const>(&APInt::umul_ov));
    case Divide:
    case Remainder:
        require(!right.isZero(), "division by zero");
        if (!isSigned)
        {
            return made(op == Divide ? left.udiv(right) : left.urem(right));
        }
        if (op == Remainder)
        {
            return made(right.isAllOnes() ? APInt(left.getBitWidth(), 0) : left.srem(right));
        }
        return checked(&APInt::sdiv_ov, &APInt::sdiv_ov);
    default: return left;
    }
}

APFloat Machine::calculate(BinaryOperator op, const Type* type, APFloat left, const APFloat& right)
{
    constexpr auto nearest = APFloat::rmNearestTiesToEven;
    switch (op)
    {
    case BinaryOperator::Add: left.add(right, nearest); break;
    case BinaryOperator::Subtract: left.subtract(right, nearest); break;
    case BinaryOperator::Multiply: left.multiply(right, nearest); break;
    case BinaryOperator::Divide: left.divide(right, nearest); break;
    default: left.mod(right); break;
    }
    return roundedTo(type, left);
}

void Machine::binary(const Spot& to, const Value& value)
{
    using enum BinaryOperator;
    const BinaryOperator op = value.binary;
    const Type* type = plain(value.operands[0].type);
    type = type->isNullable() ? type->element : type;
    const Type* countType = plain(value.operands[1].type);
    const Type* lane = laneOf(type);
    const Type* countLane = laneOf(countType);
    const uint64_t size = sizeOf(lane);
    const uint64_t countSize = countType->is(TypeKind::Vector) ? sizeOf(countLane) : 0;
    const uint64_t count = type->is(TypeKind::Vector) ? type->length : 1;
    const bool isReal = lane->is(TypeKind::Float);
    std::vector<uint8_t> leftScratch;
    std::vector<uint8_t> rightScratch;
    const uint8_t* left = look(spotOf(value.operands[0]), leftScratch);
    const uint8_t* right = look(spotOf(value.operands[1]), rightScratch);
    if (op == Equal || op == NotEqual)
    {
        bool isEqual = true;
        for (uint64_t i = 0; i < count; ++i)
        {
            isEqual = isEqual &&
                (isReal ? isOrdered(Equal, loadReal(left + i * size, lane), loadReal(right + i * size, lane))
                        : loadNumber(left + i * size, lane) == loadNumber(right + i * size, lane));
        }
        putBool(to, isEqual == (op == Equal));
        return;
    }
    const bool isOrder = op == Less || op == LessEqual || op == Greater || op == GreaterEqual;
    std::vector<uint8_t> made(std::max(sizeOf(to.type), isOrder ? count : sizeOf(type)));
    for (uint64_t i = 0; i < count; ++i)
    {
        const uint8_t* first = left + i * size;
        const uint8_t* second = right + i * (op == ShiftLeft || op == ShiftRight ? countSize : size);
        uint8_t* target = made.data() + i * (isOrder ? 1 : size);
        if (isOrder)
        {
            *target = (isReal ? isOrdered(op, loadReal(first, lane), loadReal(second, lane))
                              : isOrdered(op, loadNumber(first, lane), loadNumber(second, lane)))
                ? 1
                : 0;
        }
        else if (op == ShiftLeft || op == ShiftRight)
        {
            const APSInt number = loadNumber(first, lane);
            // A negative count turns into a large one.
            APInt distance = loadNumber(second, countLane).extOrTrunc(std::max({bitsOf(lane), bitsOf(countLane), 32u}));
            require(distance.ult(bitsOf(lane)) || !program.target.checksOverflow,
                std::format("shift of {} by its width or more", withArticle(type)));
            const auto bits = static_cast<unsigned>(distance.urem(APInt(distance.getBitWidth(), bitsOf(lane))).getZExtValue());
            storeNumber(target, op == ShiftLeft ? number.shl(bits) : number.isSigned() ? number.ashr(bits) : number.lshr(bits), lane);
        }
        else if (isReal)
        {
            storeReal(target, calculate(op, lane, loadReal(first, lane), loadReal(second, lane)), lane);
        }
        else
        {
            storeNumber(target, calculate(op, lane, type, loadNumber(first, lane), loadNumber(second, lane)), lane);
        }
    }
    put(to, made.data());
}

// ----------------------------------------------------------------- conversions

void Machine::convertNumbers(const Spot& to, const Value& value)
{
    const Type* source = plain(value.operands[0].type);
    const Type* target = plain(to.type);
    std::vector<uint8_t> scratch;
    std::vector<uint8_t> made(sizeOf(target));
    const uint8_t* from = look(spotOf(value.operands[0]), scratch);
    const uint64_t count = target->is(TypeKind::Vector) ? target->length : 1;
    const uint64_t sourceSize = sizeOf(laneOf(source));
    const uint64_t targetSize = sizeOf(laneOf(target));
    for (uint64_t i = 0; i < count; ++i)
    {
        convertNumber(made.data() + i * targetSize, from + i * sourceSize, laneOf(target), laneOf(source), value);
    }
    put(to, made.data());
}

void Machine::convertNumber(uint8_t* to, const uint8_t* from, const Type* target, const Type* source, const Value& value)
{
    constexpr auto nearest = APFloat::rmNearestTiesToEven;
    if (value.conversion == Conversion::Cast && value.type->is(TypeKind::Enum))
    {
        const EnumInfo& info = *value.type->enumeration;
        const APSInt number = loadNumber(from, source);
        const bool isKnown =
            std::ranges::any_of(info.variants, [&](const Variant& each) { return APSInt::compareValues(*each.value, number) == 0; });
        require(isKnown, std::format("no value of '{}' has this number", info.name));
        storeNumber(to, number.extOrTrunc(bitsOf(target)), target);
        return;
    }
    if (target->is(TypeKind::Float))
    {
        APFloat number(semanticsOf(target));
        if (source->is(TypeKind::Float))
        {
            number = roundedTo(target, loadReal(from, source));
        }
        else if (hasFormat(target))
        {
            number.convertFromAPInt(loadNumber(from, source), source->isSigned, nearest);
        }
        else
        {
            // The same two roundings as in the program.
            number.convertFromAPInt(loadNumber(from, source), source->isSigned, nearest);
            number = roundedTo(target, number);
        }
        storeReal(to, number, target);
        return;
    }
    const std::string problem = std::format("the value does not fit in {}", toString(value.type));
    if (source->is(TypeKind::Float))
    {
        APSInt number(bitsOf(target), !target->isSigned);
        bool isExact = false;
        const auto status = loadReal(from, source).convertToInteger(number, APFloat::rmTowardZero, &isExact);
        require(status != APFloat::opInvalidOp, problem);
        storeNumber(to, number, target);
        return;
    }
    const APSInt number = loadNumber(from, source);
    if (value.conversion == Conversion::Cast)
    {
        const unsigned bits = bitsOf(target);
        const bool isLetter = target->is(TypeKind::Character) && target->bits == 32;
        const bool isInRange = !target->isSigned ? !number.isNegative() && number.getActiveBits() <= bits
            : number.isSigned()                  ? number.getSignificantBits() <= bits
                                                 : number.getActiveBits() < bits;
        // Halves of characters in UTF-16 are no characters.
        const bool fits = isInRange &&
            (!isLetter || (number.getActiveBits() <= 21 && number.getZExtValue() <= 0x10FFFF && number.getZExtValue() >> 11 != 0x1B));
        require(fits, problem);
    }
    storeNumber(to, number.extOrTrunc(bitsOf(target)), target);
}

} // namespace tempra
