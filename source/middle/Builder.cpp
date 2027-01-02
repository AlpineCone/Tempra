#include "middle/Builder.h"

#include "middle/Glue.h"
#include "middle/Report.h"

#include <llvm/Support/ErrorHandling.h>

#include <algorithm>
#include <format>
#include <ranges>

namespace tempra
{

using llvm::APInt;
using llvm::APSInt;

// -------------------------------------------------------- variables and scopes

Place Builder::temporary(const Type* type)
{
    const uint32_t made = declare({.type = type, .range = here, .isMutable = true});
    begin(made);
    endLater(made);
    return variablePlace(made);
}

void Builder::begin(uint32_t variable)
{
    add(ActionKind::Begin, variablePlace(variable));
}

void Builder::endLater(uint32_t variable)
{
    scopes.back().push_back({.kind = Entry::Kind::Variable, .variable = variable, .body = nullptr});
}

uint32_t Builder::declareLocal(const Local& local)
{
    const uint32_t made = declare({.name = std::string(local.name),
        .type = local.type,
        .range = local.range,
        .scope = {local.range.end, partEnd},
        .isMutable = local.isMutable,
        .isLate = local.isLate,
        .local = &local});
    variables[&local] = made;
    return made;
}

void Builder::pop()
{
    leave(scopes.size() - 1, false);
    // The code of a `defer` is written at every place where the function ends. Each time it needs
    // values of its own.
    for (const Entry& entry : scopes.back())
    {
        if (entry.value != nullptr)
        {
            variables.erase(entry.value);
        }
    }
    scopes.pop_back();
}

void Builder::leave(size_t depth, bool isError)
{
    const SourceRange outer = here;
    for (size_t i = scopes.size(); i-- > depth;)
    {
        // A copy, because code that runs here has scopes of its own.
        const std::vector<Entry> entries = scopes[i];
        for (const Entry& entry : entries | std::views::reverse)
        {
            end(entry, isError);
        }
    }
    here = outer;
}

void Builder::end(const Entry& entry, bool isError)
{
    switch (entry.kind)
    {
    case Entry::Kind::Variable:
    {
        const Place place = variablePlace(entry.variable);
        if (!graph->variables[entry.variable].isAddress && properties.needsDrop(graph->variables[entry.variable].type))
        {
            add(ActionKind::Drop, place).isLast = true;
        }
        add(ActionKind::End, place);
        break;
    }
    case Entry::Kind::ErrorDefer:
        if (!isError)
        {
            break;
        }
        [[fallthrough]];
    case Entry::Kind::Defer: inScope([&] { statement(*entry.body); }); break;
    case Entry::Kind::Unfinished:
    {
        if (!isError)
        {
            break;
        }
        const Place self = variablePlace(entry.variable);
        const Type* type = typeOf(self);
        if (!type->is(TypeKind::Struct))
        {
            break;
        }
        const StructInfo& info = *type->structure;
        for (size_t i = info.fields.size(); i-- > info.inheritedFields;)
        {
            if (properties.needsDrop(info.fields[i].type))
            {
                add(ActionKind::Drop, with(self, {StepKind::Field, static_cast<uint32_t>(i), 0, info.fields[i].type}));
            }
        }
        if (isBaseMade)
        {
            const Place base = with(self, {StepKind::Base, 0, 0, info.base->type});
            add(ActionKind::SetClass, base);
            add(ActionKind::Drop, base).isCertain = true;
        }
        break;
    }
    }
}

// ----------------------------------------------------------- places and values

bool Builder::isPlace(const Expr& expr)
{
    switch (expr.kind)
    {
    case ExprKind::Local:
    case ExprKind::Global:
    case ExprKind::Dereference:
    case ExprKind::SliceElement:
    case ExprKind::Temporary: return true;
    case ExprKind::Field:
    case ExprKind::Element: return isPlace(*expr.a);
    case ExprKind::Convert: return expr.conversion == Conversion::Unwrap && isPlace(*expr.a);
    default: return false;
    }
}

bool Builder::isCalm(const Expr& expr)
{
    switch (expr.kind)
    {
    case ExprKind::Call:
    case ExprKind::CallMethod:
    case ExprKind::Construct:
    case ExprKind::New:
    case ExprKind::Closure:
    case ExprKind::Jump:
    case ExprKind::Never:
    case ExprKind::Is:
    case ExprKind::NamedValue:
    case ExprKind::Switch:
    case ExprKind::Try:
    case ExprKind::Catch:
    case ExprKind::VolatileRead:
    case ExprKind::VolatileWrite:
    case ExprKind::MoveOut:
    case ExprKind::MoveInto:
    case ExprKind::Destroy:
    case ExprKind::Panic: return false;
    default: break;
    }
    const auto isGood = [](const Expr* part) { return part == nullptr || isCalm(*part); };
    return isGood(expr.a) && isGood(expr.b) && isGood(expr.c) && std::ranges::all_of(expr.items, isGood);
}

namespace
{

bool isFixed(const Expr& expr);

} // namespace

bool Builder::leadsTo(const Expr& expr, bool isSteady)
{
    const auto isKnown = [&](const Expr* part) { return part == nullptr || isFixed(*part) || (isSteady && isCalm(*part)); };
    switch (expr.kind)
    {
    case ExprKind::Local:
    case ExprKind::Global: return true;
    case ExprKind::Dereference:
    case ExprKind::Field:
    case ExprKind::Address:
    case ExprKind::Convert: return leadsTo(*expr.a, isSteady);
    case ExprKind::Element:
    case ExprKind::SliceElement:
    case ExprKind::ArraySlice:
    case ExprKind::SliceOf: return leadsTo(*expr.a, isSteady) && isKnown(expr.b) && isKnown(expr.c);
    case ExprKind::Call:
        return expr.a->kind == ExprKind::Function && expr.a->function->name == "varView" && expr.b != nullptr && leadsTo(*expr.b, isSteady);
    default: return false;
    }
}

void Builder::noteChange(const Place& place)
{
    if (place.variable != environment || environment == None || place.steps.size() < 2)
    {
        return;
    }
    const Type* type = place.steps[1].type;
    for (size_t i = 2; i < place.steps.size(); ++i)
    {
        // What a raw pointer leads to is not a part of the variable. The first
        // step only follows the address of the variable.
        if (place.steps[i].kind == StepKind::Follow && type->isRaw() && (i > 2 || graph->ownsCaptures))
        {
            return;
        }
        type = place.steps[i].type;
    }
    isCaptureChanged[place.steps[1].index] = true;
}

Place Builder::placeOf(const Local& local)
{
    if (const auto found = variables.find(&local); found != variables.end())
    {
        Place place = variablePlace(found->second);
        const Variable& variable = graph->variables[found->second];
        return variable.isAddress ? follow(std::move(place), variable.type) : place;
    }
    // A variable of the function around this one. The types of the fields are
    // filled in when it is known which ones are changed.
    const auto [found, isNew] = captured.try_emplace(&local, static_cast<uint32_t>(captured.size()));
    Place place = follow(variablePlace(environment), graph->variables[environment].type);
    const Type* type = graph->ownsCaptures ? local.type : program.types.pointer(local.type, true);
    place = with(std::move(place), {StepKind::Field, found->second, 0, type});
    return graph->ownsCaptures ? place : follow(std::move(place), type);
}

Place Builder::element(const Expr& expr)
{
    const Expr& index = *expr.b;
    const Type* type = expr.type;
    const auto base = [&]
    {
        Place found = place(*expr.a);
        return expr.kind == ExprKind::SliceElement ? follow(std::move(found), expr.a->type) : found;
    };
    if (index.kind == ExprKind::Integer && index.integer->getActiveBits() <= 32 && !index.integer->isNegative())
    {
        return with(base(), {StepKind::Element, static_cast<uint32_t>(index.integer->getZExtValue()), 0, type});
    }
    // The index may look at a list, as in `list[list.length - 1] = 0`.
    const bool isIndexFirst = leadsTo(*expr.a, isCalm(index));
    const std::optional<Place> found = isIndexFirst ? std::nullopt : std::optional(base());
    const Place kept = fresh(index.type);
    into(kept, index);
    return with(found ? *found : base(), {StepKind::Index, kept.variable, 0, type});
}

Place Builder::place(const Expr& expr)
{
    if (const auto known = knownPlaces.find(&expr); known != knownPlaces.end())
    {
        return known->second;
    }
    switch (expr.kind)
    {
    case ExprKind::Local:
    {
        Place result = placeOf(*expr.local);
        return expr.type == expr.local->type || !expr.type->is(TypeKind::Struct)
            ? result
            : with(std::move(result), {StepKind::Base, 0, 0, expr.type});
    }
    case ExprKind::Global:
    {
        Place result;
        result.global = expr.global;
        return result;
    }
    case ExprKind::Dereference: return follow(place(*expr.a), expr.a->type);
    case ExprKind::Field: return with(place(*expr.a), {StepKind::Field, static_cast<uint32_t>(expr.index), 0, expr.type});
    case ExprKind::Element:
    case ExprKind::SliceElement: return element(expr);
    case ExprKind::Convert:
        if (expr.conversion == Conversion::Unwrap)
        {
            return with(place(*expr.a), {StepKind::Some, 0, 0, expr.type});
        }
        break;
    case ExprKind::Temporary:
        if (const auto known = variables.find(expr.local); known != variables.end())
        {
            return variablePlace(known->second);
        }
        else
        {
            const Place made = temporary(expr.type);
            scopes.back().back().value = expr.local;
            into(made, *expr.a);
            variables[expr.local] = made.variable;
            return made;
        }
    default: break;
    }
    const Place made = temporary(expr.type);
    into(made, expr);
    return made;
}

Operand Builder::read(const Place& place)
{
    const Type* type = typeOf(place);
    if (Properties::isLent(type))
    {
        return lend(place, true, type);
    }
    Operand result;
    result.kind = properties.isCopyable(type) ? Operand::Kind::Copy : Operand::Kind::Move;
    if (result.kind == Operand::Kind::Move)
    {
        noteChange(place);
    }
    result.place = place;
    result.type = type;
    return result;
}

Operand Builder::keep(Operand value)
{
    if (value.kind == Operand::Kind::Constant)
    {
        return value;
    }
    const Type* type = value.type;
    const Place kept = properties.needsDrop(type) ? temporary(type) : fresh(type);
    assign(kept, this->value(ValueKind::Use, type, {std::move(value)}));
    Operand result;
    result.kind = properties.isCopyable(type) ? Operand::Kind::Copy : Operand::Kind::Move;
    result.place = kept;
    result.type = type;
    return result;
}

Operand Builder::lend(const Place& place, bool isMutable, const Type* type)
{
    if (isMutable)
    {
        noteChange(place);
    }
    const Place made = fresh(type);
    Value lent = value(ValueKind::Reborrow, type);
    lent.place = place;
    lent.isMutable = isMutable;
    assign(made, std::move(lent));
    return {.kind = Operand::Kind::Move, .constant = nullptr, .place = made, .type = type};
}

Operand Builder::lend(const Expr& expr, bool isMutable, const Type* type)
{
    if (isPlace(expr) || (expr.type->isNullable() ? expr.type->element : expr.type)->isOwned())
    {
        return lend(place(expr), isMutable, type);
    }
    Operand result = operand(expr);
    if (result.type != type)
    {
        const Place made = fresh(type);
        Value converted = value(ValueKind::Convert, type, {std::move(result)});
        converted.conversion = Conversion::Relax;
        assign(made, std::move(converted));
        return {.kind = Operand::Kind::Move, .constant = nullptr, .place = made, .type = type};
    }
    return result;
}

Operand Builder::addressOf(const Place& place, bool isMutable, const Type* type)
{
    const Type* target = typeOf(place);
    if (target->is(TypeKind::Interface))
    {
        // Such a pointer also knows the methods.
        Place pointer = place;
        pointer.steps.pop_back();
        return lend(pointer, isMutable, type != nullptr ? type : program.types.interfacePointer(target, isMutable));
    }
    if (isMutable)
    {
        noteChange(place);
    }
    type = type != nullptr ? type : program.types.pointer(target, isMutable);
    const Place made = fresh(type);
    Value address = value(ValueKind::AddressOf, type);
    address.place = place;
    address.isMutable = isMutable;
    assign(made, std::move(address));
    return {.kind = Operand::Kind::Move, .constant = nullptr, .place = made, .type = type};
}

namespace
{

bool isFixed(const Expr& expr)
{
    switch (expr.kind)
    {
    case ExprKind::Integer:
    case ExprKind::Float:
    case ExprKind::Null:
    case ExprKind::String:
    case ExprKind::Function:
    case ExprKind::Type:
    case ExprKind::GlobalAddress:
    case ExprKind::Bytes:
    case ExprKind::Unknown: return true;
    case ExprKind::Variant:
    case ExprKind::Struct:
    case ExprKind::Array: return std::ranges::all_of(expr.items, [](const Expr* item) { return item == nullptr || isFixed(*item); });
    default: return false;
    }
}

} // namespace

Operand Builder::operand(const Expr& expr)
{
    if (isFixed(expr))
    {
        return constant(expr);
    }
    const SourceRange outer = here;
    here = expr.range;
    Operand result;
    if (isPlace(expr))
    {
        result = read(place(expr));
    }
    else
    {
        const Place made = properties.needsDrop(expr.type) ? temporary(expr.type) : fresh(expr.type);
        into(made, expr);
        result = {.kind = properties.isCopyable(expr.type) ? Operand::Kind::Copy : Operand::Kind::Move,
            .constant = nullptr,
            .place = made,
            .type = expr.type};
    }
    here = outer;
    return result;
}

std::vector<Operand> Builder::operands(const std::vector<const Expr*>& exprs)
{
    std::vector<Operand> result;
    for (size_t i = 0; i < exprs.size(); ++i)
    {
        Operand made = operand(*exprs[i]);
        // What comes later must not change it, or use it again.
        const auto later = std::ranges::subrange(exprs.begin() + static_cast<ptrdiff_t>(i) + 1, exprs.end());
        const bool isAtRisk = made.kind == Operand::Kind::Copy
            ? !std::ranges::all_of(later, [](const Expr* each) { return isCalm(*each); })
            : !std::ranges::all_of(later, [](const Expr* each) { return isFixed(*each); });
        result.push_back(isAtRisk ? keep(std::move(made)) : std::move(made));
    }
    return result;
}

std::vector<Operand> Builder::operands(List<Expr*> exprs)
{
    return operands(std::vector<const Expr*>(exprs.begin(), exprs.end()));
}

// ----------------------------------------------------------------- expressions

void Builder::into(const Place& target, const Expr& expr)
{
    const SourceRange outer = here;
    here = expr.range;
    compute(target, expr);
    if (expr.type->is(TypeKind::Never) && graph->blocks[current].exit.kind == ExitKind::Unreachable)
    {
        finish(ExitKind::Unreachable);
        enter(newBlock()); // Nothing leads there.
    }
    here = outer;
}

void Builder::compute(const Place& target, const Expr& expr)
{
    const auto use = [&](Operand operand) { assign(target, value(ValueKind::Use, expr.type, {std::move(operand)})); };
    if (isFixed(expr))
    {
        use(constant(expr));
        return;
    }
    if (isPlace(expr))
    {
        use(read(place(expr)));
        return;
    }
    switch (expr.kind)
    {
    case ExprKind::Closure: closure(target, expr); break;
    case ExprKind::Address: use(addressOf(place(*expr.a), expr.type->isMutable, expr.type)); break;
    case ExprKind::ArraySlice: use(addressOf(place(*expr.a), expr.type->isMutable, expr.type)); break;
    case ExprKind::SliceOf:
    {
        const Type* type = program.types.slice(expr.a->type->element, expr.type->isMutable);
        std::vector<Operand> parts{lend(*expr.a, expr.type->isMutable, type)};
        parts.push_back(expr.b != nullptr ? keep(operand(*expr.b)) : number(0, program.types.usize));
        if (expr.c != nullptr)
        {
            parts.push_back(operand(*expr.c));
        }
        assign(target, value(ValueKind::Slice, expr.type, std::move(parts)));
        break;
    }
    case ExprKind::Length:
    case ExprKind::Data:
    {
        Value made = value(expr.kind == ExprKind::Length ? ValueKind::Length : ValueKind::Data, expr.type);
        made.place = place(*expr.a);
        assign(target, std::move(made));
        break;
    }
    case ExprKind::Unary:
    {
        Value made = value(ValueKind::Unary, expr.type, {operand(*expr.a)});
        made.unary = expr.unary;
        assign(target, std::move(made));
        break;
    }
    case ExprKind::Binary: binary(target, expr); break;
    case ExprKind::InRange:
    {
        const std::vector<Operand> parts = operands({expr.a, expr.b, expr.c});
        const uint32_t after = newBlock();
        const auto [second, outside] =
            branch(calculate(BinaryOperator::GreaterEqual, program.types.boolean, parts[0], parts[1]));
        enter(second);
        use(read(calculate(expr.isInclusive ? BinaryOperator::LessEqual : BinaryOperator::Less, program.types.boolean, parts[0], parts[2])));
        jump(after);
        enter(outside);
        use(number(0, expr.type));
        jump(after);
        enter(after);
        break;
    }
    case ExprKind::Is:
    case ExprKind::NamedValue:
    case ExprKind::And:
    case ExprKind::Or:
    {
        const uint32_t yes = newBlock();
        const uint32_t no = newBlock();
        const uint32_t after = newBlock();
        condition(expr, yes, no);
        for (const uint32_t block : {yes, no})
        {
            enter(block);
            use(number(block == yes, expr.type));
            jump(after);
        }
        enter(after);
        break;
    }
    case ExprKind::Convert: convert(target, expr); break;
    case ExprKind::Call:
    case ExprKind::CallMethod: callFunction(target, expr); break;
    case ExprKind::Construct: construct(target, expr); break;
    case ExprKind::New: makeNew(target, expr); break;
    case ExprKind::Struct:
    {
        // In the order in which they are written.
        std::vector<size_t> order;
        for (size_t i = 0; i < expr.items.size(); ++i)
        {
            if (expr.items[i] != nullptr)
            {
                order.push_back(i);
            }
        }
        std::ranges::stable_sort(order, {}, [&](size_t i) { return expr.items[i]->range.begin; });
        std::vector<const Expr*> sorted;
        std::ranges::transform(order, std::back_inserter(sorted), [&](size_t i) { return expr.items[i]; });
        std::vector<Operand> made = operands(sorted);
        std::vector<Operand> fields(expr.items.size());
        for (size_t i = 0; i < fields.size(); ++i)
        {
            fields[i].type = expr.type->structure->fields[i].type; // Zero, unless something follows.
        }
        for (size_t i = 0; i < order.size(); ++i)
        {
            fields[order[i]] = std::move(made[i]);
        }
        assign(target, value(ValueKind::Struct, expr.type, std::move(fields)));
        break;
    }
    case ExprKind::Array: assign(target, value(ValueKind::Array, expr.type, operands(expr.items))); break;
    case ExprKind::Fill: assign(target, value(ValueKind::Fill, expr.type, {operand(*expr.a)})); break;
    case ExprKind::Variant:
    {
        Value made = value(ValueKind::Variant, expr.type, operands(expr.items));
        made.index = static_cast<uint32_t>(expr.index);
        assign(target, std::move(made));
        break;
    }
    case ExprKind::Coalesce:
    {
        const Place left = place(*expr.a);
        const Place isThere = fresh(program.types.boolean);
        Value test = value(ValueKind::IsPresent, program.types.boolean);
        test.place = left;
        assign(isThere, std::move(test));
        const uint32_t present = newBlock();
        const uint32_t absent = newBlock();
        const uint32_t after = newBlock();
        finish(ExitKind::Branch, {present, absent}, read(isThere));
        enter(present);
        use(read(expr.type == expr.a->type ? left : with(left, {StepKind::Some, 0, 0, expr.a->type->element})));
        jump(after);
        enter(absent);
        inScope([&] { into(target, *expr.b); });
        jump(after);
        enter(after);
        break;
    }
    case ExprKind::If:
    {
        // The branches of a text with an optional look at the same value as the condition.
        for (const Expr* tested = expr.a->kind == ExprKind::Binary ? expr.a->a : nullptr; tested != nullptr;
             tested = tested->kind == ExprKind::Dereference ? tested->a : nullptr)
        {
            if (tested->kind == ExprKind::Temporary)
            {
                place(*tested);
            }
        }
        const uint32_t yes = newBlock();
        const uint32_t no = newBlock();
        const uint32_t after = newBlock();
        const size_t depth = scopes.size();
        push();
        decide(*expr.a, yes, no, depth);
        enter(yes);
        into(target, *expr.b);
        pop();
        jump(after);
        enter(no);
        inScope([&] { into(target, *expr.c); });
        jump(after);
        enter(after);
        break;
    }
    case ExprKind::Jump: statement(*expr.jump); break;
    case ExprKind::Never: into({}, *expr.a); break;
    case ExprKind::Switch: switchOver(target, expr); break;
    case ExprKind::Try: attempt(target, expr); break;
    case ExprKind::Catch: handle(target, expr); break;
    case ExprKind::VolatileRead: assign(target, value(ValueKind::VolatileRead, expr.type, {operand(*expr.a)})); break;
    case ExprKind::VolatileWrite: add(ActionKind::VolatileWrite).operands = operands({expr.a, expr.b}); break;
    case ExprKind::MoveOut:
    {
        const Place source = follow(place(*expr.a), expr.a->type);
        use({.kind = properties.isCopyable(expr.type) ? Operand::Kind::Copy : Operand::Kind::Move,
            .constant = nullptr,
            .place = source,
            .type = expr.type,
            .isUnchecked = true});
        break;
    }
    case ExprKind::MoveInto:
    {
        std::vector<Operand> parts = operands({expr.a, expr.b});
        const Place pointer = fresh(expr.a->type);
        assign(pointer, value(ValueKind::Use, expr.a->type, {std::move(parts[0])}));
        assign(follow(pointer, expr.a->type), value(ValueKind::Use, expr.b->type, {std::move(parts[1])}));
        break;
    }
    case ExprKind::Hash:
    {
        Call call;
        call.kind = CallKind::Glue;
        call.glue = GlueKind::Hash;
        call.type = expr.a->type;
        call.arguments.push_back(addressOf(place(*expr.a), false));
        add(ActionKind::Call, target).call.push_back(std::move(call));
        break;
    }
    case ExprKind::Destroy:
        if (properties.needsDrop(expr.a->type->element))
        {
            const Place ended = follow(place(*expr.a), expr.a->type);
            add(ActionKind::Drop, ended).isCertain = true;
        }
        break;
    case ExprKind::Panic:
    {
        Operand text = operand(*expr.a);
        finish(ExitKind::Panic, {}, std::move(text));
        enter(newBlock());
        break;
    }
    case ExprKind::Uninitialized: assign(target, value(ValueKind::Uninitialized, expr.type)); break;
    case ExprKind::Offset: assign(target, value(ValueKind::Offset, expr.type, operands({expr.a, expr.b}))); break;
    case ExprKind::MakeSlice: assign(target, value(ValueKind::MakeSlice, expr.type, operands({expr.a, expr.b}))); break;
    case ExprKind::Field:
    case ExprKind::Element: use(read(place(expr))); break; // Of a value that has no place yet
    case ExprKind::Error: break; // Reported already.
    default: llvm::reportFatalInternalError(llvm::StringRef(std::format("expression {} has no instructions", static_cast<int>(expr.kind))));
    }
}

bool Builder::hasNames(const Expr& expr)
{
    return expr.kind == ExprKind::Is || expr.kind == ExprKind::NamedValue || (expr.kind == ExprKind::And && (hasNames(*expr.a) || hasNames(*expr.b)));
}

void Builder::decide(const Expr& expr, uint32_t whenTrue, uint32_t whenFalse, size_t depth)
{
    if (!hasNames(expr) && scopes[depth].empty())
    {
        condition(expr, whenTrue, whenFalse);
        return;
    }
    if (expr.kind == ExprKind::And)
    {
        const uint32_t second = newBlock();
        decide(*expr.a, second, whenFalse, depth);
        enter(second);
        decide(*expr.b, whenTrue, whenFalse, depth);
        return;
    }
    const uint32_t failed = newBlock();
    const auto fail = [&]
    {
        enter(failed);
        leave(depth, false);
        jump(whenFalse);
    };
    if (expr.kind == ExprKind::NamedValue)
    {
        nameValue(expr, whenTrue, failed, fail);
        return;
    }
    if (expr.kind != ExprKind::Is)
    {
        condition(expr, whenTrue, failed);
        fail();
        return;
    }
    const Expr& subjectExpr = *expr.a;
    const SwitchBranch& branch = expr.branches[0];
    const Place subject = place(subjectExpr);
    here = expr.range;
    testCase(subjectExpr, subject, branch.cases[0], failed);
    const uint32_t matched = current;
    fail();
    enter(matched);
    bind(branch.bindings, branch.cases[0].parts, subject, isPlace(subjectExpr) && subjectExpr.kind != ExprKind::Temporary);
    jump(whenTrue);
}

void Builder::nameValue(const Expr& expr, uint32_t whenTrue, uint32_t failed, llvm::function_ref<void()> fail)
{
    const Expr& optional = *expr.a;
    const Type* type = optional.type;
    Place source;
    if (isPlace(optional) && !properties.isCopyable(type))
    {
        source = place(optional); // It loses its value only if there is one.
    }
    else
    {
        source = temporary(type);
        // What was needed only to find the value ends before anything else runs.
        const bool isExtended = properties.holdsBorrow(type);
        if (!isExtended)
        {
            push();
        }
        into(source, optional);
        if (!isExtended)
        {
            pop();
        }
    }
    here = expr.range;
    const Place isThere = ask(ValueKind::IsPresent, program.types.boolean, source);
    const uint32_t present = newBlock();
    finish(ExitKind::Branch, {present, failed}, read(isThere));
    fail();
    enter(present);
    const Local& local = *expr.local;
    here = local.range;
    Operand content = read(with(source, {StepKind::Some, 0, 0, type->element}));
    const uint32_t made = declareLocal(local);
    begin(made);
    assign(variablePlace(made), value(ValueKind::Use, local.type, {std::move(content)}));
    endLater(made);
    jump(whenTrue);
}

void Builder::condition(const Expr& expr, uint32_t whenTrue, uint32_t whenFalse)
{
    if (hasNames(expr))
    {
        const uint32_t yes = newBlock();
        const size_t depth = scopes.size();
        push();
        decide(expr, yes, whenFalse, depth);
        enter(yes);
        pop();
        jump(whenTrue);
        return;
    }
    if (expr.kind == ExprKind::Unary && expr.unary == UnaryOperator::Not)
    {
        condition(*expr.a, whenFalse, whenTrue);
        return;
    }
    if (expr.kind == ExprKind::And || expr.kind == ExprKind::Or)
    {
        const uint32_t second = newBlock();
        condition(*expr.a, expr.kind == ExprKind::And ? second : whenTrue, expr.kind == ExprKind::And ? whenFalse : second);
        enter(second);
        condition(*expr.b, whenTrue, whenFalse);
        return;
    }
    if (expr.kind == ExprKind::Integer)
    {
        jump(expr.integer->isZero() ? whenFalse : whenTrue);
        return;
    }
    const Place result = fresh(program.types.boolean);
    inScope([&] { into(result, expr); });
    here = expr.range;
    finish(ExitKind::Branch, {whenTrue, whenFalse}, read(result));
}

void Builder::convert(const Place& target, const Expr& expr)
{
    if (expr.conversion == Conversion::Lend)
    {
        const Type* type = expr.type->isNullable() ? expr.type->element : expr.type;
        // A function may change the variables that it uses.
        const bool isMutable = type->isMutable || (type->is(TypeKind::Function) && !type->isRaw());
        assign(target, value(ValueKind::Use, expr.type, {lend(*expr.a, isMutable, expr.type)}));
        return;
    }
    if (expr.conversion == Conversion::Unwrap)
    {
        assign(target, value(ValueKind::Use, expr.type, {read(place(expr))}));
        return;
    }
    if (expr.conversion == Conversion::Reach)
    {
        const Type* pointer = expr.type->element;
        const Place inside = follow(place(*expr.a), expr.a->type);
        const auto [present, absent] = branch(ask(ValueKind::IsPresent, program.types.boolean, inside));
        const uint32_t after = newBlock();
        enter(present);
        Value found = value(ValueKind::Convert, expr.type,
            {addressOf(with(inside, {StepKind::Some, 0, 0, pointer->element}), pointer->isMutable, pointer)});
        found.conversion = Conversion::Wrap;
        assign(target, std::move(found));
        jump(after);
        enter(absent);
        assign(target, value(ValueKind::Use, expr.type, {null(expr.type)}));
        jump(after);
        enter(after);
        return;
    }
    if (expr.conversion == Conversion::Succeed && expr.a->type->is(TypeKind::Void))
    {
        into({}, *expr.a);
        Value made = value(ValueKind::Convert, expr.type);
        made.conversion = expr.conversion;
        assign(target, std::move(made));
        return;
    }
    Value made = value(ValueKind::Convert, expr.type, {operand(*expr.a)});
    made.conversion = expr.conversion;
    if (expr.conversion == Conversion::Implement)
    {
        made.table = expr.table;
    }
    assign(target, std::move(made));
}

void Builder::binary(const Place& target, const Expr& expr)
{
    if (expr.binary == BinaryOperator::Equal || expr.binary == BinaryOperator::NotEqual)
    {
        compare(target, expr);
        return;
    }
    Value made = value(ValueKind::Binary, expr.type, operands({expr.a, expr.b}));
    made.binary = expr.binary;
    assign(target, std::move(made));
}

void Builder::compare(const Place& target, const Expr& expr)
{
    const Type* type = expr.a->type;
    const bool isNegated = expr.binary == BinaryOperator::NotEqual;
    const auto negate = [&](const Place& from)
    {
        Value made = value(ValueKind::Unary, program.types.boolean, {read(from)});
        made.unary = UnaryOperator::Not;
        assign(target, std::move(made));
    };
    if (type->is(TypeKind::Optional) && (expr.a->kind == ExprKind::Null || expr.b->kind == ExprKind::Null))
    {
        Value made = value(ValueKind::IsPresent, program.types.boolean);
        made.place = place(expr.a->kind == ExprKind::Null ? *expr.b : *expr.a);
        const Place isThere = isNegated ? target : fresh(program.types.boolean);
        assign(isThere, std::move(made));
        if (!isNegated)
        {
            negate(isThere);
        }
        return;
    }
    if (isCompared(type))
    {
        Value made = value(ValueKind::Binary, expr.type, operands({expr.a, expr.b}));
        made.binary = expr.binary;
        assign(target, std::move(made));
        return;
    }
    Operand left = addressOf(place(*expr.a), false);
    Operand right = addressOf(place(*expr.b), false);
    const Place result = isNegated ? fresh(program.types.boolean) : target;
    Call call;
    call.kind = CallKind::Glue;
    call.glue = GlueKind::Equal;
    call.type = type;
    call.arguments = {std::move(left), std::move(right)};
    add(ActionKind::Call, result).call.push_back(std::move(call));
    if (isNegated)
    {
        negate(result);
    }
}

void Builder::checkShared(const Function* target, List<Expr*> items)
{
    if (target == nullptr)
    {
        return;
    }
    for (size_t i = 0; i < std::min(items.size(), target->parameters.size()); ++i)
    {
        if (!target->parameters[i]->isShared || items[i]->kind != ExprKind::Closure)
        {
            continue;
        }
        const Function& inner = *items[i]->function;
        const std::unique_ptr<Graph>& made = graphs[&inner];
        for (size_t j = 0; made != nullptr && j < inner.captures.size(); ++j)
        {
            const Type* field = made->captures->structure->fields[j].type;
            const bool isChanged = inner.ownsCaptures ? made->changedCaptures[j] : field->isMutable;
            // Calling a function counts as a change, and one that is shared itself changes nothing.
            if (isChanged && !inner.captures[j]->isShared)
            {
                report(*graph, items[i]->range,
                    std::format("several threads run this function at once, but it changes '{}'", inner.captures[j]->name),
                    std::format("declare '{}' as an 'Atomic' or a 'Locked', which several threads can change", inner.captures[j]->name))
                    .note("two threads that change the same value at the same time would destroy it")
                    .explain("thread-safety");
            }
        }
    }
}

/// Whether two places can have something in common.
static bool canMeet(const Place& first, const Place& second)
{
    if (first.variable == None || first.variable != second.variable)
    {
        return false;
    }
    for (size_t i = 0; i < std::min(first.steps.size(), second.steps.size()); ++i)
    {
        const Step& one = first.steps[i];
        const Step& other = second.steps[i];
        if (one.kind == StepKind::Field && other.kind == StepKind::Field && one.index != other.index)
        {
            return false;
        }
    }
    return true;
}

std::vector<Operand> Builder::arguments(const Function* target, const Type* type, List<Expr*> items, Operand* self, const Place* changedSelf)
{
    const bool isInC = target != nullptr ? target->isExtern || target->isExported : type->isRaw();
    std::vector<Operand> result;
    if (self != nullptr)
    {
        result.push_back(std::move(*self));
    }

    struct Changed
    {
        size_t index;
        Place place;
        const Expr* lent; ///< A reference that is made then, or null.
    };

    struct OnlyRead
    {
        size_t index;
        Place place;
    };

    std::vector<Changed> changed;
    std::vector<OnlyRead> copyable;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const Expr& item = *items[i];
        const SourceRange outer = std::exchange(here, item.range);
        const bool isExtra = i >= type->parameters.size();
        const PassMode mode = isExtra ? PassMode::Take : type->modes[i];
        if (mode == PassMode::Change)
        {
            // Lent only when the call starts, so other arguments may look at it.
            changed.push_back({result.size(), place(item), nullptr});
            result.emplace_back();
        }
        else if (item.type->isReference() && item.type->isMutable && item.type->ownership == Ownership::Borrowed && i + 1 < items.size() &&
            leadsTo(item, std::ranges::all_of(items.subspan(i + 1), [](const Expr* each) { return isCalm(*each); })))
        {
            changed.push_back({result.size(), {}, &item});
            result.emplace_back();
        }
        else if (!isInC && Properties::isByAddress(isExtra ? item.type : type->parameters[i], mode))
        {
            const Place read = place(item);
            const bool isKept = target != nullptr &&
                std::ranges::any_of(target->sources, [&](const ResultSource& source) { return source.isPlace && source.parameter == static_cast<int>(i); });
            if (!isKept && properties.isCopyable(typeOf(read)))
            {
                copyable.push_back({result.size(), read});
            }
            result.push_back(addressOf(read, false));
        }
        else
        {
            Operand made = operand(item);
            const auto later = items.subspan(i + 1);
            const bool isAtRisk = made.kind == Operand::Kind::Copy
                ? !std::ranges::all_of(later, [](const Expr* each) { return isCalm(*each); })
                : !std::ranges::all_of(later, [](const Expr* each) { return isFixed(*each); });
            // What comes out of a list must be there before the list is lent.
            const bool isBehind =
                made.kind == Operand::Kind::Copy && std::ranges::contains(made.place.steps, StepKind::Follow, &Step::kind);
            result.push_back(isAtRisk || isBehind ? keep(std::move(made)) : std::move(made));
        }
        here = outer;
    }
    checkShared(target, items);
    for (const OnlyRead& each : copyable)
    {
        // The function may change what this is in, so it gets a copy of what can be copied.
        const auto isMet = [&](const Changed& other) { return other.lent == nullptr && canMeet(other.place, each.place); };
        if (std::ranges::any_of(changed, isMet) || (changedSelf != nullptr && canMeet(*changedSelf, each.place)))
        {
            result[each.index] = addressOf(keep(read(each.place)).place, false);
        }
    }
    for (Changed& each : changed)
    {
        result[each.index] = each.lent != nullptr ? operand(*each.lent) : addressOf(each.place, true);
    }
    return result;
}

