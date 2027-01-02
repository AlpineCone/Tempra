#include "backend/Generator.h"

#include "semantic/Floats.h"

#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>

#include <algorithm>
#include <bit>
#include <format>

namespace tempra
{

using Code = llvm::Value;

Code* Generator::unary(UnaryOperator op, const Type* type, Code* value)
{
    if (op != UnaryOperator::Negate)
    {
        return builder.CreateNot(value);
    }
    if (laneOf(type)->is(TypeKind::Float))
    {
        return builder.CreateFNeg(value);
    }
    return arithmetic(BinaryOperator::Subtract, type, llvm::ConstantInt::get(value->getType(), 0), value);
}

/// `+`, `-` and `*` on integers.
Code* Generator::arithmetic(BinaryOperator op, const Type* type, Code* left, Code* right)
{
    const bool isSigned = laneOf(type)->isSigned;
    if (!options.checksOverflow)
    {
        // Numbers start again at the other end, so nothing is promised to LLVM.
        switch (op)
        {
        case BinaryOperator::Add: return builder.CreateAdd(left, right);
        case BinaryOperator::Subtract: return builder.CreateSub(left, right);
        default: return builder.CreateMul(left, right);
        }
    }
    using namespace llvm::Intrinsic;
    const ID id = op == BinaryOperator::Add ? (isSigned ? sadd_with_overflow : uadd_with_overflow)
        : op == BinaryOperator::Subtract    ? (isSigned ? ssub_with_overflow : usub_with_overflow)
        : isSigned                          ? smul_with_overflow
                                            : umul_with_overflow;
    if (op == BinaryOperator::Multiply && type->is(TypeKind::Vector))
    {
        return multiplyLanes(type, id, left, right);
    }
    Code* pair = builder.CreateBinaryIntrinsic(id, left, right);
    require(builder.CreateNot(builder.CreateExtractValue(pair, 1)), std::format("the result does not fit in {}", toString(type)));
    return builder.CreateExtractValue(pair, 0);
}

/// LLVM 23 gets a multiplication of long vectors that watches for overflow
/// wrong on ARM, when it does not optimize.
Code* Generator::multiplyLanes(const Type* type, llvm::Intrinsic::ID id, Code* left, Code* right)
{
    const std::string message = std::format("the result does not fit in {}", toString(type));
    const Type* lane = type->element;
    if (lane->bits <= 32)
    {
        llvm::Type* wide = withLanes(builder.getIntNTy(lane->bits * 2u), left);
        Code* exact =
            builder.CreateMul(builder.CreateIntCast(left, wide, lane->isSigned), builder.CreateIntCast(right, wide, lane->isSigned));
        Code* result = builder.CreateTrunc(exact, left->getType());
        require(builder.CreateICmpEQ(builder.CreateIntCast(result, wide, lane->isSigned), exact), message);
        return result;
    }
    Code* result = llvm::PoisonValue::get(left->getType());
    Code* isWrong = builder.getFalse();
    for (uint64_t i = 0; i < type->length; ++i)
    {
        Code* pair = builder.CreateBinaryIntrinsic(id, builder.CreateExtractElement(left, i), builder.CreateExtractElement(right, i));
        result = builder.CreateInsertElement(result, builder.CreateExtractValue(pair, 0), i);
        isWrong = builder.CreateOr(isWrong, builder.CreateExtractValue(pair, 1));
    }
    require(builder.CreateNot(isWrong), message);
    return result;
}

Code* Generator::division(BinaryOperator op, const Type* type, Code* left, Code* right)
{
    llvm::Type* number = left->getType();
    require(builder.CreateICmpNE(right, llvm::ConstantInt::get(number, 0)), "division by zero");
    const bool isDivide = op == BinaryOperator::Divide;
    if (!laneOf(type)->isSigned)
    {
        return isDivide ? builder.CreateUDiv(left, right) : builder.CreateURem(left, right);
    }
    // The smallest number divided by -1 does not fit. LLVM does not define what
    // happens then, and some processors stop.
    Code* isMinusOne = builder.CreateICmpEQ(right, llvm::ConstantInt::getSigned(number, -1));
    Code* one = llvm::ConstantInt::get(number, 1);
    if (!isDivide)
    {
        return builder.CreateSRem(left, builder.CreateSelect(isMinusOne, one, right));
    }
    if (!options.checksOverflow)
    {
        Code* quotient = builder.CreateSDiv(left, builder.CreateSelect(isMinusOne, one, right));
        return builder.CreateSelect(isMinusOne, builder.CreateNeg(left), quotient);
    }
    Code* smallest = llvm::ConstantInt::get(number, APInt::getSignedMinValue(laneOf(type)->bits));
    require(builder.CreateNot(builder.CreateAnd(builder.CreateICmpEQ(left, smallest), isMinusOne)),
        std::format("the result does not fit in {}", toString(type)));
    return builder.CreateSDiv(left, right);
}

Code* Generator::shift(BinaryOperator op, const Type* type, const Type* countType, Code* left, Code* right)
{
    // A negative count turns into a large one.
    const Type* lane = laneOf(type);
    const Type* countLane = laneOf(countType);
    const unsigned width = std::max<unsigned>({lane->bits, countLane->bits, 32u});
    Code* count = builder.CreateIntCast(right, withLanes(builder.getIntNTy(width), right), countLane->isSigned);
    Code* bits = llvm::ConstantInt::get(count->getType(), lane->bits);
    if (options.checksOverflow)
    {
        require(builder.CreateICmpULT(count, bits), std::format("a value of '{}' is shifted by its width or more", toString(type)));
    }
    else
    {
        count = std::has_single_bit(static_cast<unsigned>(lane->bits))
            ? builder.CreateAnd(count, llvm::ConstantInt::get(count->getType(), lane->bits - 1u))
            : builder.CreateURem(count, bits);
    }
    count = builder.CreateTrunc(count, withLanes(lower(lane), count));
    if (type->is(TypeKind::Vector) && !count->getType()->isVectorTy())
    {
        count = builder.CreateVectorSplat(static_cast<unsigned>(type->length), count);
    }
    return op == BinaryOperator::ShiftLeft ? builder.CreateShl(left, count)
        : lane->isSigned                   ? builder.CreateAShr(left, count)
                                           : builder.CreateLShr(left, count);
}

/// The rest of a division of numbers with a fraction.
Code* Generator::remainder(Code* left, Code* right)
{
    const llvm::Triple& triple = module->getTargetTriple();
    llvm::Type* type = left->getType();
    // In these libraries of C, a 'long double' has 128 bits, or there is another function with the right name.
    const bool isKnown = triple.isWasm() || (triple.isOSLinux() && triple.isAArch64()) ||
        (triple.isOSLinux() && triple.isX86() && !triple.isMusl() && !triple.isAndroid());
    if (!type->getScalarType()->isFP128Ty() || isKnown)
    {
        return builder.CreateFRem(left, right);
    }
    // LLVM would call `fmodl`, which is for shorter numbers elsewhere. See runtime/linux.c.
    llvm::Type* number = type->getScalarType();
    const llvm::FunctionCallee function = module->getOrInsertFunction("__tempra_remainder128", number, number, number);
    if (!type->isVectorTy())
    {
        return builder.CreateCall(function, {left, right});
    }
    Code* result = llvm::PoisonValue::get(type);
    for (unsigned i = 0; i < llvm::cast<llvm::FixedVectorType>(type)->getNumElements(); ++i)
    {
        Code* part = builder.CreateCall(function, {builder.CreateExtractElement(left, i), builder.CreateExtractElement(right, i)});
        result = builder.CreateInsertElement(result, part, i);
    }
    return result;
}

Code* Generator::binary(BinaryOperator op, const Type* type, const Type* countType, Code* left, Code* right)
{
    using enum BinaryOperator;
    type = plain(type);
    switch (op)
    {
    case Equal: return equal(type, left, right);
    case NotEqual: return builder.CreateNot(equal(type, left, right));
    case Less:
    case LessEqual:
    case Greater:
    case GreaterEqual: return order(op, type, left, right);
    case BitAnd: return builder.CreateAnd(left, right);
    case BitOr: return builder.CreateOr(left, right);
    case BitXor: return builder.CreateXor(left, right);
    case WrapAdd: return builder.CreateAdd(left, right);
    case WrapSubtract: return builder.CreateSub(left, right);
    case WrapMultiply: return builder.CreateMul(left, right);
    case ShiftLeft:
    case ShiftRight: return shift(op, type, countType, left, right);
    default: break;
    }
    if (laneOf(type)->is(TypeKind::Float))
    {
        Code* result = op == Add ? builder.CreateFAdd(left, right)
            : op == Subtract     ? builder.CreateFSub(left, right)
            : op == Multiply     ? builder.CreateFMul(left, right)
            : op == Divide       ? builder.CreateFDiv(left, right)
                                 : remainder(left, right);
        return rounded(result, laneOf(type));
    }
    return op == Divide || op == Remainder ? division(op, type, left, right) : arithmetic(op, type, left, right);
}

Code* Generator::order(BinaryOperator op, const Type* type, Code* left, Code* right)
{
    using enum BinaryOperator;
    using P = llvm::CmpInst;
    if (laneOf(type)->is(TypeKind::Float))
    {
        const auto predicate = op == Less ? P::FCMP_OLT : op == LessEqual ? P::FCMP_OLE : op == Greater ? P::FCMP_OGT : P::FCMP_OGE;
        return builder.CreateFCmp(predicate, left, right);
    }
    const bool isSigned = laneOf(type)->isSigned;
    const auto predicate = op == Less ? P::ICMP_ULT : op == LessEqual ? P::ICMP_ULE : op == Greater ? P::ICMP_UGT : P::ICMP_UGE;
    return builder.CreateICmp(isSigned ? llvm::ICmpInst::getSignedPredicate(predicate) : predicate, left, right);
}

Code* Generator::equal(const Type* type, Code* left, Code* right)
{
    Code* result = laneOf(type)->is(TypeKind::Float) ? builder.CreateFCmpOEQ(left, right) : builder.CreateICmpEQ(left, right);
    return type->is(TypeKind::Vector) ? builder.CreateAndReduce(result) : result;
}

// ----------------------------------------------------------------- conversions

Code* Generator::castReal(Code* value, llvm::Type* type)
{
    const llvm::Triple& triple = module->getTargetTriple();
    const bool isFloat = value->getType()->isFloatTy();
    if (!triple.isX86() || !triple.isArch32Bit() || !type->isFP128Ty() || !(isFloat || value->getType()->isDoubleTy()))
    {
        return builder.CreateFPCast(value, type);
    }
    // The result of a function in C has 80 bits there, and LLVM would ask the C compiler's library to
    // start from those, which it does not do.
    return builder.CreateCall(module->getOrInsertFunction(isFloat ? "__extendsftf2" : "__extenddftf2", type, value->getType()), {value});
}

Code* Generator::widen(Code* value, const Type* from, const Type* to)
{
    llvm::Type* type = lower(to);
    if (laneOf(from)->is(TypeKind::Float))
    {
        // A type without a format of its own is computed in a larger one, which can be larger than
        // the one of the wider type. The number fits exactly in any case.
        return castReal(value, type);
    }
    if (laneOf(to)->is(TypeKind::Float))
    {
        return laneOf(from)->isSigned ? builder.CreateSIToFP(value, type) : builder.CreateUIToFP(value, type);
    }
    return builder.CreateIntCast(value, type, laneOf(from)->isSigned);
}

Code* Generator::cast(Code* value, const Type* from, const Type* to)
{
    from = plain(from);
    if (to->is(TypeKind::Enum))
    {
        return integerToEnum(value, from, to);
    }
    llvm::Type* type = lower(to);
    const Type* fromLane = laneOf(from);
    const Type* toLane = laneOf(to);
    if (toLane->is(TypeKind::Float))
    {
        if (fromLane->is(TypeKind::Float))
        {
            // Rounds only once, so this comes before the change to a smaller format.
            const bool isSmaller = value->getType()->getScalarSizeInBits() > type->getScalarSizeInBits();
            return isSmaller ? castReal(rounded(value, toLane), type) : rounded(castReal(value, type), toLane);
        }
        // There are no functions from 128 bits to a float16. What a float64 cannot hold exactly is infinite there.
        llvm::Type* made = type->getScalarType()->isHalfTy() && fromLane->bits > 64 ? withLanes(builder.getDoubleTy(), value) : type;
        Code* result = fromLane->isSigned ? builder.CreateSIToFP(value, made) : builder.CreateUIToFP(value, made);
        return rounded(builder.CreateFPCast(result, type), toLane);
    }
    if (fromLane->is(TypeKind::Float))
    {
        return realToInteger(value, fromLane, to);
    }
    if (!from->is(TypeKind::Bool))
    {
        checkRange(value, fromLane, to);
    }
    return builder.CreateIntCast(value, type, fromLane->isSigned);
}

Code* Generator::integerToEnum(Code* value, const Type* from, const Type* to)
{
    const EnumInfo& info = *to->enumeration;
    const unsigned width = std::max<unsigned>(from->bits, info.tag->bits) + 1u;
    Code* wide = builder.CreateIntCast(value, builder.getIntNTy(width), from->isSigned);
    Code* isKnown = builder.getFalse();
    for (const Variant& variant : info.variants)
    {
        Code* number = llvm::ConstantInt::get(context, variant.value->extend(width));
        isKnown = builder.CreateOr(isKnown, builder.CreateICmpEQ(wide, number));
    }
    require(isKnown, std::format("no value of '{}' has this number", info.name));
    return builder.CreateTrunc(wide, lower(info.tag));
}

namespace
{

std::string castMessage(const Type* to)
{
    return std::format("the value does not fit in {}", toString(to));
}

} // namespace

/// Checks that an integer or character fits in the type of a cast.
void Generator::checkRange(Code* value, const Type* from, const Type* target)
{
    const Type* to = laneOf(target);
    // One more bit than either type has, to compare all numbers as signed.
    const unsigned width = std::max<unsigned>(from->bits, to->bits) + 1u;
    const auto smallest = [&](const Type* type)
    { return type->isSigned ? APInt::getSignedMinValue(type->bits).sext(width) : APInt(width, 0); };
    const auto largest = [&](const Type* type)
    {
        if (type->is(TypeKind::Character) && type->bits == 32)
        {
            return APInt(width, 0x10FFFF);
        }
        return type->isSigned ? APInt::getSignedMaxValue(type->bits).sext(width) : APInt::getMaxValue(type->bits).zext(width);
    };
    const auto limit = [&](const APInt& number) { return llvm::ConstantInt::get(value->getType(), number.trunc(from->bits)); };
    Code* good = llvm::ConstantInt::get(withLanes(builder.getInt1Ty(), value), 1);
    if (largest(to).slt(largest(from)))
    {
        Code* high = limit(largest(to));
        good = from->isSigned ? builder.CreateICmpSLE(value, high) : builder.CreateICmpULE(value, high);
    }
    if (smallest(to).sgt(smallest(from)))
    {
        good = builder.CreateAnd(good, builder.CreateICmpSGE(value, limit(smallest(to))));
    }
    if (to->is(TypeKind::Character) && to->bits == 32 && from->bits >= 16 && !(from->is(TypeKind::Character) && from->bits == 32))
    {
        good = builder.CreateAnd(good, isNotSurrogate(value));
    }
    require(good, castMessage(target));
}

/// Surrogates are halves of characters in UTF-16, and no characters.
Code* Generator::isNotSurrogate(Code* character)
{
    llvm::Type* type = character->getType();
    const auto number = [&](uint64_t bits) { return llvm::ConstantInt::get(type, APInt(type->getScalarSizeInBits(), bits, false, true)); };
    return builder.CreateICmpUGE(builder.CreateSub(character, number(0xD800)), number(0x800));
}

Code* Generator::realToInteger(Code* value, const Type* from, const Type* target)
{
    const Type* to = laneOf(target);
    const llvm::fltSemantics& format = semanticsOf(from);
    const auto real = [&](const APFloat& number) { return llvm::ConstantFP::get(value->getType(), number); };
    // The fraction is dropped, so every value above `smallest - 1` and below
    // `largest + 1` fits. Comparing with NaN is false, which is right too.
    const unsigned width = to->bits + 2u;
    const APInt smallest = to->isSigned ? APInt::getSignedMinValue(to->bits).sext(width) : APInt(width, 0);
    const APInt pastEnd = APInt::getOneBitSet(width, to->isSigned ? to->bits - 1u : to->bits);
    APFloat low(format);
    const auto status = low.convertFromAPInt(smallest - 1, true, APFloat::rmTowardNegative);
    Code* good = nullptr;
    if (status == APFloat::opInexact)
    {
        // `smallest` is a power of two, which every format can hold.
        APFloat exact(format);
        exact.convertFromAPInt(smallest, true, APFloat::rmNearestTiesToEven);
        good = builder.CreateFCmpOGE(value, real(exact));
    }
    else
    {
        good = builder.CreateFCmpOGT(value, real(low));
    }
    APFloat high(format);
    high.convertFromAPInt(pastEnd, true, APFloat::rmTowardPositive);
    if (high.isInfinity())
    {
        // Every number that is not infinite fits.
        high = APFloat::getLargest(format);
        good = builder.CreateAnd(good, builder.CreateFCmpOLE(value, real(high)));
    }
    else
    {
        good = builder.CreateAnd(good, builder.CreateFCmpOLT(value, real(high)));
    }
    require(good, castMessage(target));
    llvm::Type* type = lower(target);
    return to->isSigned ? builder.CreateFPToSI(value, type) : builder.CreateFPToUI(value, type);
}

// ------------------------------------------------ floats without a format in LLVM

namespace
{

/// The format of a float, and the one that a number has in LLVM.
struct Formats
{
    unsigned fraction;
    unsigned exponent;
    unsigned outerFraction;
    unsigned outerExponent;
    unsigned outerBits;

