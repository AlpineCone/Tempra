#include "middle/Writer.h"

namespace tempra
{

uint32_t Writer::newBlock()
{
    graph->blocks.emplace_back();
    return static_cast<uint32_t>(graph->blocks.size() - 1);
}

Action& Writer::add(ActionKind kind, Place place)
{
    Action& action = graph->blocks[current].actions.emplace_back();
    action.kind = kind;
    action.range = here;
    action.place = std::move(place);
    return action;
}

void Writer::assign(Place place, Value value)
{
    add(ActionKind::Assign, std::move(place)).value = std::move(value);
}

void Writer::finish(ExitKind kind, std::vector<uint32_t> targets, Operand operand)
{
    Exit& exit = graph->blocks[current].exit;
    exit.kind = kind;
    exit.range = here;
    exit.targets = std::move(targets);
    exit.operand = std::move(operand);
}

uint32_t Writer::declare(Variable variable)
{
    graph->variables.push_back(std::move(variable));
    return static_cast<uint32_t>(graph->variables.size() - 1);
}

Place Writer::fresh(const Type* type)
{
    return variablePlace(declare({.type = type, .range = here, .isMutable = true}));
}

Place Writer::variablePlace(uint32_t variable)
{
    Place place;
    place.variable = variable;
    return place;
}

Place Writer::with(Place place, Step step)
{
    place.steps.push_back(step);
    return place;
}

Place Writer::follow(Place place, const Type* reference)
{
    return with(std::move(place), {StepKind::Follow, 0, 0, reference->element});
}

Operand Writer::constant(const Expr& expr)
{
    return {.kind = Operand::Kind::Constant, .constant = &expr, .place = {}, .type = expr.type};
}

Operand Writer::number(uint64_t value, const Type* type)
{
    Expr* expr = program.arena.create<Expr>();
    expr->kind = ExprKind::Integer;
    expr->type = type;
    expr->range = here;
    // In the check of generic code, the size is not known yet.
    const unsigned bits = type->is(TypeKind::Bool) ? 1 : type->is(TypeKind::Parameter) ? 64 : type->bits;
    expr->integer = &program.integers.emplace_back(llvm::APInt(bits, value), !type->isSigned);
    return constant(*expr);
}

Operand Writer::null(const Type* optional)
{
    Expr* expr = program.arena.create<Expr>();
    expr->kind = ExprKind::Null;
    expr->type = optional;
    expr->range = here;
    return constant(*expr);
}

Operand Writer::copy(const Place& place, const Type* type)
{
    return {.kind = Operand::Kind::Copy, .constant = nullptr, .place = place, .type = type};
}

Operand Writer::move(const Place& place, const Type* type)
{
    return {.kind = Operand::Kind::Move, .constant = nullptr, .place = place, .type = type};
}

Value Writer::value(ValueKind kind, const Type* type, std::vector<Operand> operands)
{
    Value result;
    result.kind = kind;
    result.type = type;
    result.operands = std::move(operands);
    return result;
}

Place Writer::calculate(BinaryOperator op, const Type* type, Operand left, Operand right)
{
    const Place result = fresh(type);
    Value made = value(ValueKind::Binary, type, {std::move(left), std::move(right)});
    made.binary = op;
    assign(result, std::move(made));
    return result;
}

Place Writer::ask(ValueKind kind, const Type* type, const Place& about)
{
    const Place result = fresh(type);
    Value made = value(kind, type);
    made.place = about;
    assign(result, std::move(made));
    return result;
}

std::pair<uint32_t, uint32_t> Writer::branch(const Place& condition)
{
    const std::pair blocks(newBlock(), newBlock());
    finish(ExitKind::Branch, {blocks.first, blocks.second}, copy(condition, program.types.boolean));
    return blocks;
}

} // namespace tempra