void Builder::callFunction(const Place& target, const Expr& expr)
{
    Call call;
    const Function* called = expr.a->kind == ExprKind::Function ? expr.a->function : nullptr;
    call.function = called;
    std::optional<Operand> self;
    std::optional<Place> changedSelf;
    const Type* type = called != nullptr ? called->type : expr.a->type;
    if (called == nullptr)
    {
        call.kind = CallKind::Pointer;
        call.callee = type->isRaw() ? operand(*expr.a) : lend(*expr.a, true, program.types.withOwnership(type, Ownership::Borrowed));
        for (size_t i = 0; i < type->parameters.size(); ++i)
        {
            const bool isPlace = Properties::isByAddress(type->parameters[i], type->modes[i]) && !properties.isView(type->parameters[i]);
            call.sources.push_back({static_cast<int>(i), isPlace});
        }
    }
    else
    {
        for (const ResultSource& source : called->sources)
        {
            call.sources.push_back({source.parameter + (expr.b != nullptr ? 1 : 0), source.isPlace});
        }
    }
    if (expr.b != nullptr)
    {
        const bool isInterface = expr.kind == ExprKind::CallMethod && called->owner->type->is(TypeKind::Interface);
        call.kind = isInterface ? CallKind::Interface : expr.kind == ExprKind::CallMethod ? CallKind::Virtual : CallKind::Direct;
        call.slot = expr.kind == ExprKind::CallMethod ? expr.index : 0;
        Place object = place(*expr.b);
        const Type* wanted = called->owner->type;
        if (typeOf(object) != wanted && wanted->is(TypeKind::Struct) && typeOf(object)->is(TypeKind::Struct))
        {
            object = with(std::move(object), {StepKind::Base, 0, 0, wanted}); // A method of a base class.
        }
        const PassMode mode = called->self->mode;
        const bool isBehind =
            typeOf(object)->is(TypeKind::Interface) || (typeOf(object)->is(TypeKind::Struct) && typeOf(object)->structure->isClass);
        if (mode == PassMode::Change)
        {
            changedSelf = std::move(object);
            self.emplace();
        }
        else if (mode == PassMode::Read)
        {
            self = addressOf(object, false);
        }
        else if (isBehind)
        {
            // The method takes over the pointer.
            while (object.steps.back().kind != StepKind::Follow)
            {
                object.steps.pop_back();
            }
            object.steps.pop_back();
            self = keep(read(object));
        }
        else
        {
            self = keep(read(object));
        }
    }
    call.arguments = arguments(called, type, expr.items, self ? &*self : nullptr, changedSelf ? &*changedSelf : nullptr);
    if (changedSelf)
    {
        call.arguments[0] = addressOf(*changedSelf, true);
    }
    const bool hasResult = !expr.type->is(TypeKind::Void) && !expr.type->is(TypeKind::Never);
    add(ActionKind::Call, hasResult ? target : Place()).call.push_back(std::move(call));
}

