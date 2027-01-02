#include "semantic/Checker.h"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace tempra
{

bool Checker::isShift(BinaryOperator op)
{
    return op == BinaryOperator::ShiftLeft || op == BinaryOperator::ShiftRight;
}

bool Checker::isComparison(BinaryOperator op)
{
    return op >= BinaryOperator::Equal && op <= BinaryOperator::GreaterEqual;
}

bool Checker::isBitwise(BinaryOperator op)
{
    return op == BinaryOperator::BitAnd || op == BinaryOperator::BitOr || op == BinaryOperator::BitXor;
}

bool Checker::isWrapping(BinaryOperator op)
{
    return op == BinaryOperator::WrapAdd || op == BinaryOperator::WrapSubtract || op == BinaryOperator::WrapMultiply;
}

Expr* Checker::checkUnary(const UnaryExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    switch (node.op)
    {
    case UnaryOperator::Try: return checkTry(node, wanted);
    case UnaryOperator::Comptime:
    {
        const Body outer = enterComptime();
        Expr* value = checkValue(node.operand, wanted);
        if (wanted != nullptr && value->isUntyped)
        {
            if (Expr* literal = tryCoerce(value, wanted))
            {
                value = literal;
            }
        }
        value = settle(value);
        body = outer;
        value = computeConstant(value, node.operand, "this value");
        if (body.function == nullptr || value->type->isNumber() || value->kind == ExprKind::Error || value->kind == ExprKind::Unknown ||
            value->kind == ExprKind::String)
        {
            return value;
        }
        // Not every use of it repeats a large value then.
        Expr* place = make(ExprKind::Global, value->type, range);
        place->global = makeGlobal("comptime", value);
        return place;
    }
    case UnaryOperator::Unsafe:
    {
        const bool outer = std::exchange(body.inUnsafe, true);
        Expr* value = checkValue(node.operand, wanted);
        body.inUnsafe = outer;
        return value;
    }
    case UnaryOperator::Address: return checkAddress(node, false);
    case UnaryOperator::MutableAddress: return checkAddress(node, true);
    case UnaryOperator::Dereference:
    {
        Expr* pointer = settle(checkValue(node.operand, nullptr));
        if (pointer->type->isError())
        {
            return errorExpr(range);
        }
        if (!pointer->type->is(TypeKind::Pointer))
        {
            errorWithHint(range, std::format("'*' needs a pointer, found {}", quoted(pointer->type)),
                pointer->type->is(TypeKind::Optional) ? "check first that it is not null, or give another value with '\?\?'"
                                                      : "remove the '*'");
            return errorExpr(range);
        }
        if (pointer->type->isRaw() && !body.inUnsafe)
        {
            errorWithHint(range, "reading through a raw pointer is unsafe", "write 'unsafe' before it")
                .note("the compiler cannot check whether it still points to a value")
                .explain("unsafe-code");
        }
        if (pointer->type->element->is(TypeKind::Void))
        {
            error(range, "a pointer to 'void' has no value").help("convert it first, as in 'cast<raw *int32>(pointer)'");
            return errorExpr(range);
        }
        if (isOpaque(pointer->type->element))
        {
            error(range, "C hides what is in {}, so only its address can be used", quoted(pointer->type->element))
                .help("pass the pointer on to a function of C");
            return errorExpr(range);
        }
        return make(ExprKind::Dereference, pointer->type->element, range, pointer);
    }
    default: break;
    }

    Expr* value = checkValue(node.operand, wanted);
    const Type* type = value->type;
    if (type->isError())
    {
        return errorExpr(range);
    }
    if (Expr* object = objectOf(value); !value->isUntyped && infoOf(object->type) != nullptr)
    {
        if (Expr* call = callOperator(spelling(node.op), object, {}, range))
        {
            return call;
        }
    }
    const Type* lane = laneOf(type);
    const bool valid = node.op == UnaryOperator::Negate ? isNumeric(lane)
        : node.op == UnaryOperator::Complement          ? isIntegral(lane)
                                                        : lane->is(TypeKind::Bool);
    if (!valid)
    {
        explainOperator(
            error(range, "'{}' does not work on {}", spelling(node.op), value->isUntyped ? describeLiteral(value) : quoted(type)),
            spelling(node.op), value, nullptr);
        return errorExpr(range);
    }
    if (node.op == UnaryOperator::Negate && isAbstract(lane) && !isReal(lane))
    {
        errorWithHint(range, std::format("{} may have no negative numbers", quoted(type)),
            "subtract from 0, which stops the program if there are none");
        return errorExpr(range);
    }
    if (node.op == UnaryOperator::Negate && lane->is(TypeKind::Integer) && !value->isUntyped && !lane->isSigned)
    {
        errorWithHint(range, std::format("{} cannot be negative", quoted(type)),
            "use a signed type such as 'int32', or write '0 -% x' for the bit pattern")
            .explain("number-range");
        return errorExpr(range);
    }
    if (value->kind == ExprKind::Integer)
    {
        APSInt number = *value->integer;
        if (node.op == UnaryOperator::Not)
        {
            return booleanExpr(!number.getBoolValue(), range);
        }
        if (node.op == UnaryOperator::Complement)
        {
            number = APSInt(~number, number.isUnsigned());
        }
        else if (!value->isUntyped && number.isMinSignedValue())
        {
            error(range, "the result does not fit in {}", quoted(type))
                .help("use a wider type, or an operator that wraps around, such as '+%'")
                .explain("number-range");
            return errorExpr(range);
        }
        else
        {
            number = APSInt(-static_cast<const APInt&>(number), number.isUnsigned());
        }
        Expr* result = integerExpr(number, type, range);
        result->isUntyped = value->isUntyped;
        return result;
    }
    if (value->kind == ExprKind::Float)
    {
        APFloat number = *value->real;
        number.changeSign();
        Expr* result = realExpr(number, type, range);
        result->isUntyped = value->isUntyped;
        result->text = value->text;
        return result;
    }
    Expr* result = make(ExprKind::Unary, type, range, value);
    result->unary = node.op;
    return result;
}

Expr* Checker::checkAddress(const UnaryExpr& node, bool isMutable)
{
    const SourceRange range = rangeOf(&node);
    if (const auto* slice = as<SliceExpr>(node.operand))
    {
        if (!isMutable)
        {
            errorWithHint(range, "a slice already points to its elements", "remove '&'");
            return errorExpr(range);
        }
        return checkSlice(*slice, true);
    }
    // After a test, the address is that of the value in an optional, unless somebody wants the other.
    Expr* value = known(settle(checkPlace(node.operand)));
    if (value->type->isError())
    {
        return errorExpr(range);
    }
    if (!isPlace(value) && !isMutable)
    {
        value = temporary(value); // The checks of memory see to it that nobody keeps it too long.
    }
    else if (!isPlace(value))
    {
        errorWithHint(range, "this is a temporary value and has no address", "store it in a variable first");
        return errorExpr(range);
    }
    if ((isMutable && !requireMutable(value, "take a mutable address of")) || !requireAligned(value))
    {
        return errorExpr(range);
    }
    if (isMutable)
    {
        forget(value);
    }
    const Type* type =
        value->type->is(TypeKind::Interface) ? types.interfacePointer(value->type, isMutable) : types.pointer(value->type, isMutable);
    return make(ExprKind::Address, type, range, value);
}

bool Checker::needsType(const Node* node)
{
    const auto* call = as<CallExpr>(node);
    return as<VariantExpr>(call != nullptr ? call->callee : node) != nullptr || dotOf(node) != nullptr;
}

const ImpliedType* Checker::dotOf(const Node* node)
{
    if (const auto* made = as<NewExpr>(node))
    {
        return made->literal != nullptr ? dotOf(made->literal) : as<ImpliedType>(made->type);
    }
    const auto* literal = as<StructLiteral>(node);
    const auto* call = as<CallExpr>(node);
    return as<ImpliedType>(literal != nullptr ? literal->type : call != nullptr ? call->callee : nullptr);
}

const Type* Checker::impliedType(const ImpliedType& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    if (wanted == nullptr)
    {
        errorWithHint(range, "the type that this '.' stands for is not known here", "write its name, as in 'Point { x = 1 }' or 'Point(1)'")
            .note("a '.' takes the type from a declaration, a parameter, a result or a field")
            .explain("cannot-infer");
        return types.error;
    }
    if (wanted->isError())
    {
        return wanted;
    }
    if (wanted->is(TypeKind::Pointer) || wanted->is(TypeKind::InterfacePointer))
    {
        const bool isMade = wanted->isOwned() && wanted->is(TypeKind::Pointer);
        errorWithHint(range, std::format("expected {}, but this creates a value, not a pointer", quoted(wanted)),
            isMade                  ? "write 'new' in front of the '.'"
                : wanted->isOwned() ? "write 'new' and the name of a type that implements this interface"
                                    : "store the value in a variable first, and pass '&' and its name")
            .explain("type-mismatch");
        return types.error;
    }
    if (const TypeInfo* info = infoOf(wanted); noted != nullptr && info != nullptr && info->module != nullptr)
    {
        const SourceRange place = placeOfType(*info);
        const std::string_view name = info->module->file != nullptr && place.end != 0 ? info->module->file->text(place) : info->name;
        noteUse(range, {.kind = NameKind::Type, .name = std::string(name), .module = info->module, .range = place, .type = wanted});
    }
    return wanted;
}

bool Checker::mayImply(const Node* node, const Type* type)
{
    if (const auto* made = as<NewExpr>(node))
    {
        if (!type->is(TypeKind::Pointer) || !type->isOwned())
        {
            return false;
        }
        type = type->element;
        node = made->literal;
        if (node == nullptr)
        {
            return type->is(TypeKind::Struct) && !type->structure->isUnfinished;
        }
    }
    if (!type->is(TypeKind::Struct) || type->structure->isClass)
    {
        return false;
    }
    resolveStruct(*type->structure);
    if (const auto* literal = as<StructLiteral>(node))
    {
        return std::ranges::all_of(literal->fields,
            [&](const FieldValue& each) { return std::ranges::contains(type->structure->fields, each.name.text, &Field::name); });
    }
    infoOf(type);
    return !type->structure->constructors.empty() || type->structure->isCpp || as<CallExpr>(node)->arguments.empty();
}

Expr* Checker::checkBinary(const BinaryExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    switch (node.op)
    {
    case BinaryOperator::And:
    case BinaryOperator::Or:
    {
        const bool isAnd = node.op == BinaryOperator::And;
        const size_t scope = body.locals.size();
        const bool endsNames = isAnd && !namingConditions.contains(&node);
        if (endsNames)
        {
            allowNames(&node);
        }
        Expr* left = checkCondition(node.left);
        const ConditionFacts facts = factsOf(left);
        const Facts before = body.present;
        const bool reachable = body.isReachable;
        body.present = unite(before, isAnd ? facts.whenTrue : facts.whenFalse);
        Expr* right = checkCondition(node.right);
        // The right side may not run, so nothing it does is certain.
        body.present = before;
        body.isReachable = reachable;
        if (endsNames)
        {
            body.locals.resize(scope);
            namingConditions.erase(&node); // It may be checked again, for other types.
        }
        if (left->kind == ExprKind::Error || right->kind == ExprKind::Error)
        {
            return errorExpr(range);
        }
        return make(isAnd ? ExprKind::And : ExprKind::Or, types.boolean, range, left, right);
    }
    case BinaryOperator::Coalesce: return checkCoalesce(node, wanted);
    default: break;
    }
    const Type* operand = isComparison(node.op) ? nullptr : wanted;
    if (isComparison(node.op) && needsType(node.left) && !needsType(node.right))
    {
        Expr* right = checkValue(node.right, nullptr);
        return binaryOperation(node.op, checkValue(node.left, right->type), right, range);
    }
    Expr* left = checkValue(node.left, operand);
    const Type* other = isShift(node.op) ? nullptr : needsType(node.right) || left->type->is(TypeKind::Vector) ? left->type : operand;
    Expr* right = checkValue(node.right, other);
    return binaryOperation(node.op, left, right, range);
}

Expr* Checker::binaryOperation(BinaryOperator op, Expr* left, Expr* right, SourceRange range)
{
    if (left->type->isError() || right->type->isError())
    {
        return errorExpr(range);
    }
    if (isComparison(op) && left->type != right->type && left->kind != ExprKind::Null && right->kind != ExprKind::Null)
    {
        // A list can be compared with a slice, and a string with a str.
        const auto view = [&](Expr*& side) { side = !side->isUntyped && itemOf(side->type) != nullptr ? viewOf(side) : side; };
        view(left);
        view(right);
    }
    if (Expr* call = callOverloaded(op, left, right, range))
    {
        return call;
    }
    if (isShift(op))
    {
        return shift(op, left, right, range);
    }
    const bool isNullTest = left->kind == ExprKind::Null || right->kind == ExprKind::Null;
    if (isNullTest)
    {
        Expr*& other = left->kind == ExprKind::Null ? right : left;
        Expr*& null = left->kind == ExprKind::Null ? left : right;
        if ((op != BinaryOperator::Equal && op != BinaryOperator::NotEqual) || other->kind == ExprKind::Null)
        {
            error(range, "'null' can only be compared with an optional value")
                .help("use '==' or '!=', with a value of a type such as '?int32'")
                .explain("optional");
            return errorExpr(range);
        }
        other = settle(other);
        if (!other->type->is(TypeKind::Optional))
        {
            error(other->range, "this is never null, because its type is {}", quoted(other->type))
                .help("remove the comparison")
                .note("only a type with '?' can be null")
                .explain("optional");
            return errorExpr(range);
        }
        null = make(ExprKind::Null, other->type, null->range);
    }
    else if (left->type->is(TypeKind::Vector) != right->type->is(TypeKind::Vector))
    {
        // The number goes with every element.
        Expr*& number = left->type->is(TypeKind::Vector) ? right : left;
        const Type* vector = left->type->is(TypeKind::Vector) ? left->type : right->type;
        if (!number->isUntyped && !isNumeric(number->type) && !number->type->is(TypeKind::Bool))
        {
            error(range, "{} and {} cannot be compared", quoted(left->type), quoted(right->type))
                .help("convert one of them with 'cast'")
                .explain("mixed-types");
            return errorExpr(range);
        }
        number = coerce(number, vector->element);
        if (number->kind == ExprKind::Error)
        {
            return number;
        }
        number = make(ExprKind::Fill, vector, number->range, number);
    }
    else if (op == BinaryOperator::Add && isText(left->type) != isText(right->type))
    {
        explainOperator(
            error(range, "a text cannot be combined with {} by '+'", describe(isText(left->type) ? right : left)), "+", left, right);
        return errorExpr(range);
    }
    else if (left->isUntyped && right->isUntyped)
    {
        return literalOperation(op, left, right, range);
    }
    else if (!unify(left, right))
    {
        return errorExpr(range);
    }

    const Type* type = left->type;
    const bool isEquality = op == BinaryOperator::Equal || op == BinaryOperator::NotEqual;
    const Type* lane = laneOf(type);
    const bool isInteger = isIntegral(lane);
    const bool isNumber = isNumeric(lane);
    if (type->is(TypeKind::Vector) && isComparison(op) && !isEquality)
    {
        errorWithHint(range, std::format("'{}' gives a single bool, but a vector has several elements", spelling(op)),
            "use the functions of 'std.vectors', which compare each element");
        return errorExpr(range);
    }
    const bool valid = isNullTest        ? true
        : isEquality                     ? isComparable(type)
        : isComparison(op)               ? isNumber || type->is(TypeKind::Character)
        : isBitwise(op)                  ? isInteger || lane->is(TypeKind::Bool)
        : isWrapping(op)                 ? isInteger
        : op == BinaryOperator::Subtract ? isNumber || type->is(TypeKind::Character)
                                         : isNumber;
    if (!valid)
    {
        explainOperator(error(range, "'{}' does not work on {}", spelling(op), quoted(type)), spelling(op), left, right);
        return errorExpr(range);
    }
    const Type* resultType = isComparison(op) ? types.boolean : type;
    if (type->is(TypeKind::Character) && !isComparison(op))
    {
        // The distance between two characters is a number.
        resultType = types.find(type->bits == 8 ? "uint8" : type->bits == 16 ? "uint16" : "uint32");
    }
    if (left->kind == ExprKind::Integer && right->kind == ExprKind::Integer)
    {
        return foldIntegers(op, *left->integer, *right->integer, resultType, range);
    }
    const Expr* divisor = right->kind == ExprKind::Fill ? right->a : right;
    if ((op == BinaryOperator::Divide || op == BinaryOperator::Remainder) && divisor->kind == ExprKind::Integer &&
        divisor->integer->isZero())
    {
        error(right->range, "this divides by zero").help("check the divisor first, or use another number");
        return errorExpr(range);
    }
    Expr* result = make(ExprKind::Binary, resultType, range, left, right);
    result->binary = op;
    return result;
}

Expr* Checker::callOverloaded(BinaryOperator op, Expr* left, Expr* right, SourceRange range)
{
    using enum BinaryOperator;
    const bool isOrdered = op == Less || op == LessEqual || op == Greater || op == GreaterEqual;
    const std::string_view method = op == NotEqual ? "==" : isOrdered ? "<=>" : spelling(op);
    if (Expr* object = objectOf(left); object != left && !methodsOf(object->type, method).empty())
    {
        left = object;
    }
    const auto hasOperator = [&](const Expr* side, std::string_view name)
    { return !side->isUntyped && side->kind != ExprKind::Null && infoOf(side->type) != nullptr && !methodsOf(side->type, name).empty(); };
    const auto negated = [&](Expr* value)
    {
        if (value->kind == ExprKind::Error)
        {
            return value;
        }
        Expr* result = make(ExprKind::Unary, types.boolean, range, value);
        result->unary = UnaryOperator::Not;
        return result;
    };
    if (op == NotEqual)
    {
        return hasOperator(left, "==") ? negated(callOperator("==", left, {right}, range)) : nullptr;
    }
    const std::string_view question = op == Less ? "isLess" : op == LessEqual ? "isAtMost" : op == Greater ? "isGreater" : "isAtLeast";
    if (op == Less || op == LessEqual || op == Greater || op == GreaterEqual)
    {
        const auto isText = [&](const Expr* side) { return side->type->is(TypeKind::Slice) && side->type->element == types.char8; };
        Expr* order = nullptr;
        if (isText(left) && isText(right))
        {
            order = make(ExprKind::Call, coreType("Order"), range, functionValue(*coreFunction("compareTexts"), range, true));
            order->items = program.arena.copy(std::vector{coerce(left, types.text), coerce(right, types.text)});
        }
        else if (hasOperator(left, "<=>"))
        {
            order = callOperator("<=>", left, {right}, range);
        }
        if (order == nullptr || order->kind == ExprKind::Error)
        {
            return order;
        }
        Function& answer = *infoOf(coreType("Order"))->methods.at(question)[0];
        return make(ExprKind::Call, types.boolean, range, functionValue(answer, range, true), temporary(order));
    }
    return hasOperator(left, spelling(op)) ? callOperator(spelling(op), left, {right}, range) : nullptr;
}

bool Checker::isText(const Type* type)
{
    return type == types.text || type == coreType("string");
}

std::string Checker::describe(const Expr* value)
{
    return value->isUntyped ? describeLiteral(value) : quoted(value->type);
}

void Checker::explainOperator(Report report, std::string_view sign, const Expr* left, const Expr* right)
{
    const Type* const type = left->type;
    if (isText(type) || (right != nullptr && isText(right->type)))
    {
        if (sign == "+" && right != nullptr)
        {
            const auto part = [&](const Expr* value)
            {
                const std::string code = shown(value->range);
                return value->kind == ExprKind::String && code.size() > 2 && code.starts_with('"') ? code.substr(1, code.size() - 2)
                    : value->isUntyped && !value->type->is(TypeKind::Character)                    ? code
                    : code == "..." || code.contains('"')                                          ? std::string("{value}")
                                                                                                   : "{" + code + "}";
            };
            report.help("write both in one text: \"{}{}\"", part(left), part(right)).explain("text-format");
        }
        return;
    }
    if (type->is(TypeKind::Optional) || (right != nullptr && right->type->is(TypeKind::Optional)))
    {
        const std::string code = shown((type->is(TypeKind::Optional) ? left : right)->range);
        report.help("check first that '{}' is not null, or give a value for null, as in '({} \?\? 0)'", code, code).explain("optional");
        return;
    }
    if (type->is(TypeKind::Result))
    {
        report.help("write 'try' before the call, or 'catch (e) ...' after it").explain("unhandled-error");
        return;
    }
    if (sign == "!" && type->is(TypeKind::Integer))
    {
        report.help("write '{} == 0', or '~' to flip all bits", shown(left->range)).explain("condition");
        return;
    }
    if (type->is(TypeKind::Struct) && !type->structure->isCpp && sign != "!")
    {
        report.help("define 'operator{}' in '{}'",
            sign == "<" || sign == "<=" || sign == ">" || sign == ">=" ? "<=>"
                : sign == "!="                                         ? "=="
                                                                       : sign,
            type->structure->name);
        return;
    }
    if (type->is(TypeKind::Parameter))
    {
        report
            .help("ask for an interface that has the operator, as in '{} : {}'", type->name,
                sign == "==" || sign == "!="                         ? "Equatable"
                    : sign.starts_with('<') || sign.starts_with('>') ? "Ordered"
                                                                     : "Number")
            .note("generic code can use only what every type for '{}' has", type->name)
            .explain("missing-interface");
    }
}

Expr* Checker::shift(BinaryOperator op, Expr* left, Expr* right, SourceRange range)
{
    const bool isLiteral = left->isUntyped && right->isUntyped;
    if (!isLiteral)
    {
        left = settle(left);
    }
    right = settle(right);
    if (left->kind == ExprKind::Error || right->kind == ExprKind::Error)
    {
        return errorExpr(range);
    }
    const Type* lane = laneOf(left->type);
    const Type* count = laneOf(right->type);
    if (right->type->is(TypeKind::Vector) && (!left->type->is(TypeKind::Vector) || left->type->length != right->type->length))
    {
        error(range, "{} and {} cannot be combined", quoted(left->type), quoted(right->type))
            .help("convert one of them with 'cast'")
            .explain("mixed-types");
        return errorExpr(range);
    }
    if (!isIntegral(lane) || left->kind == ExprKind::Float || !isIntegral(count))
    {
        error(range, "'{}' works only on integers", spelling(op))
            .help("convert the value with 'cast<int64>(...)' first")
            .explain("mixed-types");
        return errorExpr(range);
    }
    const unsigned width = isLiteral ? 128 : isAbstract(lane) ? 8 : lane->bits;
    if (right->kind == ExprKind::Integer)
    {
        if (right->integer->isNegative() || right->integer->getActiveBits() > 32 || right->integer->getZExtValue() >= width)
        {
            error(right->range, "a shift of a {}-bit value must be less than {}", width, width)
                .help("convert the value to a wider type first, or shift by less");
            return errorExpr(range);
        }
        if (left->kind == ExprKind::Integer)
        {
            const auto places = static_cast<unsigned>(right->integer->getZExtValue());
            const APSInt& value = *left->integer;
            const APSInt result = op == BinaryOperator::ShiftLeft ? value << places : value >> places;
            Expr* expr = integerExpr(result, left->type, range);
            expr->isUntyped = isLiteral;
            if (isLiteral && result.getSignificantBits() > 129)
            {
                error(range, "no integer type can hold the result")
                    .help("use smaller numbers, or a float such as '1e30'")
                    .explain("number-range");
                return errorExpr(range);
            }
            return expr;
        }
    }
    Expr* result = make(ExprKind::Binary, left->type, range, left, right);
    result->binary = op;
    return result;
}

Expr* Checker::literalOperation(BinaryOperator op, Expr* left, Expr* right, SourceRange range)
{
    const bool characters = left->type->is(TypeKind::Character) || right->type->is(TypeKind::Character);
    if (characters)
    {
        if (!unify(left, right))
        {
            return errorExpr(range);
        }
        return binaryOperation(op, left, right, range);
    }
    if (left->kind == ExprKind::Integer && right->kind == ExprKind::Integer)
    {
        const Type* const natural = left->natural == right->natural ? left->natural : nullptr;
        Expr* result = foldIntegers(op, *left->integer, *right->integer, isComparison(op) ? types.boolean : types.int32, range, true);
        if (result->kind == ExprKind::Integer && !isComparison(op))
        {
            result->isUntyped = true;
            const bool keeps = natural != nullptr && fits(*result->integer, natural);
            result->natural = keeps ? natural : nullptr;
            if (result->integer->getSignificantBits() > 129)
            {
                error(range, "no integer type can hold the result")
                    .help("use smaller numbers, or a float such as '1e30'")
                    .explain("number-range");
                return errorExpr(range);
            }
        }
        return result;
    }
    if (left->kind == ExprKind::Integer)
    {
        left = asReal(left);
    }
    if (right->kind == ExprKind::Integer)
    {
        right = asReal(right);
    }
    APFloat value = *left->real;
    const APFloat& other = *right->real;
    constexpr auto rounding = APFloat::rmNearestTiesToEven;
    using enum BinaryOperator;
    switch (op)
    {
    case Add: value.add(other, rounding); break;
    case Subtract: value.subtract(other, rounding); break;
    case Multiply: value.multiply(other, rounding); break;
    case Divide: value.divide(other, rounding); break;
    case Remainder: value.mod(other); break;
    case Equal: return booleanExpr(value == other, range);
    case NotEqual: return booleanExpr(value != other, range);
    case Less: return booleanExpr(value < other, range);
    case LessEqual: return booleanExpr(value <= other, range);
    case Greater: return booleanExpr(value > other, range);
    case GreaterEqual: return booleanExpr(value >= other, range);
    default: error(range, "'{}' does not work on numbers with a fraction", spelling(op)).help("use whole numbers"); return errorExpr(range);
    }
    if (!value.isFinite())
    {
        error(range, "this has no finite result").help("check the calculation, which divides by zero or grows too large");
        return errorExpr(range);
    }
    Expr* result = realExpr(value, types.float64, range);
    result->isUntyped = true;
    return result;
}

Expr* Checker::foldIntegers(BinaryOperator op, const APSInt& left, const APSInt& right, const Type* type, SourceRange range, bool isLiteral)
{
    using enum BinaryOperator;
    bool overflow = false;
    APInt value;
    const bool isSigned = left.isSigned();
    switch (op)
    {
    case Equal: return booleanExpr(left == right, range);
    case NotEqual: return booleanExpr(left != right, range);
    case Less: return booleanExpr(left < right, range);
    case LessEqual: return booleanExpr(left <= right, range);
    case Greater: return booleanExpr(left > right, range);
    case GreaterEqual: return booleanExpr(left >= right, range);
    case Add: value = isSigned ? left.sadd_ov(right, overflow) : left.uadd_ov(right, overflow); break;
    case Subtract: value = isSigned ? left.ssub_ov(right, overflow) : left.usub_ov(right, overflow); break;
    case Multiply: value = isSigned ? left.smul_ov(right, overflow) : left.umul_ov(right, overflow); break;
    case WrapAdd: value = static_cast<const APInt&>(left) + right; break;
    case WrapSubtract: value = static_cast<const APInt&>(left) - right; break;
    case WrapMultiply: value = static_cast<const APInt&>(left) * right; break;
    case BitAnd: value = static_cast<const APInt&>(left) & right; break;
    case BitOr: value = static_cast<const APInt&>(left) | right; break;
    case BitXor: value = static_cast<const APInt&>(left) ^ right; break;
    case Divide:
    case Remainder:
        if (right.isZero())
        {
            error(range, "this divides by zero").help("check the divisor first, or use another number");
            return errorExpr(range);
        }
        if (op == Divide)
        {
            value = isSigned ? left.sdiv_ov(right, overflow) : left.udiv(right);
        }
        else
        {
            value = isSigned ? left.srem(right) : left.urem(right);
        }
        break;
    default: return errorExpr(range);
    }
    if (isWrapping(op) && isLiteral)
    {
        errorWithHint(range, std::format("'{}' needs a type whose range it can wrap around", spelling(op)),
            "use a variable with a type, such as 'uint32'");
        return errorExpr(range);
    }
    if (overflow)
    {
        error(range, "the result does not fit in {}", quoted(type))
            .help("use a wider type, or an operator that wraps around, such as '+%'")
            .explain("number-range");
        return errorExpr(range);
    }
    return integerExpr(APSInt(value, !isSigned), type, range);
}

bool Checker::isComparable(const Type* type)
{
    std::set<const Type*> visited;
    return isComparable(type, visited);
}

bool Checker::isComparable(const Type* type, std::set<const Type*>& visited)
{
    switch (type->kind)
    {
    case TypeKind::Bool:
    case TypeKind::Integer:
    case TypeKind::Float:
    case TypeKind::Character:
    case TypeKind::Pointer: return true;
    case TypeKind::Parameter: return hasInterface(*type->info, "Equatable");
    case TypeKind::Slice:
    case TypeKind::Array:
    case TypeKind::Vector:
    case TypeKind::Optional: return isComparable(type->element, visited);
    case TypeKind::Struct:
        if (equalityOf(type) != nullptr)
        {
            return true;
        }
        if (const Type* item = itemOf(type))
        {
            markMethodsUsed(type, "view");
            return isComparable(item, visited);
        }
        resolveStruct(*type->structure);
        // What a destructor takes care of is more than the values of the fields.
        if (!type->structure->hidden.empty() || type->structure->destructor != nullptr ||
            std::ranges::any_of(type->structure->fields, &Field::isShared))
        {
            return false;
        }
        // A slice in a struct may lead back to that struct.
        return !visited.insert(type).second ||
            std::ranges::all_of(type->structure->fields, [&](const Field& field) { return isComparable(field.type, visited); });
    case TypeKind::Enum:
        resolveEnum(*type->enumeration);
        return equalityOf(type) != nullptr || !visited.insert(type).second ||
            std::ranges::all_of(type->enumeration->variants, [&](const Variant& variant)
                { return std::ranges::all_of(variant.payload, [&](const Type* data) { return isComparable(data, visited); }); });
    default: return false;
    }
}

void Checker::markMethodsUsed(const Type* type, std::string_view name)
{
    for (Function* method : methodsOf(type, name))
    {
        markUsed(*method, {});
    }
}

Function* Checker::equalityOf(const Type* type)
{
    if (!type->is(TypeKind::Struct) && !type->is(TypeKind::Enum))
    {
        return nullptr;
    }
    for (Function* method : methodsOf(type, "=="))
    {
        resolveSignature(*method);
        if (method->type != nullptr && method->parameters.size() == 1 && method->parameters[0]->type == type &&
            method->parameters[0]->mode == PassMode::Read)
        {
            markUsed(*method, {});
            return method;
        }
    }
    return nullptr;
}

bool Checker::isHashable(const Type* type)
{
    std::set<const Type*> visited;
    return isHashable(type, visited);
}

bool Checker::isHashable(const Type* type, std::set<const Type*>& visited)
{
    switch (type->kind)
    {
    case TypeKind::Bool:
    case TypeKind::Integer:
    case TypeKind::Character:
    case TypeKind::Pointer: return true;
    case TypeKind::Parameter: return hasInterface(*type->info, "Hashable");
    case TypeKind::Slice:
    case TypeKind::Array:
    case TypeKind::Optional: return isHashable(type->element, visited);
    case TypeKind::Struct:
        if (hasInterface(*type->structure, "Hashable"))
        {
            markMethodsUsed(type, "hash");
            return true;
        }
        if (equalityOf(type) != nullptr || !isComparable(type))
        {
            return false;
        }
        if (const Type* item = itemOf(type))
        {
            return isHashable(item, visited);
        }
        return !visited.insert(type).second ||
            std::ranges::all_of(type->structure->fields, [&](const Field& field) { return isHashable(field.type, visited); });
    case TypeKind::Enum:
        if (hasInterface(*type->enumeration, "Hashable"))
        {
            return true;
        }
        resolveEnum(*type->enumeration);
        return equalityOf(type) == nullptr &&
            (!visited.insert(type).second ||
                std::ranges::all_of(type->enumeration->variants, [&](const Variant& variant)
                    { return std::ranges::all_of(variant.payload, [&](const Type* data) { return isHashable(data, visited); }); }));
    default: return false;
    }
}

Expr* Checker::checkCoalesce(const BinaryExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    Expr* left = settle(checkPlace(node.left));
    const Type* type = left->type;
    if (wanted != nullptr && wanted->isReference() && !wanted->isOwned() && type->isNullable() && type->element->isOwned())
    {
        // Lends what is there instead of taking it.
        if (Expr* lent = tryCoerce(left, types.optional(wanted)))
        {
            left = lent;
            type = left->type;
        }
    }
    if (left->kind == ExprKind::Null || (!type->isError() && !type->is(TypeKind::Optional)))
    {
        error(left->range, "'?\?' has no effect, because the value on its left is never null")
            .help("remove '?\?' and what follows it")
            .explain("optional");
        checkValue(node.right, wanted);
        return errorExpr(range);
    }
    Expr* right = nullptr;
    const Type* inner = type->isError() ? nullptr : type->element;
    checkBranches({}, [] {}, [&] { right = checkValue(node.right, inner); });
    if (type->isError() || right->type->isError())
    {
        return errorExpr(range);
    }
    // `a ?? b` is an optional again when b is one.
    Expr* value = right->kind != ExprKind::Null ? tryCoerce(right, inner) : nullptr;
    if (value == nullptr && !right->isUntyped)
    {
        value = tryCoerce(right, type);
    }
    if (value == nullptr)
    {
        value = coerce(right, inner);
    }
    if (value->kind == ExprKind::Error)
    {
        return errorExpr(range);
    }
    return make(ExprKind::Coalesce, value->type, range, left, value);
}

bool Checker::wouldEndEarly(std::span<Expr* const> values, const Type* wanted)
{
    // A view of a new value in one branch would end with that branch. The value of the whole
    // expression stays until the statement ends, and can be viewed then.
    return wanted != nullptr && wanted->is(TypeKind::Slice) && !wanted->isOwned() && !values.empty() &&
        std::ranges::all_of(values,
            [&](Expr* value) { return value->type == values.front()->type && value->type->is(TypeKind::Struct) && !value->isUntyped && !isPlace(value); });
}

Expr* Checker::checkIfExpr(const IfExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    const size_t scope = body.locals.size();
    allowNames(node.condition);
    Expr* condition = checkCondition(node.condition);
    Expr* thenValue = nullptr;
    Expr* elseValue = nullptr;
    checkBranches(
        factsOf(condition),
        [&]
        {
            thenValue = checkValue(node.thenValue, wanted);
            body.locals.resize(scope);
        },
        [&] { elseValue = checkValue(node.elseValue, wanted); });
    if (condition->kind == ExprKind::Error || thenValue->type->isError() || elseValue->type->isError())
    {
        return errorExpr(range);
    }
    if (wanted != nullptr && !wanted->is(TypeKind::Void) && !wouldEndEarly(std::array{thenValue, elseValue}, wanted))
    {
        // Each branch may convert on its own when the target is known.
        Expr* first = tryCoerce(thenValue, wanted);
        Expr* second = tryCoerce(elseValue, wanted);
        if (first != nullptr && second != nullptr)
        {
            thenValue = first;
            elseValue = second;
        }
    }
    if (thenValue->type->is(TypeKind::Void) || elseValue->type->is(TypeKind::Void))
    {
        error(range, "both branches must give a value")
            .help("write a value after 'else' as well, or use 'if' as a statement")
            .explain("conditional-value");
        return errorExpr(range);
    }
    if (thenValue->kind == ExprKind::Null && elseValue->kind == ExprKind::Null && thenValue->type == elseValue->type)
    {
        return thenValue;
    }
    if (thenValue->kind == ExprKind::Null || elseValue->kind == ExprKind::Null)
    {
        Expr*& other = thenValue->kind == ExprKind::Null ? elseValue : thenValue;
        Expr*& null = thenValue->kind == ExprKind::Null ? thenValue : elseValue;
        other = settle(other);
        if (other->kind == ExprKind::Error)
        {
            return errorExpr(range);
        }
        const Type* type = other->type->is(TypeKind::Optional) ? other->type : types.optional(other->type);
        other = coerce(other, type);
        null = coerce(null, type);
    }
    else if (thenValue->type != elseValue->type || thenValue->isUntyped || elseValue->isUntyped)
    {
        if (!unify(thenValue, elseValue))
        {
            return errorExpr(range);
        }
    }
    Expr* result = make(ExprKind::If, thenValue->type, range, condition, thenValue);
    result->c = elseValue;
    return result;
}

} // namespace tempra