    Formats(const Type* type, const llvm::fltSemantics& outer)
        : fraction(fractionBitsOf(type)), exponent(exponentBitsOf(type)), outerFraction(APFloat::semanticsPrecision(outer) - 1),
          outerExponent(APFloat::semanticsSizeInBits(outer) - 1 - outerFraction), outerBits(outerFraction + outerExponent + 1)
    {
    }

    int bias() const { return (1 << (exponent - 1)) - 1; }

    int outerBias() const { return (1 << (outerExponent - 1)) - 1; }
};

} // namespace

Code* Generator::rounded(Code* value, const Type* type)
{
    if (hasFormat(type))
    {
        return value;
    }
    const Formats formats(type, value->getType()->getScalarType()->getFltSemantics());
    llvm::Type* whole = withLanes(builder.getIntNTy(formats.outerBits), value);
    const auto number = [&](const APInt& bits) { return llvm::ConstantInt::get(whole, bits); };
    const auto small = [&](int64_t each) { return number(APInt(formats.outerBits, static_cast<uint64_t>(each), true)); };
    Code* bits = builder.CreateBitCast(value, whole);
    const APInt signBit = APInt::getSignMask(formats.outerBits);
    const unsigned drop = formats.outerFraction - formats.fraction;
    Code* power = builder.CreateAnd(builder.CreateLShr(bits, formats.outerFraction), small((1 << formats.outerExponent) - 1));
    Code* isSpecial = builder.CreateICmpEQ(power, small((1 << formats.outerExponent) - 1));
    if (formats.exponent == formats.outerExponent)
    {
        // Only the last bits of the fraction go away. A number that is rounded up
        // to the next power of two gets the right exponent by itself.
        Code* size = builder.CreateAnd(bits, number(~signBit));
        Code* isOdd = builder.CreateAnd(builder.CreateLShr(size, drop), small(1));
        Code* half = number(APInt::getOneBitSet(formats.outerBits, drop - 1) - 1);
        Code* kept = builder.CreateShl(builder.CreateLShr(builder.CreateAdd(builder.CreateAdd(size, half), isOdd), drop), drop);
        Code* result = builder.CreateBitCast(builder.CreateOr(kept, builder.CreateAnd(bits, number(signBit))), value->getType());
        return builder.CreateSelect(isSpecial, value, result);
    }
    // Adding a large power of two and taking it away again rounds to the distance
    // between two neighbours in the smaller format.
    Code* lowest = small(1 - formats.bias() + formats.outerBias());
    Code* isLow = builder.CreateICmpULT(power, lowest);
    Code* helperPower = builder.CreateAdd(builder.CreateSelect(isLow, lowest, power), small(drop));
    Code* isLarge = builder.CreateICmpUGT(power, small(formats.bias() + formats.outerBias()));
    helperPower = builder.CreateSelect(isLarge, small(formats.outerBias()), helperPower);
    Code* sign = builder.CreateAnd(bits, number(signBit));
    Code* helper = builder.CreateBitCast(builder.CreateOr(sign, builder.CreateShl(helperPower, formats.outerFraction)), value->getType());
    Code* result = builder.CreateFSub(builder.CreateFAdd(value, helper), helper);
    // 0 keeps its sign, and what is too large becomes infinite.
    Code* resultBits = builder.CreateOr(builder.CreateBitCast(result, whole), sign);
    Code* resultPower = builder.CreateAnd(builder.CreateLShr(resultBits, formats.outerFraction), small((1 << formats.outerExponent) - 1));
    isLarge = builder.CreateOr(isLarge, builder.CreateICmpUGT(resultPower, small(formats.bias() + formats.outerBias())));
    Code* infinite = builder.CreateOr(sign, builder.CreateShl(small((1 << formats.outerExponent) - 1), formats.outerFraction));
    resultBits = builder.CreateSelect(isLarge, infinite, resultBits);
    return builder.CreateSelect(isSpecial, value, builder.CreateBitCast(resultBits, value->getType()));
}

Code* Generator::packed(Code* value, const Type* type)
{
    const Formats formats(type, semanticsOf(type));
    llvm::Type* whole = withLanes(builder.getIntNTy(formats.outerBits), value);
    const auto small = [&](int64_t each)
    { return llvm::ConstantInt::get(whole, APInt(formats.outerBits, static_cast<uint64_t>(each), true)); };
    Code* bits = builder.CreateBitCast(value, whole);
    const unsigned drop = formats.outerFraction - formats.fraction;
    Code* size = builder.CreateAnd(bits, llvm::ConstantInt::get(whole, APInt::getSignedMaxValue(formats.outerBits)));
    Code* result = nullptr;
    if (formats.exponent == formats.outerExponent)
    {
        result = builder.CreateLShr(size, drop);
    }
    else
    {
        Code* power = builder.CreateLShr(size, formats.outerFraction);
        // The exponent counts from another number.
        Code* normal = builder.CreateSub(
            builder.CreateLShr(size, drop), builder.CreateShl(small(formats.outerBias() - formats.bias()), formats.fraction));
        // Small numbers are whole steps.
        const APFloat scale = scalbn(
            APFloat::getOne(semanticsOf(type)), formats.bias() - 1 + static_cast<int>(formats.fraction), APFloat::rmNearestTiesToEven);
        Code* steps = builder.CreateFMul(builder.CreateBitCast(size, value->getType()), llvm::ConstantFP::get(value->getType(), scale));
        Code* isLow = builder.CreateICmpULT(power, small(1 - formats.bias() + formats.outerBias()));
        // Other numbers are too large to be converted.
        steps = builder.CreateSelect(isLow, steps, llvm::Constant::getNullValue(value->getType()));
        Code* fraction =
            builder.CreateAnd(size, llvm::ConstantInt::get(whole, APInt::getLowBitsSet(formats.outerBits, formats.outerFraction)));
        Code* special =
            builder.CreateOr(builder.CreateLShr(fraction, drop), builder.CreateShl(small((1 << formats.exponent) - 1), formats.fraction));
        result = builder.CreateSelect(isLow, builder.CreateFPToUI(steps, whole), normal);
        result = builder.CreateSelect(builder.CreateICmpEQ(power, small((1 << formats.outerExponent) - 1)), special, result);
    }
    Code* sign = builder.CreateShl(builder.CreateLShr(bits, formats.outerBits - 1), type->bits - 1u);
    // The number has the size of the type in memory.
    llvm::Type* memory = withLanes(stored(type), value);
    return builder.CreateIntCast(builder.CreateOr(result, sign), memory, false);
}

Code* Generator::unpacked(Code* packedValue, const Type* type)
{
    const Formats formats(type, semanticsOf(type));
    llvm::Type* whole = withLanes(builder.getIntNTy(formats.outerBits), packedValue);
    llvm::Type* real = withLanes(lower(type), packedValue);
    const auto number = [&](const APInt& bits) { return llvm::ConstantInt::get(whole, bits); };
    const auto small = [&](int64_t each) { return number(APInt(formats.outerBits, static_cast<uint64_t>(each), true)); };
    Code* bits = builder.CreateIntCast(packedValue, whole, false);
    const unsigned drop = formats.outerFraction - formats.fraction;
    Code* size = builder.CreateAnd(bits, number(APInt::getLowBitsSet(formats.outerBits, type->bits - 1u)));
    Code* sign = builder.CreateShl(builder.CreateAnd(builder.CreateLShr(bits, type->bits - 1u), small(1)), formats.outerBits - 1);
    Code* result = builder.CreateShl(size, drop);
    if (formats.exponent != formats.outerExponent)
    {
        Code* power = builder.CreateLShr(size, formats.fraction);
        const APInt difference = APInt(formats.outerBits, static_cast<uint64_t>(formats.outerBias() - formats.bias()))
            << formats.outerFraction;
        Code* normal = builder.CreateAdd(result, number(difference));
        Code* special =
            builder.CreateOr(result, number(APInt::getBitsSet(formats.outerBits, formats.outerFraction, formats.outerBits - 1)));
        const APFloat scale = scalbn(
            APFloat::getOne(semanticsOf(type)), 1 - formats.bias() - static_cast<int>(formats.fraction), APFloat::rmNearestTiesToEven);
        Code* low = builder.CreateFMul(builder.CreateUIToFP(size, real), llvm::ConstantFP::get(real, scale));
        result = builder.CreateSelect(builder.CreateIsNull(power), builder.CreateBitCast(low, whole), normal);
        result = builder.CreateSelect(builder.CreateICmpEQ(power, small((1 << formats.exponent) - 1)), special, result);
    }
    return builder.CreateBitCast(builder.CreateOr(result, sign), real);
}

} // namespace tempra