template <typename Failed>
void Builder::constructAt(const Place& object, const Expr& expr, const Failed& whenFailed)
{
    // A function of C++ that gives an object also makes it in place.
    const bool isCall = expr.kind == ExprKind::Call;
    const Function& maker = isCall ? *expr.a->function : *expr.function;
    Call call;
    call.function = &maker;
    call.isConstruction = true;
    std::optional<Operand> self;
    std::optional<Place> changedSelf;
    if (isCall && expr.b != nullptr)
    {
        const bool isChanged = maker.self->mode == PassMode::Change;
        const Place owner = place(*expr.b);
        self = isChanged ? Operand() : addressOf(owner, false);
        changedSelf = isChanged ? std::optional(owner) : std::nullopt;
    }
    std::vector<Operand> made = arguments(&maker, maker.type, expr.items, self ? &*self : nullptr, changedSelf ? &*changedSelf : nullptr);
    if (changedSelf)
    {
        made[0] = addressOf(*changedSelf, true);
    }
    const Place address = fresh(program.types.pointer(typeOf(object), true));
    Value start = value(ValueKind::AddressOf, typeOf(address));
    start.place = object;
    start.isMutable = true;
    start.isForMaking = true;
    assign(address, std::move(start));
    call.arguments.push_back({.kind = Operand::Kind::Move, .constant = nullptr, .place = address, .type = typeOf(address)});
    std::ranges::move(made, std::back_inserter(call.arguments));
    if (!maker.isFallible)
    {
        add(ActionKind::Call).call.push_back(std::move(call));
        add(ActionKind::Initialize, object);
        return;
    }
    const Place status = temporary(maker.result);
    add(ActionKind::Call, status).call.push_back(std::move(call));
    const Place isError = fresh(program.types.boolean);
    Value test = value(ValueKind::IsFailure, program.types.boolean);
    test.place = status;
    assign(isError, std::move(test));
    const uint32_t bad = newBlock();
    const uint32_t good = newBlock();
    const uint32_t after = newBlock();
    finish(ExitKind::Branch, {bad, good}, read(isError));
    enter(bad);
    whenFailed(read(with(status, {StepKind::Failure, 0, 0, maker.result->failure})));
    jump(after);
    enter(good);
    add(ActionKind::Initialize, object);
    jump(after);
    enter(after);
}

