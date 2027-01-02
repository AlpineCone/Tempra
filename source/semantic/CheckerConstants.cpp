#include "semantic/Checker.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

bool Checker::isConstant(const Expr* expr)
{
    switch (expr->kind)
    {
    case ExprKind::Integer:
    case ExprKind::Float:
    case ExprKind::Null:
    case ExprKind::String:
    case ExprKind::Unknown:
    case ExprKind::GlobalAddress:
    case ExprKind::Bytes:
    case ExprKind::Function: return true;
    case ExprKind::Variant:
    case ExprKind::Struct:
    case ExprKind::Array: return std::ranges::all_of(expr->items, [](const Expr* item) { return item == nullptr || isConstant(item); });
    case ExprKind::Fill: return isConstant(expr->a);
    case ExprKind::Type: return true;
    case ExprKind::Address: return isConstantPlace(expr->a);
    case ExprKind::MakeSlice: return isConstant(expr->a) && isConstant(expr->b);
    case ExprKind::Convert:
        return (expr->conversion == Conversion::Wrap || expr->conversion == Conversion::Relax || expr->conversion == Conversion::Lend) &&
            isConstant(expr->a);
    default: return false;
    }
}

bool Checker::isConstantPlace(const Expr* expr)
{
    switch (expr->kind)
    {
    case ExprKind::Global: return !expr->global->isThreadLocal;
    case ExprKind::Field: return isConstantPlace(expr->a);
    case ExprKind::Element: return expr->b->kind == ExprKind::Integer && isConstantPlace(expr->a);
    default: return false;
    }
}

bool Checker::hasUnknown(const Expr* expr)
{
    return expr != nullptr &&
        (expr->kind == ExprKind::Unknown || hasUnknown(expr->a) || hasUnknown(expr->b) || hasUnknown(expr->c) ||
            std::ranges::any_of(expr->items, hasUnknown));
}

bool Checker::isZero(const Expr* expr)
{
    switch (expr->kind)
    {
    case ExprKind::Integer: return expr->integer->isZero();
    case ExprKind::Float: return expr->real->isPosZero();
    case ExprKind::Null: return true;
    case ExprKind::Struct:
    case ExprKind::Array: return std::ranges::all_of(expr->items, [](const Expr* item) { return item == nullptr || isZero(item); });
    case ExprKind::Fill: return expr->type->length == 0 || isZero(expr->a);
    default: return false;
    }
}

bool Checker::isHugeConstant(const Expr* expr)
{
    return !isAbstract(expr->type) && layoutOf(expr->type).size > (1u << 24) && !isZero(expr);
}

Expr* Checker::checkConstant(const Node* node, const Type* wanted, std::string_view what, bool mayOwn)
{
    const Body outer = enterComptime();
    Expr* value = checkValue(node, wanted);
    value = wanted != nullptr ? coerce(value, wanted) : settle(value);
    body = outer;
    return computeConstant(value, node, what, mayOwn);
}

Checker::Body Checker::enterComptime()
{
    Body inner;
    inner.locals = body.locals;
    inner.outerLocals = body.locals.size();
    return std::exchange(body, std::move(inner));
}

Expr* Checker::computeConstant(Expr* value, const Node* node, std::string_view what, bool mayOwn)
{
    const SourceRange range = rangeOf(node);
    if (value->kind == ExprKind::Error || value->type->isError())
    {
        return errorExpr(range);
    }
    if (!isConstant(value) && (hasUnknown(value) || module->hasSyntaxErrors))
    {
        // Checked again when the arguments are known, or the code is complete.
        return make(ExprKind::Unknown, value->type, value->range);
    }
    if (!isConstant(value))
    {
        const Evaluation result = evaluate(setUpComptime(), *module, *value, mayOwn);
        if (!isGood(result, range, what))
        {
            return result.status == Evaluation::Status::Unknown ? make(ExprKind::Unknown, value->type, range) : errorExpr(range);
        }
        value = result.value;
    }
    if (isHugeConstant(value))
    {
        errorWithHint(range, "this constant would make the program very large",
            "only an array of zeros may be this long. Create others while the program runs");
        return errorExpr(range);
    }
    return value;
}

bool Checker::isGood(const Evaluation& result, SourceRange range, std::string_view what)
{
    if (result.status == Evaluation::Status::Failed)
    {
        errorWithHint(range, std::format("{} must be known at compile time: {}", what, result.problem), "")
            .note("{}", result.trace)
            .explain("compile-time");
    }
    return result.status == Evaluation::Status::Done;
}

ComptimeSetup& Checker::setUpComptime()
{
    layoutOf(types.usize); // This tells the layouts what is known so far.
    if (!comptime.prepare)
    {
        comptime.prepare = [this](Function& function) { return prepareToRun(function); };
    }
    return comptime;
}

bool Checker::prepareToRun(Function& function)
{
    checkBody(function);
    return function.check == State::Done && !function.isBroken && function.body != nullptr;
}

void Checker::runBlock(const Block& block)
{
    const SourceRange range = rangeOf(&block);
    const Body outer = enterComptime();
    Function& function = comptimeBlocks.emplace_back();
    function.name = "comptime";
    function.module = module;
    function.file = module->file.get();
    function.result = function.success = types.voidType;
    function.type = types.function(types.voidType, {}, {});
    body.function = &function;
    const size_t errorCount = errorsFound;
    function.body = checkBlock(block);
    body = outer;
    if (errorsFound == errorCount)
    {
        function.check = State::Done;
        isGood(execute(setUpComptime(), function), range, "this block");
    }
}

Global* Checker::makeGlobal(std::string_view name, Expr* value)
{
    const bool isKept = !isAbstract(value->type) && value->kind != ExprKind::Unknown;
    Global& global = (isKept ? program.globals : abstractGlobals).emplace_back();
    global.name = name;
    global.type = value->type;
    global.value = value;
    global.module = module;
    global.state = State::Done;
    return &global;
}

} // namespace tempra
