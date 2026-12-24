#include "semantic/Checker.h"
#include "semantic/Floats.h"

#include <algorithm>
#include <format>
#include <utility>

#include <llvm/ADT/SmallString.h>
#include <llvm/Support/Error.h>

namespace tempra
{

Expr* Checker::settle(Expr* value)
{
    if (!value->isUntyped)
    {
        return value;
    }
    if (value->natural != nullptr)
    {
        return coerce(value, value->natural);
    }
    if (value->kind == ExprKind::Float)
    {
        return coerce(value, types.float64);
    }
    if (value->type->is(TypeKind::Character))
    {
        return coerce(value, value->integer->getActiveBits() <= 7 ? types.char8 : types.char32);
    }
    const unsigned needed = value->integer->getSignificantBits();
    if (needed > 64)
    {
        errorWithHint(value->range, "this number is too large for int64", "write the type of the variable, such as uint64 or int128");
        return errorExpr(value->range);
    }
    return coerce(value, needed <= 32 ? types.int32 : types.int64);
}

bool Checker::fits(const APSInt& value, const Type* type)
{
    if (type->is(TypeKind::Character))
    {
        if (value.isNegative())
        {
            return false;
        }
        const uint64_t code = value.getActiveBits() > 32 ? UINT64_MAX : value.getZExtValue();
        const bool isSurrogate = code >= 0xD800 && code <= 0xDFFF;
        return type->bits == 8 ? code <= 0xFF : type->bits == 16 ? code <= 0xFFFF : code <= 0x10FFFF && !isSurrogate;
    }
    return type->isSigned ? value.getSignificantBits() <= type->bits : value.isNonNegative() && value.getActiveBits() <= type->bits;
}

Expr* Checker::typedInteger(const APSInt& value, const Type* type, SourceRange range)
{
    const bool isUnsigned = !type->isSigned;
    return integerExpr(APSInt(value.extOrTrunc(type->bits), isUnsigned), type, range);
}

APFloat Checker::parseReal(const std::string& digits, const llvm::fltSemantics& semantics)
{
    APFloat value(semantics);
    llvm::Expected<APFloat::opStatus> status = value.convertFromString(digits, APFloat::rmNearestTiesToEven);
    if (!status)
    {
        llvm::consumeError(status.takeError());
    }
    return value;
}

Expr* Checker::coerceLiteral(Expr* value, const Type* type)
{
    const SourceRange range = value->range;
    if (type->is(TypeKind::Parameter))
    {
        if (value->type->is(TypeKind::Character) || !(value->kind == ExprKind::Float ? isReal(type) : isNumeric(type)))
        {
            return nullptr;
        }
        if (value->kind == ExprKind::Integer && (value->integer->isNegative() ? !isReal(type) : value->integer->getActiveBits() > 7))
        {
            errorWithHint(range, std::format("not every type that {} can be holds this number", quoted(type)),
                "numbers from 0 to 127 always fit; use 'cast' for others");
            return errorExpr(range);
        }
        return make(ExprKind::Unknown, type, range);
    }
    if (value->kind == ExprKind::Float)
    {
        if (!type->is(TypeKind::Float))
        {
            return nullptr;
        }
        APFloat real = *value->real;
        if (!value->text.empty())
        {
            // Rounds once, from the digits as written.
            std::string digits(value->text);
            std::erase(digits, '_');
            real = parseReal(digits, hasFormat(type) ? semanticsOf(type) : APFloat::IEEEquad());
            if (value->real->isNegative())
            {
                real.changeSign();
            }
        }
        real = roundedTo(type, real);
        if (!real.isFinite())
        {
            error(range, "this number is too large for {}", quoted(type));
            return errorExpr(range);
        }
        return realExpr(real, type, range);
    }
    const bool isCharacter = value->type->is(TypeKind::Character);
    if (isCharacter ? !type->is(TypeKind::Character) : !type->isNumber())
    {
        return nullptr;
    }
    const APSInt& number = *value->integer;
    if (type->is(TypeKind::Float))
    {
        APFloat real(semanticsOf(type));
        real.convertFromAPInt(number, true, APFloat::rmNearestTiesToEven);
        real = roundedTo(type, real);
        APSInt back(LiteralBits, false);
        bool exact = false;
        real.convertToInteger(back, APFloat::rmTowardZero, &exact);
        if (!exact || back != number)
        {
            errorWithHint(
                range, std::format("{} cannot hold this number exactly", quoted(type)), "write it with a decimal point to accept rounding");
            return errorExpr(range);
        }
        return realExpr(real, type, range);
    }
    // An escape such as '\xFF' may be any byte, but a real character beyond
    // ASCII takes several of them.
    const bool isEscape = value->text.starts_with("'\\x");
    if (!fits(number, type) || (isCharacter && type->bits == 8 && !isEscape && number.getActiveBits() > 7))
    {
        llvm::SmallString<80> digits;
        number.toString(digits, 10);
        if (isCharacter)
        {
            error(range, "this character does not fit in one {}", toString(type));
        }
        else
        {
            error(range, "{} does not fit in {}", std::string_view(digits), quoted(type));
        }
        return errorExpr(range);
    }
    return typedInteger(number, type, range);
}

bool Checker::widens(const Type* from, const Type* to)
{
    if (from->is(TypeKind::Float) && to->is(TypeKind::Float))
    {
        return from->bits < to->bits && exponentBitsOf(from) <= exponentBitsOf(to) && fractionBitsOf(from) <= fractionBitsOf(to);
    }
    if (!from->is(TypeKind::Integer) || !to->is(TypeKind::Integer))
    {
        return false;
    }
    // usize and isize count as between 32 and 64 bits wide, so that the same
    // code is valid on every target.
    const int least = to->isPointerSized ? 32 : to->bits;
    const int most = from->isPointerSized ? 64 : from->bits;
    if (from->isPointerSized && to->isPointerSized)
    {
        return false;
    }
    if (from->isSigned == to->isSigned)
    {
        return from->isPointerSized || to->isPointerSized ? most <= least : most < least;
    }
    return !from->isSigned && most < least;
}

bool Checker::relaxes(const Type* from, const Type* to)
{
    if (from->isNullable() && to->isNullable())
    {
        from = from->element;
        to = to->element;
    }
    if (from->kind != to->kind || !from->isReference() || from->is(TypeKind::Function) || (to->isMutable && !from->isMutable))
    {
        return false;
    }
    // Anything can be watched by a raw pointer, but nothing comes back from one.
    const bool isLent = to->ownership == from->ownership || (to->ownership != Ownership::Owned && !from->isRaw());
    return isLent && (from->element == to->element || (to->isRaw() && to->is(TypeKind::Pointer) && to->element->is(TypeKind::Void)));
}

Expr* Checker::relax(Expr* value, const Type* type)
{
    const Type* from = value->type->isNullable() ? value->type->element : value->type;
    const Type* to = type->isNullable() ? type->element : type;
    // Lending is a use of the place where the owner is, and not a move.
    const bool isLent = from->ownership != to->ownership || (!from->isOwned() && !from->isRaw() && from->isMutable);
    if (from->isOwned() && !to->isOwned() && to->isMutable && isPlace(value) && !requireMutable(value, "change what is behind"))
    {
        return errorExpr(value->range);
    }
    return convert(value, isLent ? Conversion::Lend : Conversion::Relax, type);
}

Expr* Checker::upcast(Expr* value, const Type* type)
{
    const Type* from = value->type;
    if (!from->is(TypeKind::Pointer) || !(type->is(TypeKind::Pointer) || type->is(TypeKind::InterfacePointer)) ||
        (type->isMutable && !from->isMutable) || from->isRaw() != type->isRaw() || (type->isOwned() && !from->isOwned()))
    {
        return nullptr;
    }
    const auto lend = [&](Expr* pointer, const Type* target) { return pointer->type == target ? pointer : relax(pointer, target); };
    if (type->is(TypeKind::InterfacePointer))
    {
        if (!hasMethodsOf(from->element, *type->element->info))
        {
            return nullptr;
        }
        Expr* result = convert(lend(value, types.pointer(from->element, type->isMutable, type->ownership)), Conversion::Implement, type);
        result->table = isAbstract(from) || isAbstract(type) ? nullptr : tableOf(from->element, type->element);
        return result;
    }
    if (from->element == type->element || !derivesFrom(from->element, type->element))
    {
        return nullptr;
    }
    if (type->isOwned() && type->element->structure->isCpp && !type->element->structure->endsVirtually)
    {
        errorWithHint(value->range,
            std::format("C++ cannot end a '{}' that is known only as '{}'", from->element->name, type->element->name),
            std::format("the destructor of '{}' would have to be virtual", type->element->name));
        return errorExpr(value->range);
    }
    return convert(lend(value, types.pointer(from->element, type->isMutable, type->ownership)), Conversion::Upcast, type);
}

Expr* Checker::tryCoerce(Expr* value, const Type* type)
{
    const Type* from = value->type;
    if (type->isError() || from->isError())
    {
        return errorExpr(value->range);
    }
    if (value->isUntyped)
    {
        if (type->is(TypeKind::Optional) || type->is(TypeKind::Result))
        {
            Expr* inner = tryCoerce(value, type->element);
            return inner == nullptr || inner->kind == ExprKind::Error
                ? inner
                : convert(inner, type->is(TypeKind::Optional) ? Conversion::Wrap : Conversion::Succeed, type);
        }
        return coerceLiteral(value, type);
    }
    if (from == type)
    {
        return value;
    }
    if (value->kind == ExprKind::Address && from->is(TypeKind::Pointer) && type->is(TypeKind::Pointer) && !type->isOwned() &&
        type->element != from->element && isNarrowed(value->a) && value->a->a->type == type->element)
    {
        // '&x' leads to the value in 'x' after a test, but here the whole optional is wanted.
        return tryCoerce(make(ExprKind::Address, types.pointer(type->element, from->isMutable), value->range, value->a->a), type);
    }
    if (type == coreType("Format") && (from == types.text || from == coreType("string") || isCppText(value)))
    {
        // 'printLine(name)' writes the same as 'printLine("{name}")'.
        return formatOf(value, value->range);
    }
    if (value->kind == ExprKind::Null)
    {
        if (type->is(TypeKind::Optional))
        {
            return make(ExprKind::Null, type, value->range);
        }
        if (!type->is(TypeKind::Result) || !type->element->is(TypeKind::Optional))
        {
            return nullptr;
        }
    }
    if (from->is(TypeKind::Never))
    {
        // Never gives a value, so any type will do.
        return make(ExprKind::Never, type, value->range, value);
    }
    if (value->kind == ExprKind::Integer && from->is(TypeKind::Integer) && widens(from, type))
    {
        return typedInteger(widened(*value->integer), type, value->range);
    }
    if (widens(from, type))
    {
        return convert(value, Conversion::Widen, type);
    }
    if (relaxes(from, type))
    {
        return relax(value, type);
    }
    if (Expr* result = upcast(value, type))
    {
        return result;
    }
    if (from->is(TypeKind::Struct) && from->structure->isCpp && from->structure->isClass && type->is(TypeKind::Pointer) &&
        type->ownership == Ownership::Borrowed && !type->isMutable && isPlace(value))
    {
        // C++ takes the object itself for a reference, such as one that is a field.
        return tryCoerce(make(ExprKind::Address, types.pointer(from, false), value->range, value), type);
    }
    if (from->is(TypeKind::Function) && type->is(TypeKind::Function) && types.withOwnership(from, type->ownership) == type)
    {
        const bool isPlain = value->kind == ExprKind::Function;
        if (!isPlain && (type->isRaw() || type->isOwned()))
        {
            return nullptr;
        }
        if (isPlain || value->kind == ExprKind::Closure)
        {
            Expr* result = program.arena.create<Expr>(*value);
            result->type = type;
            return result;
        }
        return convert(value, Conversion::Lend, type);
    }
    if (Expr* result = coerceText(value, type))
    {
        return result;
    }
    // The elements of a list that is written out need a place of their own.
    if ((value->kind == ExprKind::Array || value->kind == ExprKind::Fill) && type->is(TypeKind::Slice) && !type->isMutable &&
        !type->isRaw() && from->is(TypeKind::Array) && from->element == type->element && isCopyable(from->element))
    {
        const bool isFixed = isConstant(value) && !hasUnknown(value);
        return make(ExprKind::ArraySlice, type, value->range,
            isFixed ? globalValue(*makeGlobal("list", value), value->range) : temporary(value, "a list that is written here"));
    }
    if (from->is(TypeKind::Pointer) && !from->isOwned() && !from->isRaw() && from->element->is(TypeKind::Optional) && type->isNullable() &&
        type->element->is(TypeKind::Pointer) && type->element->ownership == Ownership::Borrowed &&
        type->element->element == from->element->element && (from->isMutable || !type->element->isMutable))
    {
        return convert(value, Conversion::Reach, type);
    }
    if (from->is(TypeKind::Array) && type == types.slice(from->element, false) && isPlace(value))
    {
        return requireAligned(value) ? make(ExprKind::ArraySlice, type, value->range, value) : errorExpr(value->range);
    }
    // A string literal ends with a zero byte, so C can read it.
    if (value->kind == ExprKind::String && type->is(TypeKind::Pointer) && !type->isMutable && !type->isOwned() &&
        type->element == types.char8)
    {
        Expr* text = make(ExprKind::String, type, value->range);
        text->text = value->text;
        return text;
    }
    if (type->is(TypeKind::Result) && !from->is(TypeKind::Void))
    {
        if (Expr* inner = tryCoerce(value, type->element))
        {
            return inner->kind == ExprKind::Error ? inner : convert(inner, Conversion::Succeed, type);
        }
    }
    if (type->is(TypeKind::Optional))
    {
        if (Expr* inner = tryCoerce(value, type->element))
        {
            return inner->kind == ExprKind::Error ? inner : convert(inner, Conversion::Wrap, type);
        }
    }
    return nullptr;
}

Expr* Checker::coerceText(Expr* value, const Type* type)
{
    const Type* owner = coreType("string");
    if (type == owner && value->kind == ExprKind::String)
    {
        // A capacity of 0 says that there is nothing to free.
        StructInfo& info = *owner->structure;
        resolveStruct(info);
        const Type* pointer = info.fields[0].type;
        Expr* text = make(ExprKind::String, pointer, value->range);
        text->text = value->text;
        Expr* result = structExpr(owner, {text, numberExpr(value->text.size(), types.usize), numberExpr(0, types.usize)});
        result->range = value->range;
        return result;
    }
    const bool isView = type->is(TypeKind::Slice) && !type->isMutable && !type->isOwned();
    value = isView ? objectOf(value) : value;
    return isView && itemOf(value->type) == type->element ? viewOf(value) : nullptr;
}

Expr* Checker::objectOf(Expr* value)
{
    const Type* type = value->type;
    const bool isObject = type->is(TypeKind::Pointer) && !type->isRaw() && type->element->is(TypeKind::Struct) &&
        type->element->structure->isCpp && !isOpaque(type->element) && type->element->structure->isClass;
    return isObject ? followPointer(value) : value;
}

bool Checker::isCppText(Expr* value)
{
    const Type* type = objectOf(value)->type;
    return type->is(TypeKind::Struct) && type->structure->isCpp && itemOf(type) == types.char8;
}

Expr* Checker::coerce(Expr* value, const Type* type)
{
    if (Expr* result = tryCoerce(value, type))
    {
        return result;
    }
    const Type* from = value->type;
    std::string found = value->isUntyped ? describeLiteral(value)
        : value->kind == ExprKind::Null  ? "null"
        : from->is(TypeKind::Void)       ? "nothing"
                                         : withArticle(from);
    std::string hint;
    if (type == coreType("Format") && isWritable(from))
    {
        hint = "write \"{name}\", or \"{(expression)}\"";
    }
    else if (from->is(TypeKind::Optional) && from->element == type)
    {
        hint = "it can be null; check it first, or use '\?\?'";
    }
    else if (from->is(TypeKind::Result))
    {
        hint = "it can be an error; write 'try' before it or 'catch' after it";
    }
    else if (!value->isUntyped && castable(from, type))
    {
        hint = std::format("write 'cast<{}>(...)' to convert it with a check", toString(type));
    }
    else if (from->is(TypeKind::Array) && type->is(TypeKind::Slice) && from->element == type->element)
    {
        hint = type->isMutable ? "write '&var name[..]'" : "store it in a variable first";
    }
    else if (from->is(TypeKind::Pointer) && from->element->is(TypeKind::Array) && type->is(TypeKind::Slice) &&
        from->element->element == type->element)
    {
        hint = type->isMutable ? "write '[..]' behind the name, as in '&var name[..]'" : "write 'name[..]'";
    }
    else if (toString(from) == toString(type))
    {
        hint = "they have the same name, but are from different modules";
    }
    else if (from->is(TypeKind::Pointer) && type->is(TypeKind::InterfacePointer) && !hasMethodsOf(from->element, *type->element->info))
    {
        hint = std::format("'{}' does not declare '{}'", toString(from->element), type->element->name);
    }
    else if (from->isReference() && type->isReference() && type->isOwned() && !from->isOwned())
    {
        hint = value->kind == ExprKind::Closure ? "write 'own' before its parameters, so that it owns what it uses"
                                                : "this one only borrows the value, and here somebody has to own it";
    }
    else if (from->isReference() && type->isReference() && type->isMutable && !from->isMutable)
    {
        hint = "this one can only read";
    }
    else if (type == coreType("string") && from == types.text)
    {
        hint = "write 'string(...)' to make a copy that owns its text";
    }
    else if (from->is(TypeKind::Pointer) && from->element == type)
    {
        hint = "write '*' before it for the value it points to";
    }
    else if (type->is(TypeKind::Pointer) && type->element == from)
    {
        hint = type->isOwned() ? std::format("write 'new {}(...)' to make one on the heap", toString(from))
            : type->isMutable  ? "write '&var' before it"
                               : "write '&' before it";
    }
    errorWithHint(value->range, std::format("expected {}, found {}", withArticle(type), found), hint);
    return errorExpr(value->range);
}

std::string Checker::describeLiteral(const Expr* value)
{
    return value->kind == ExprKind::Float      ? "a number with a fraction"
        : value->type->is(TypeKind::Character) ? "a character"
                                               : "a whole number";
}

bool Checker::castable(const Type* from, const Type* to)
{
    if (from->is(TypeKind::Integer) && isPlainEnum(to))
    {
        return true;
    }
    if (isPlainEnum(from) && to->is(TypeKind::Integer))
    {
        return true;
    }
    if (from->isRow() && to->isRow() && from->length == to->length)
    {
        // An array and a vector have the same elements.
        return from->element == to->element ||
            (from->is(TypeKind::Vector) && to->is(TypeKind::Vector) && castable(from->element, to->element));
    }
    const auto isPlain = [this](const Type* type) { return isNumeric(type) || type->is(TypeKind::Character); };
    return isPlain(from) && isPlain(to) && !(from->is(TypeKind::Character) && isNumeric(to) && !isIntegral(to)) &&
        !(isNumeric(from) && !isIntegral(from) && to->is(TypeKind::Character));
}

bool Checker::unify(Expr*& left, Expr*& right)
{
    if (left->isUntyped && right->isUntyped)
    {
        // An integer literal next to a float literal becomes a float.
        if (left->kind != right->kind)
        {
            (left->kind == ExprKind::Float ? right : left) = asReal(left->kind == ExprKind::Float ? right : left);
        }
        if (left->type != right->type)
        {
            error(right->range, "a character and a number do not mix");
            return false;
        }
        left = settle(left);
        right = settle(right);
        // `0..3000000000` needs the wider of the two.
        if (left->type != right->type)
        {
            if (Expr* wider = tryCoerce(right, left->type))
            {
                right = wider;
            }
            else
            {
                left = coerce(left, right->type);
            }
        }
        return left->kind != ExprKind::Error && right->kind != ExprKind::Error;
    }
    if (left->isUntyped)
    {
        left = coerce(left, right->type);
    }
    else if (right->isUntyped)
    {
        right = coerce(right, left->type);
    }
    else if (Expr* wider = tryCoerce(right, left->type))
    {
        right = wider;
    }
    else if (Expr* other = tryCoerce(left, right->type))
    {
        left = other;
    }
    else
    {
        std::string hint;
        if (left->type->is(TypeKind::Integer) && right->type->is(TypeKind::Integer))
        {
            hint = "one is signed and the other is not, or neither holds every value of the other; "
                   "use 'cast'";
        }
        else if (castable(left->type, right->type))
        {
            hint = "use 'cast' on one of them";
        }
        errorWithHint(
            {left->range.begin, right->range.end}, std::format("{} and {} do not mix", quoted(left->type), quoted(right->type)), hint);
        return false;
    }
    return left->kind != ExprKind::Error && right->kind != ExprKind::Error;
}

Expr* Checker::asReal(Expr* integer)
{
    APFloat real(APFloat::IEEEquad());
    real.convertFromAPInt(*integer->integer, true, APFloat::rmNearestTiesToEven);
    Expr* result = realExpr(real, types.float64, integer->range);
    result->isUntyped = true;
    return result;
}

} // namespace tempra