void Builder::construct(const Place& target, const Expr& expr)
{
    if (!expr.function->isFallible)
    {
        constructAt(target, expr, [](Operand) {});
        return;
    }
    // The result is known only when the constructor has ended.
    const Place object = temporary(expr.type->element);
    const uint32_t after = newBlock();
    constructAt(object, expr,
        [&](Operand error)
        {
            assign(target, value(ValueKind::Fail, expr.type, {std::move(error)}));
            jump(after);
            enter(newBlock());
        });
    Value made = value(ValueKind::Convert, expr.type, {read(object)});
    made.conversion = Conversion::Succeed;
    assign(target, std::move(made));
    jump(after);
    enter(after);
}

void Builder::makeNew(const Place& target, const Expr& expr)
{
    // From the outside: a result if the constructor can fail, an optional if
    // there may be no memory, and an owned pointer or slice.
    const Type* type = expr.type;
    const Type* resultType = type->is(TypeKind::Result) ? type : nullptr;
    type = resultType != nullptr ? type->element : type;
    const Type* optionalType = type->is(TypeKind::Optional) ? type : nullptr;
    type = optionalType != nullptr ? type->element : type;
    const uint32_t after = newBlock();
    const auto wrap = [&](Operand made, const Type* to, Conversion conversion)
    {
        const Place kept = temporary(to);
        Value wrapped = value(ValueKind::Convert, to, {std::move(made)});
        wrapped.conversion = conversion;
        assign(kept, std::move(wrapped));
        return read(kept);
    };
    const auto give = [&](Operand made)
    {
        if (resultType != nullptr)
        {
            made = wrap(std::move(made), resultType, Conversion::Succeed);
        }
        assign(target, value(ValueKind::Use, expr.type, {std::move(made)}));
        jump(after);
    };

    const Expr& content = *expr.a;
    const bool isFilled = expr.b != nullptr;
    const bool isMade = content.kind == ExprKind::Construct ||
        (content.kind == ExprKind::Call && content.a->kind == ExprKind::Function && content.a->function->made != nullptr);
    std::optional<Operand> first;
    std::optional<Operand> count;
    if (isFilled)
    {
        std::vector<Operand> parts = operands({expr.a, expr.b});
        first = keep(std::move(parts[0]));
        count = keep(std::move(parts[1]));
    }
    else if (!isMade)
    {
        first = operand(content);
    }
    // An array has a fixed length until it is made, and is a slice after that.
    const Type* memoryType = isFilled ? type : program.types.pointer(isMade ? type->element : content.type, true, Ownership::Owned);
    Place memory = temporary(memoryType);
    Value allocation = value(ValueKind::Allocate, optionalType != nullptr ? program.types.optional(memoryType) : memoryType);
    allocation.isChecked = optionalType != nullptr;
    if (count)
    {
        allocation.operands.push_back(*count);
    }
    if (optionalType == nullptr)
    {
        assign(memory, std::move(allocation));
    }
    else
    {
        const Place found = temporary(allocation.type);
        assign(found, std::move(allocation));
        const Place isThere = fresh(program.types.boolean);
        Value test = value(ValueKind::IsPresent, program.types.boolean);
        test.place = found;
        assign(isThere, std::move(test));
        const uint32_t present = newBlock();
        const uint32_t absent = newBlock();
        finish(ExitKind::Branch, {present, absent}, read(isThere));
        enter(absent);
        give(null(optionalType));
        enter(present);
        assign(memory, value(ValueKind::Use, memoryType, {read(with(found, {StepKind::Some, 0, 0, memoryType}))}));
    }
    const Place inside = follow(memory, memoryType);
    if (isFilled)
    {
        const Place index = fresh(program.types.usize);
        assign(index, value(ValueKind::Use, program.types.usize, {number(0, program.types.usize)}));
        const uint32_t test = newBlock();
        const uint32_t body = newBlock();
        const uint32_t done = newBlock();
        jump(test);
        enter(test);
        const Place isLess = fresh(program.types.boolean);
        Value length = value(ValueKind::Length, program.types.usize);
        length.place = memory;
        const Place end = fresh(program.types.usize);
        assign(end, std::move(length));
        Value compared = value(ValueKind::Binary, program.types.boolean, {read(index), read(end)});
        compared.binary = BinaryOperator::Less;
        assign(isLess, std::move(compared));
        finish(ExitKind::Branch, {body, done}, read(isLess));
        enter(body);
        assign(with(inside, {StepKind::Index, index.variable, 0, type->element}), value(ValueKind::Use, type->element, {*first}));
        Value next = value(ValueKind::Binary, program.types.usize, {read(index), number(1, program.types.usize)});
        next.binary = BinaryOperator::WrapAdd;
        assign(index, std::move(next));
        jump(test);
        enter(done);
    }
    else
    {
        add(ActionKind::Forget, inside);
        if (isMade)
        {
            constructAt(inside, content,
                [&](Operand error)
                {
                    assign(target, value(ValueKind::Fail, expr.type, {std::move(error)}));
                    jump(after);
                    enter(newBlock());
                });
        }
        else
        {
            assign(inside, value(ValueKind::Use, content.type, {std::move(*first)}));
        }
    }
    Operand made = read(memory);
    if (memoryType != type)
    {
        made = wrap(std::move(made), type, Conversion::Relax);
    }
    if (optionalType != nullptr)
    {
        made = wrap(std::move(made), optionalType, Conversion::Wrap);
    }
    give(std::move(made));
    enter(after);
}

void Builder::closure(const Place& target, const Expr& expr)
{
    const Function& inner = *expr.function;
    std::unique_ptr<Graph>& made = graphs[&inner];
    if (made == nullptr)
    {
        made = Builder(program, properties, graphs).build(inner);
    }
    const Type* captures = made->captures;
    std::vector<Operand> parts;
    for (size_t i = 0; i < inner.captures.size(); ++i)
    {
        const Place outer = placeOf(*inner.captures[i]);
        const Type* field = captures->structure->fields[i].type;
        parts.push_back(inner.ownsCaptures ? read(outer) : addressOf(outer, field->isMutable, field));
    }
    const Place kept = temporary(captures);
    assign(kept, value(ValueKind::Struct, captures, std::move(parts)));
    Value result = value(ValueKind::Closure, expr.type);
    result.function = &inner;
    if (expr.type->isOwned())
    {
        result.operands.push_back(read(kept));
    }
    else
    {
        result.place = kept;
        result.isMutable = true;
    }
    assign(target, std::move(result));
}

uint32_t Builder::declareAlias(const Local& local, const Place& place)
{
    const Operand address = addressOf(place, local.isMutable);
    const uint32_t made = declareLocal(local);
    graph->variables[made].type = address.type;
    graph->variables[made].isAddress = true;
    begin(made);
    assign(variablePlace(made), value(ValueKind::Use, address.type, {address}));
    endLater(made);
    return made;
}

Place Builder::dataOf(const Place& whole, uint32_t variant, uint32_t index)
{
    return with(whole, {StepKind::Data, index, variant, typeOf(whole)->enumeration->variants[variant].payload[index]});
}

Place Builder::partOf(const Place& place, List<SwitchPart> parts, uint32_t number, uint32_t from)
{
    if (number == from)
    {
        return place;
    }
    const SwitchPart& part = parts[number - 1];
    Place data = dataOf(partOf(place, parts, part.around, from), part.variant, part.index);
    if (!part.isBehindPointer)
    {
        return data;
    }
    const Type* const pointer = typeOf(data);
    return follow(std::move(data), pointer);
}

void Builder::bindOne(const SwitchBinding& binding, const Place& data)
{
    const Local& local = *binding.local;
    here = local.range;
    if (local.isAlias)
    {
        declareAlias(local, data);
        return;
    }
    Operand content = binding.byPointer ? addressOf(data, local.type->isMutable, local.type) : read(data);
    const uint32_t made = declareLocal(local);
    begin(made);
    assign(variablePlace(made), value(ValueKind::Use, local.type, {std::move(content)}));
    endLater(made);
}

void Builder::bind(List<SwitchBinding> bindings, List<SwitchPart> parts, const Place& subject, bool isKept)
{
    if (bindings.empty())
    {
        return;
    }
    if (!isKept)
    {
        takeData(bindings, parts, subject, 0);
        return;
    }
    for (const SwitchBinding& binding : bindings)
    {
        bindOne(binding, dataOf(partOf(subject, parts, binding.part), binding.variant, binding.index));
    }
}

void Builder::takeData(List<SwitchBinding> bindings, List<SwitchPart> parts, const Place& whole, uint32_t number)
{
    // The value came only for this, so all of its data is taken out.
    const auto named = std::ranges::find(bindings, number, &SwitchBinding::part);
    const auto inner = std::ranges::find(parts, number, &SwitchPart::around);
    if (named == bindings.end() && inner == parts.end())
    {
        return; // It ends as a whole.
    }
    const uint32_t variant = named != bindings.end() ? named->variant : inner->variant;
    const List<const Type*> payload = typeOf(whole)->enumeration->variants[variant].payload;
    std::vector<Place> unused; // What has no name ends first.
    for (uint32_t i = 0; i < payload.size(); ++i)
    {
        const Place data = dataOf(whole, variant, i);
        const auto binding =
            std::ranges::find_if(bindings, [&](const SwitchBinding& each) { return each.part == number && each.index == i; });
        const auto part = std::ranges::find_if(parts, [&](const SwitchPart& each) { return each.around == number && each.index == i; });
        if (binding != bindings.end())
        {
            bindOne(*binding, data);
        }
        else if (part != parts.end() && (!part->isBehindPointer || payload[i]->isOwned()))
        {
            // It gets a place of its own, which ends what has no name, and the memory behind a pointer.
            const Place own = temporary(payload[i]);
            assign(own, value(ValueKind::Use, payload[i], {read(data)}));
            takeData(bindings, parts, part->isBehindPointer ? follow(own, payload[i]) : own, static_cast<uint32_t>(part - parts.begin()) + 1);
        }
        else if (part != parts.end())
        {
            // A pointer leads to what belongs to somebody else, so it stays there.
            const auto own = static_cast<uint32_t>(part - parts.begin()) + 1;
            for (const SwitchBinding& each : bindings)
            {
                const auto isInside = [&]
                {
                    uint32_t at = each.part;
                    while (at > own)
                    {
                        at = parts[at - 1].around;
                    }
                    return at == own;
                };
                if (isInside())
                {
                    bindOne(each, dataOf(partOf(follow(data, payload[i]), parts, each.part, own), each.variant, each.index));
                }
            }
        }
        else if (properties.needsDrop(payload[i]))
        {
            unused.push_back(data);
        }
    }
    for (const Place& data : unused)
    {
        const Type* const type = typeOf(data);
        assign(temporary(type), value(ValueKind::Use, type, {read(data)}));
    }
    add(ActionKind::Forget, whole);
}

Place Builder::askTag(const Place& place)
{
    return ask(ValueKind::Tag, typeOf(place)->enumeration->tag, place);
}

void Builder::testParts(const Place& subject, List<SwitchPart> parts, uint32_t whenOther)
{
    for (uint32_t i = 0; i < parts.size(); ++i)
    {
        const Place number = askTag(partOf(subject, parts, i + 1));
        const uint32_t matched = newBlock();
        finish(ExitKind::Switch, {matched, whenOther}, read(number));
        graph->blocks[current].exit.numbers = {*parts[i].tag};
        enter(matched);
    }
}

Place Builder::compareNumber(const Place& number, const APSInt& bound, BinaryOperator op)
{
    Expr* limit = program.arena.create<Expr>();
    limit->kind = ExprKind::Integer;
    limit->type = typeOf(number);
    limit->range = here;
    limit->integer = &bound;
    return calculate(op, program.types.boolean, read(number), constant(*limit));
}

Place Builder::compareText(const Expr& subject, const Place& place, Expr* text)
{
    const Place isSame = fresh(program.types.boolean);
    Expr* test = program.arena.create<Expr>();
    test->kind = ExprKind::Binary;
    test->type = program.types.boolean;
    test->range = here;
    test->binary = BinaryOperator::Equal;
    test->a = const_cast<Expr*>(&subject);
    test->b = text;
    knownPlaces[&subject] = place;
    inScope([&] { into(isSame, *test); });
    knownPlaces.erase(&subject);
    return isSame;
}

void Builder::testCase(const Expr& subjectExpr, const Place& subject, const SwitchCase& tested, uint32_t whenOther)
{
    const uint32_t matched = newBlock();
    if (tested.text != nullptr)
    {
        finish(ExitKind::Branch, {matched, whenOther}, read(compareText(subjectExpr, subject, tested.text)));
        enter(matched);
        return;
    }
    const Place number = subjectExpr.type->is(TypeKind::Enum) ? askTag(subject) : subject;
    if (*tested.low == *tested.high)
    {
        finish(ExitKind::Switch, {matched, whenOther}, read(number));
        graph->blocks[current].exit.numbers = {*tested.low};
    }
    else
    {
        const uint32_t second = newBlock();
        finish(ExitKind::Branch, {second, whenOther}, read(compareNumber(number, *tested.low, BinaryOperator::GreaterEqual)));
        enter(second);
        finish(ExitKind::Branch, {matched, whenOther}, read(compareNumber(number, *tested.high, BinaryOperator::LessEqual)));
    }
    enter(matched);
    testParts(subject, tested.parts, whenOther);
}

void Builder::runBranch(const Place& target, const Expr& expr, const SwitchBranch& branch, const Place& subject)
{
    const bool isKept = isPlace(*expr.a) && expr.a->kind != ExprKind::Temporary;
    bind(branch.bindings, branch.cases.empty() ? List<SwitchPart>() : branch.cases[0].parts, subject, isKept);
    if (branch.value != nullptr)
    {
        into(branch.value->type->is(TypeKind::Void) || branch.value->type->is(TypeKind::Never) ? Place() : target, *branch.value);
    }
    else
    {
        statement(*branch.body);
    }
}

void Builder::switchInOrder(const Place& target, const Expr& expr, const Place& subject, uint32_t after)
{
    for (const SwitchBranch& branch : expr.branches)
    {
        const uint32_t outerEnd = std::exchange(partEnd, branch.value != nullptr ? branch.value->range.end : branch.body->range.end);
        const uint32_t matched = newBlock();
        const uint32_t next = newBlock();
        for (const SwitchCase& each : branch.cases)
        {
            const uint32_t other = newBlock();
            testCase(*expr.a, subject, each, other);
            jump(matched);
            enter(other);
        }
        jump(branch.cases.empty() ? matched : next);
        enter(matched);
        const size_t depth = scopes.size();
        push();
        if (branch.guard != nullptr)
        {
            // Nobody may change the value while the condition looks at it. It is lent until the
            // condition is known.
            here = expr.a->range;
            const Operand lent = addressOf(subject, false);
            const auto giveBack = [&] { assign(fresh(lent.type), value(ValueKind::Use, lent.type, {copy(lent.place, lent.type)})); };
            const List<SwitchPart> parts = branch.cases.empty() ? List<SwitchPart>() : branch.cases[0].parts;
            bind(branch.guardBindings, parts, subject, true);
            const uint32_t passed = newBlock();
            const uint32_t failed = newBlock();
            decide(*branch.guard, passed, failed, depth);
            enter(failed);
            giveBack();
            jump(next);
            enter(passed);
            giveBack();
            if (!branch.bindings.empty() && !isCalm(*branch.guard))
            {
                // A function may have changed what a raw pointer or a global leads to. The names
                // must not stand for data of another variant.
                const uint32_t changed = newBlock();
                testCase(*expr.a, subject, branch.cases[0], changed);
                const uint32_t unchanged = current;
                enter(changed);
                leave(depth, false);
                jump(next);
                enter(unchanged);
            }
        }
        runBranch(target, expr, branch, subject);
        pop();
        partEnd = outerEnd;
        here = expr.range;
        jump(after);
        enter(next);
    }
    // The checker knows that one of them takes every value.
    Expr* text = program.arena.create<Expr>();
    text->kind = ExprKind::String;
    text->type = program.types.text;
    text->range = expr.range;
    text->text = "No case of this 'switch' takes the value.";
    finish(ExitKind::Panic, {}, constant(*text));
}

void Builder::switchOver(const Place& target, const Expr& expr)
{
    const Expr& subjectExpr = *expr.a;
    const Type* type = subjectExpr.type;
    const uint32_t after = newBlock();
    push();
    const Place subject = place(subjectExpr);
    const auto needsOrder = [](const SwitchBranch& branch)
    { return branch.guard != nullptr || std::ranges::any_of(branch.cases, [](const SwitchCase& each) { return !each.parts.empty(); }); };
    if (std::ranges::any_of(expr.branches, needsOrder))
    {
        switchInOrder(target, expr, subject, after);
        enter(after);
        pop();
        return;
    }
    std::vector<uint32_t> blocks;
    for (size_t i = 0; i < expr.branches.size(); ++i)
    {
        blocks.push_back(newBlock());
    }
    uint32_t otherwise = newBlock(); // Nothing, unless there is an `else`.
    for (size_t i = 0; i < expr.branches.size(); ++i)
    {
        otherwise = expr.branches[i].cases.empty() ? blocks[i] : otherwise;
    }
    if (type == program.types.text)
    {
        // One after the other. The compiler of C++ does no better.
        for (size_t i = 0; i < expr.branches.size(); ++i)
        {
            for (const SwitchCase& each : expr.branches[i].cases)
            {
                const Place isSame = compareText(subjectExpr, subject, each.text);
                const uint32_t next = newBlock();
                finish(ExitKind::Branch, {blocks[i], next}, read(isSame));
                enter(next);
            }
        }
        jump(otherwise);
    }
    else
    {
        Place number = subject;
        if (type->is(TypeKind::Enum))
        {
            number = askTag(subject);
        }
        std::vector<APSInt> numbers;
        std::vector<uint32_t> targets;
        for (size_t i = 0; i < expr.branches.size(); ++i)
        {
            for (const SwitchCase& each : expr.branches[i].cases)
            {
                // Longer ranges are compared, so that the graph stays small.
                APSInt distance = *each.high;
                distance -= *each.low;
                if (static_cast<const APInt&>(distance).ugt(64))
                {
                    const uint32_t second = newBlock();
                    const uint32_t next = newBlock();
                    finish(ExitKind::Branch, {second, next}, read(compareNumber(number, *each.low, BinaryOperator::GreaterEqual)));
                    enter(second);
                    finish(ExitKind::Branch, {blocks[i], next}, read(compareNumber(number, *each.high, BinaryOperator::LessEqual)));
                    enter(next);
                    continue;
                }
                for (APSInt at = *each.low;; ++at)
                {
                    numbers.push_back(at);
                    targets.push_back(blocks[i]);
                    if (at == *each.high)
                    {
                        break;
                    }
                }
            }
        }
        targets.push_back(otherwise);
        finish(ExitKind::Switch, std::move(targets), read(number));
        graph->blocks[current].exit.numbers = std::move(numbers);
    }
    for (size_t i = 0; i < expr.branches.size(); ++i)
    {
        const SwitchBranch& branch = expr.branches[i];
        const uint32_t outerEnd =
            std::exchange(partEnd, branch.value != nullptr ? branch.value->range.end : branch.body->range.end);
        enter(blocks[i]);
        inScope([&] { runBranch(target, expr, branch, subject); });
        partEnd = outerEnd;
        here = expr.range;
        jump(after);
    }
    enter(after);
    pop();
}

void Builder::failWith(Operand error)
{
    assign(variablePlace(0), value(ValueKind::Fail, function->result, {std::move(error)}));
    leave(0, true);
    finish(ExitKind::Return);
    enter(newBlock());
}

void Builder::attempt(const Place& target, const Expr& expr)
{
    const Type* type = expr.a->type;
    const Place result = place(*expr.a);
    const Place isError = fresh(program.types.boolean);
    Value test = value(ValueKind::IsFailure, program.types.boolean);
    test.place = result;
    assign(isError, std::move(test));
    const uint32_t bad = newBlock();
    const uint32_t good = newBlock();
    finish(ExitKind::Branch, {bad, good}, read(isError));
    enter(bad);
    failWith(read(with(result, {StepKind::Failure, 0, 0, type->failure})));
    enter(good);
    if (!expr.type->is(TypeKind::Void))
    {
        assign(target, value(ValueKind::Use, expr.type, {read(with(result, {StepKind::Success, 0, 0, type->element}))}));
    }
}

void Builder::handle(const Place& target, const Expr& expr)
{
    const Type* type = expr.a->type;
    const Place result = place(*expr.a);
    const Place isError = fresh(program.types.boolean);
    Value test = value(ValueKind::IsFailure, program.types.boolean);
    test.place = result;
    assign(isError, std::move(test));
    const uint32_t bad = newBlock();
    const uint32_t good = newBlock();
    const uint32_t after = newBlock();
    finish(ExitKind::Branch, {bad, good}, read(isError));
    enter(bad);
    inScope(
        [&]
        {
            const uint32_t outerEnd = std::exchange(partEnd, expr.range.end);
            const uint32_t error = declareLocal(*expr.local);
            partEnd = outerEnd;
            begin(error);
            assign(
                variablePlace(error), value(ValueKind::Use, type->failure, {read(with(result, {StepKind::Failure, 0, 0, type->failure}))}));
            endLater(error);
            if (expr.b != nullptr)
            {
                into(expr.b->type->is(TypeKind::Void) || expr.b->type->is(TypeKind::Never) ? Place() : target, *expr.b);
            }
            else
            {
                statement(*expr.body);
            }
        });
    jump(after);
    enter(good);
    if (!expr.type->is(TypeKind::Void))
    {
        Operand content = read(with(result, {StepKind::Success, 0, 0, type->element}));
        const bool isWrapped = expr.type != type->element; // The fallback can be null.
        Value made = value(isWrapped ? ValueKind::Convert : ValueKind::Use, expr.type, {std::move(content)});
        made.conversion = isWrapped ? Conversion::Wrap : made.conversion;
        assign(target, std::move(made));
    }
    jump(after);
    enter(after);
}

// ------------------------------------------------------------------ statements

void Builder::statement(const Stmt& stmt)
{
    const SourceRange outer = std::exchange(here, stmt.range);
    const uint32_t outerEnd = partEnd;
    if (stmt.kind != StmtKind::Local && stmt.kind != StmtKind::Group && stmt.kind != StmtKind::Unpack)
    {
        partEnd = stmt.range.end;
    }
    switch (stmt.kind)
    {
    case StmtKind::Block:
        inScope(
            [&]
            {
                for (const Stmt* each : stmt.statements)
                {
                    statement(*each);
                }
                here = {std::max(stmt.range.begin, stmt.range.end - 1), stmt.range.end}; // The closing brace.
            });
        break;
    case StmtKind::Group:
        for (const Stmt* each : stmt.statements)
        {
            statement(*each);
        }
        break;
    case StmtKind::Local: localStatement(stmt); break;
    case StmtKind::Assign: assignStatement(stmt); break;
    case StmtKind::Expr:
        inScope(
            [&]
            {
                const Type* type = stmt.value->type;
                if (type->is(TypeKind::Void) || type->is(TypeKind::Never))
                {
                    into({}, *stmt.value);
                }
                else if (!isPlace(*stmt.value))
                {
                    into(temporary(type), *stmt.value);
                }
            });
        break;
    case StmtKind::Discard: add(ActionKind::Disarm, placeOf(*function->self)); break;
    case StmtKind::If: ifStatement(stmt); break;
    case StmtKind::While: whileStatement(stmt); break;
    case StmtKind::ForRange: rangeLoop(stmt); break;
    case StmtKind::ForEach: elementLoop(stmt); break;
    case StmtKind::Return: returnStatement(stmt); break;
    case StmtKind::Fail: inScope([&] { failWith(keep(operand(*stmt.value))); }); break;
    case StmtKind::Break:
    case StmtKind::Continue:
    {
        const auto loop = std::ranges::find(loops, stmt.loop, &Loop::stmt);
        leave(loop->depth, false);
        jump(stmt.kind == StmtKind::Break ? loop->end : loop->next);
        enter(newBlock());
        break;
    }
    case StmtKind::Defer:
        scopes.back().push_back(
            {.kind = stmt.onErrorOnly ? Entry::Kind::ErrorDefer : Entry::Kind::Defer, .variable = None, .body = stmt.body});
        break;
    case StmtKind::Unpack: unpack(stmt); break;
    case StmtKind::Asm: assembly(stmt); break;
    }
    here = outer;
    partEnd = outerEnd;
}

void Builder::unpack(const Stmt& stmt)
{
    const uint32_t yes = newBlock();
    const uint32_t no = newBlock();
    push();
    decide(*stmt.value, yes, no, scopes.size() - 1);
    std::vector<Entry> entries = std::move(scopes.back());
    scopes.pop_back();
    enter(no);
    statement(*stmt.elseBody);
    finish(ExitKind::Unreachable);
    enter(yes);
    const List<SwitchBinding> names = stmt.value->branches[0].bindings;
    const auto isNamed = [&](const Entry& entry)
    {
        return std::ranges::any_of(names, [&](const SwitchBinding& each) { return variables.at(each.local) == entry.variable; });
    };
    const bool isExtended =
        std::ranges::any_of(names, [&](const SwitchBinding& each) { return each.local->isAlias || properties.holdsBorrow(each.local->type); });
    if (!isExtended)
    {
        // What was needed only to find the value ends here, as with any other variable.
        for (const Entry& entry : entries | std::views::reverse)
        {
            if (!isNamed(entry))
            {
                end(entry, false);
                variables.erase(entry.value);
            }
        }
        std::erase_if(entries, [&](const Entry& entry) { return !isNamed(entry); });
    }
    scopes.back().insert(scopes.back().end(), entries.begin(), entries.end());
}

void Builder::localStatement(const Stmt& stmt)
{
    const Local& local = *stmt.local;
    if (local.isAlias)
    {
        const Place whole = place(*stmt.value);
        graph->variables[declareAlias(local, whole)].scope.begin = stmt.range.end;
        return;
    }
    if (stmt.value == nullptr)
    {
        const uint32_t made = declareLocal(local);
        begin(made);
        endLater(made);
        return;
    }
    const uint32_t made = declareLocal(local);
    graph->variables[made].scope.begin = stmt.range.end;
    begin(made);
    // What a value points to must live as long as the value.
    const bool isExtended = properties.holdsBorrow(local.type);
    if (!isExtended)
    {
        push();
    }
    into(variablePlace(made), *stmt.value);
    if (!isExtended)
    {
        pop();
    }
    endLater(made);
}

void Builder::assignStatement(const Stmt& stmt)
{
    push();
    const auto replace = [&](const Place& target, Operand made)
    {
        noteChange(target);
        // An immutable variable gets its only value here.
        const bool isFirst = target.steps.empty() && target.variable != None && !graph->variables[target.variable].isMutable;
        const Type* type = typeOf(target);
        if (!isFirst && properties.needsDrop(type))
        {
            add(ActionKind::Drop, target);
        }
        assign(target, value(ValueKind::Use, type, {std::move(made)}));
    };
    const bool isCall = stmt.isCompound && stmt.value->type == stmt.target->type && stmt.value->b == stmt.target;
    if (isCall)
    {
        const Place target = place(*stmt.target);
        knownPlaces[stmt.target] = target;
        Operand made = operand(*stmt.value);
        knownPlaces.erase(stmt.target);
        replace(target, std::move(made));
    }
    else
    {
        // The new value comes first, as in `list[i] = list[k]`.
        Operand made = operand(*stmt.value);
        if (made.kind != Operand::Kind::Constant && !isCalm(*stmt.target))
        {
            made = keep(std::move(made));
        }
        const Place target = place(*stmt.target);
        if (stmt.isCompound)
        {
            noteChange(target);
            Value whole = value(ValueKind::Binary, stmt.target->type, {read(target), std::move(made)});
            whole.binary = stmt.binary;
            assign(target, std::move(whole));
        }
        else
        {
            replace(target, std::move(made));
        }
    }
    pop();
}

void Builder::ifStatement(const Stmt& first)
{
    const uint32_t after = newBlock();
    // A loop, so a long chain does not use up the stack.
    const Stmt* stmt = &first;
    while (stmt != nullptr && stmt->kind == StmtKind::If)
    {
        const uint32_t yes = newBlock();
        const uint32_t no = newBlock();
        const size_t depth = scopes.size();
        push();
        decide(*stmt->value, yes, no, depth);
        enter(yes);
        statement(*stmt->body);
        pop();
        jump(after);
        enter(no);
        stmt = stmt->elseBody;
    }
    if (stmt != nullptr)
    {
        statement(*stmt);
    }
    jump(after);
    enter(after);
}

void Builder::whileStatement(const Stmt& stmt)
{
    const uint32_t test = newBlock();
    const uint32_t body = newBlock();
    const uint32_t after = newBlock();
    jump(test);
    enter(test);
    const size_t depth = scopes.size();
    push();
    decide(*stmt.value, body, after, depth);
    loops.push_back({&stmt, test, after, depth});
    enter(body);
    statement(*stmt.body);
    pop();
    jump(test);
    loops.pop_back();
    enter(after);
}

void Builder::countedLoop(const Stmt& stmt, const Type* type, const Place& counter, const Place& last, bool isInclusive, llvm::function_ref<void()> round)
{
    const uint32_t test = newBlock();
    const uint32_t body = newBlock();
    const uint32_t next = newBlock();
    const uint32_t after = newBlock();
    const auto compute = [&](BinaryOperator op, const Type* result, Operand left, Operand right)
    {
        const Place made = fresh(result);
        Value combined = value(ValueKind::Binary, result, {std::move(left), std::move(right)});
        combined.binary = op;
        assign(made, std::move(combined));
        return made;
    };
    const auto branchOn = [&](BinaryOperator op, Operand left, Operand right, uint32_t yes, uint32_t no)
    { finish(ExitKind::Branch, {yes, no}, read(compute(op, program.types.boolean, std::move(left), std::move(right)))); };
    // Between those two, there are no characters.
    const auto leaveGap = [&](const Place& place, uint64_t inside, uint64_t outside)
    {
        if (!type->is(TypeKind::Character) || type->bits != 32)
        {
            return;
        }
        const uint32_t skip = newBlock();
        const uint32_t done = newBlock();
        branchOn(BinaryOperator::Equal, read(place), number(inside, type), skip, done);
        enter(skip);
        assign(place, value(ValueKind::Use, type, {number(outside, type)}));
        jump(done);
        enter(done);
    };
    const auto move = [&](bool isDown)
    {
        assign(counter, value(ValueKind::Use, type, {read(compute(isDown ? BinaryOperator::WrapSubtract : BinaryOperator::WrapAdd, type, read(counter), number(1, type)))}));
        leaveGap(counter, isDown ? 0xDFFF : 0xD800, isDown ? 0xD7FF : 0xE000);
    };
    const auto runBody = [&]
    {
        loops.push_back({&stmt, next, after, scopes.size()});
        enter(body);
        round();
        jump(next);
        loops.pop_back();
        enter(next);
    };
    const BinaryOperator isBefore = isInclusive ? BinaryOperator::LessEqual : BinaryOperator::Less;
    if (stmt.step != nullptr)
    {
        // The rounds are counted, because the number after the last one may not exist.
        // In the check of generic code, the type is not known yet.
        const Type* unsignedType = type->is(TypeKind::Parameter) ? type : program.types.integer(type->bits, false);
        const auto as = [&](const Type* wanted, Operand same)
        {
            const Place made = fresh(wanted);
            Value converted = value(ValueKind::Convert, wanted, {std::move(same)});
            converted.conversion = Conversion::Truncate;
            assign(made, std::move(converted));
            return made;
        };
        const Place wanted = fresh(type);
        assign(wanted, value(ValueKind::Use, type, {operand(*stmt.step)}));
        if (stmt.step->kind != ExprKind::Integer)
        {
            const uint32_t wrong = newBlock();
            const uint32_t good = newBlock();
            branchOn(BinaryOperator::Less, read(wanted), number(1, type), wrong, good);
            enter(wrong);
            Expr* text = program.arena.create<Expr>();
            text->kind = ExprKind::String;
            text->type = program.types.text;
            text->range = here;
            text->text = "A loop needs a step above 0.";
            finish(ExitKind::Panic, {}, constant(*text));
            enter(good);
        }
        const Place step = as(unsignedType, read(wanted));
        const Place first = as(unsignedType, read(counter));
        const Place rounds = fresh(unsignedType);
        const Place done = fresh(unsignedType);
        const uint32_t start = newBlock();
        branchOn(isBefore, read(counter), read(last), start, after);
        enter(start);
        Place distance = compute(BinaryOperator::WrapSubtract, unsignedType, read(as(unsignedType, read(last))), read(first));
        if (!isInclusive)
        {
            distance = compute(BinaryOperator::WrapSubtract, unsignedType, read(distance), number(1, unsignedType));
        }
        assign(rounds, value(ValueKind::Use, unsignedType, {read(compute(BinaryOperator::Divide, unsignedType, read(distance), read(step)))}));
        assign(done, value(ValueKind::Use, unsignedType, {number(0, unsignedType)}));
        jump(test);
        enter(test);
        const Place count = stmt.isReversed ? compute(BinaryOperator::WrapSubtract, unsignedType, read(rounds), read(done)) : done;
        const Place way = compute(BinaryOperator::WrapMultiply, unsignedType, read(count), read(step));
        assign(counter, value(ValueKind::Use, type, {read(as(type, read(compute(BinaryOperator::WrapAdd, unsignedType, read(first), read(way)))))}));
        jump(body);
        runBody();
        const uint32_t more = newBlock();
        branchOn(BinaryOperator::Equal, read(done), read(rounds), after, more);
        enter(more);
        assign(done, value(ValueKind::Use, unsignedType, {read(compute(BinaryOperator::WrapAdd, unsignedType, read(done), number(1, unsignedType)))}));
    }
    else if (stmt.isReversed)
    {
        const Place first = fresh(type);
        assign(first, value(ValueKind::Use, type, {read(counter)}));
        const uint32_t start = newBlock();
        branchOn(isBefore, read(counter), read(last), start, after);
        enter(start);
        assign(counter, value(ValueKind::Use, type, {read(last)}));
        if (!isInclusive)
        {
            move(true);
        }
        jump(test);
        enter(test);
        jump(body);
        runBody();
        const uint32_t more = newBlock();
        branchOn(BinaryOperator::Equal, read(counter), read(first), after, more);
        enter(more);
        move(true);
    }
    else
    {
        jump(test);
        enter(test);
        branchOn(isBefore, read(counter), read(last), body, after);
        runBody();
        if (isInclusive)
        {
            // The number after the last one may not exist.
            const uint32_t more = newBlock();
            branchOn(BinaryOperator::Equal, read(counter), read(last), after, more);
            enter(more);
        }
        move(false);
    }
    jump(test);
    enter(after);
}

void Builder::rangeLoop(const Stmt& stmt)
{
    push();
    const Type* type = stmt.local->type;
    std::vector<Operand> bounds = operands({stmt.value, stmt.end});
    const Place counter = fresh(type);
    assign(counter, value(ValueKind::Use, type, {std::move(bounds[0])}));
    const Place last = fresh(type);
    assign(last, value(ValueKind::Use, type, {std::move(bounds[1])}));
    countedLoop(stmt, type, counter, last, stmt.isInclusive,
        [&]
        {
            inScope(
                [&]
                {
                    const uint32_t item = declareLocal(*stmt.local);
                    begin(item);
                    assign(variablePlace(item), value(ValueKind::Use, type, {read(counter)}));
                    endLater(item);
                    statement(*stmt.body);
                });
        });
    pop();
}

void Builder::elementLoop(const Stmt& stmt)
{
    push();
    const Type* usize = program.types.usize;
    const bool isMutable = stmt.isAlias ? stmt.local->isMutable : stmt.byPointer && stmt.local->type->isMutable;
    const Type* element = stmt.value->type->element;
    const Type* sliceType = program.types.slice(element, isMutable);
    // The sequence is borrowed while the loop runs.
    const Place slice = temporary(sliceType);
    assign(slice, value(ValueKind::Use, sliceType, {lend(*stmt.value, isMutable, sliceType)}));
    const Type* keysType = stmt.keys != nullptr ? stmt.keys->type : nullptr;
    const std::optional<Place> keys = keysType != nullptr ? std::optional(temporary(keysType)) : std::nullopt;
    if (keys)
    {
        assign(*keys, value(ValueKind::Use, keysType, {lend(*stmt.keys, false, keysType)}));
    }
    const Place length = fresh(usize);
    Value count = value(ValueKind::Length, usize);
    count.place = slice;
    assign(length, std::move(count));
    const Place counter = fresh(usize);
    assign(counter, value(ValueKind::Use, usize, {number(0, usize)}));
    countedLoop(stmt, usize, counter, length, false,
        [&]
        {
            inScope(
                [&]
                {
                    const Place index = fresh(usize);
                    assign(index, value(ValueKind::Use, usize, {read(counter)}));
                    const Place part = with(follow(slice, sliceType), {StepKind::Index, index.variable, 0, element});
                    Operand content = stmt.isAlias ? addressOf(part, isMutable)
                        : stmt.byPointer           ? addressOf(part, isMutable, stmt.local->type)
                                                   : read(part);
                    const Type* type = content.type;
                    const uint32_t item = declareLocal(*stmt.local);
                    graph->variables[item].type = type;
                    graph->variables[item].isAddress = stmt.isAlias;
                    begin(item);
                    assign(variablePlace(item), value(ValueKind::Use, type, {std::move(content)}));
                    endLater(item);
                    if (stmt.index != nullptr)
                    {
                        Operand first = read(counter);
                        if (keys)
                        {
                            const Place key = with(follow(*keys, keysType), {StepKind::Index, index.variable, 0, keysType->element});
                            first = stmt.index->isAlias ? addressOf(key, false) : read(key);
                        }
                        const Type* firstType = first.type;
                        const uint32_t shown = declareLocal(*stmt.index);
                        graph->variables[shown].type = firstType;
                        graph->variables[shown].isAddress = stmt.index->isAlias;
                        begin(shown);
                        assign(variablePlace(shown), value(ValueKind::Use, firstType, {std::move(first)}));
                        endLater(shown);
                    }
                    statement(*stmt.body);
                });
        });
    pop();
}

void Builder::returnStatement(const Stmt& stmt)
{
    const Place result = variablePlace(0);
    const Type* type = function->result;
    inScope(
        [&]
        {
            const bool hasValue = stmt.value != nullptr && !stmt.value->type->is(TypeKind::Void) && !stmt.value->type->is(TypeKind::Never);
            if (stmt.value != nullptr && !hasValue)
            {
                into({}, *stmt.value);
            }
            if (!type->is(TypeKind::Result))
            {
                if (hasValue)
                {
                    into(result, *stmt.value);
                }
                return;
            }
            std::vector<Operand> parts;
            if (hasValue)
            {
                parts.push_back(operand(*stmt.value));
            }
            Value made = value(ValueKind::Convert, type, std::move(parts));
            made.conversion = Conversion::Succeed;
            assign(result, std::move(made));
        });
    if (function->kind == FunctionKind::Constructor)
    {
        add(ActionKind::Require, placeOf(*function->self));
    }
    leave(0, false);
    finish(ExitKind::Return);
    enter(newBlock());
}

void Builder::assembly(const Stmt& stmt)
{
    push();
    std::vector<Operand> ins;
    std::vector<Place> outs;
    for (const AssemblyOperand& each : stmt.operands)
    {
        const bool isIn = each.kind == AsmOperand::Kind::In || each.kind == AsmOperand::Kind::InOut;
        const bool isOut = each.kind == AsmOperand::Kind::Out || each.kind == AsmOperand::Kind::InOut;
        Place where = isOut ? place(*each.value) : Place();
        if (isOut)
        {
            noteChange(where);
        }
        ins.push_back(!isIn ? Operand() : isOut ? read(where) : operand(*each.value));
        outs.push_back(std::move(where));
    }
    Action& made = add(ActionKind::Assembly);
    made.operands = std::move(ins);
    made.places = std::move(outs);
    made.assembly = &stmt;
    pop();
}

// ------------------------------------------------------------------- functions

void Builder::startConstructor()
{
    const Place self = placeOf(*function->self);
    const Type* type = function->self->type;
    if (!type->is(TypeKind::Struct))
    {
        return;
    }
    const StructInfo& info = *type->structure;
    bool isWhole = false;
    if (function->delegation != nullptr)
    {
        push();
        const Expr& first = *function->delegation;
        here = first.range;
        isWhole = first.type == type || (first.type->is(TypeKind::Result) && first.type->element == type);
        const Place part = isWhole ? self : with(self, {StepKind::Base, 0, 0, info.base->type});
        if (first.kind == ExprKind::Construct)
        {
            constructAt(part, first, [&](Operand error) { failWith(std::move(error)); });
        }
        else
        {
            into(part, first); // The defaults of the fields are enough.
        }
        pop();
        isBaseMade = !isWhole;
    }
    if (Layouts::hasHeader(info))
    {
        add(ActionKind::SetClass, self);
    }
    for (size_t i = info.inheritedFields; i < info.fields.size() && !isWhole; ++i)
    {
        if (const Expr* start = info.fields[i].defaultValue)
        {
            assign(with(self, {StepKind::Field, static_cast<uint32_t>(i), 0, info.fields[i].type}),
                value(ValueKind::Use, start->type, {constant(*start)}));
        }
    }
}

std::unique_ptr<Graph> Builder::build(const Function& built)
{
    function = &built;
    auto result = std::make_unique<Graph>();
    graph = result.get();
    graph->function = &built;
    graph->name = built.linkName;
    graph->ownsCaptures = built.ownsCaptures;
    here = built.declaration != nullptr && built.self != nullptr ? built.self->range : built.body->range;
    enter(newBlock());
    declare({.name = "", .type = built.result, .range = here, .isMutable = true});
    push();
    const bool isInC = built.isExtern || built.isExported;
    if (!built.captures.empty())
    {
        StructInfo& info = program.structs.emplace_back();
        info.name = "variables";
        info.module = built.module;
        info.state = State::Done;
        info.isRef = true;
        info.type = program.types.structure(info.name, &info);
        graph->captures = info.type;
        environment = declare({.type = program.types.pointer(info.type, true), .range = here, .isParameter = true, .isAddress = true});
        graph->parameters.push_back(environment);
        for (const Local* each : built.captures)
        {
            captured.emplace(each, static_cast<uint32_t>(captured.size()));
        }
        isCaptureChanged.resize(captured.size());
    }
    const auto addParameter = [&](const Local& local, bool isByAddress, const Type* type)
    {
        const uint32_t made = declareLocal(local);
        Variable& variable = graph->variables[made];
        variable.type = type;
        variable.isParameter = true;
        variable.isAddress = isByAddress;
        graph->parameters.push_back(made);
        endLater(made);
    };
    if (built.self != nullptr)
    {
        const Local& self = *built.self;
        const bool isObject = self.type->is(TypeKind::Struct) && self.type->structure->isClass;
        if (built.kind == FunctionKind::Constructor)
        {
            const uint32_t made = declareLocal(self);
            graph->variables[made].isParameter = true;
            graph->variables[made].isPlaceOfCaller = true;
            graph->parameters.push_back(made);
            scopes.back().push_back({.kind = Entry::Kind::Unfinished, .variable = made, .body = nullptr});
        }
        else if (self.mode == PassMode::Take && isObject)
        {
            // The method owns the pointer, and with that the object.
            addParameter(self, false, program.types.pointer(self.type, true, Ownership::Owned));
            graph->variables.back().isAddress = true;
        }
        else if (self.mode == PassMode::Take)
        {
            addParameter(self, false, self.type);
        }
        else
        {
            const bool isMutable = self.mode == PassMode::Change;
            addParameter(self, true,
                self.type->is(TypeKind::Interface) ? program.types.interfacePointer(self.type, isMutable)
                                                   : program.types.pointer(self.type, isMutable));
        }
    }
    for (const Local* parameter : built.parameters)
    {
        const bool isByAddress =
            Properties::isByAddress(parameter->type, parameter->mode) && (!isInC || parameter->mode == PassMode::Change);
        addParameter(*parameter, isByAddress,
            isByAddress ? program.types.pointer(parameter->type, parameter->mode == PassMode::Change) : parameter->type);
    }
    if (built.kind == FunctionKind::Constructor)
    {
        startConstructor();
    }
    statement(*built.body);
    here = {std::max(built.body->range.begin, built.body->range.end - 1), built.body->range.end};
    finishFunction();
    if (graph->captures != nullptr)
    {
        std::vector<Field> fields(built.captures.size());
        for (size_t i = 0; i < fields.size(); ++i)
        {
            fields[i].name = built.captures[i]->name;
            fields[i].type =
                built.ownsCaptures ? built.captures[i]->type : program.types.pointer(built.captures[i]->type, isCaptureChanged[i]);
        }
        graph->changedCaptures = isCaptureChanged;
        graph->captures->structure->fields = program.arena.copy(fields);
    }
    return result;
}

void Builder::finishFunction()
{
    // The end of the body is a return, if it can be reached at all.
    const bool isNothing = function->success->is(TypeKind::Void);
    if (isNothing && function->result->is(TypeKind::Result))
    {
        Value made = value(ValueKind::Convert, function->result);
        made.conversion = Conversion::Succeed;
        assign(variablePlace(0), std::move(made));
    }
    if (function->kind == FunctionKind::Constructor)
    {
        add(ActionKind::Require, placeOf(*function->self));
    }
    leave(0, false);
    finish(isNothing ? ExitKind::Return : ExitKind::Unreachable);
    scopes.pop_back();
}

} // namespace tempra
