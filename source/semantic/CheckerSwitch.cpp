#include "semantic/Checker.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

Expr* Checker::checkSubject(const Node* node, bool isTaken, bool pointsIntoIt)
{
    Expr* subject = settle(pointsIntoIt ? checkPlace(node) : checkValue(node, nullptr));
    if (!isTaken || subject->type->isError())
    {
        return subject;
    }
    if (!isPlace(subject))
    {
        errorWithHint(subject->range, "'own' is not needed, because this value already belongs to nobody else", "remove 'own'");
    }
    return temporary(subject);
}

void Checker::allowNames(const Node* condition)
{
    // A loop, so a long chain does not use up the stack.
    namingConditions.insert(condition);
    for (const auto* both = as<BinaryExpr>(condition); both != nullptr && both->op == BinaryOperator::And; both = as<BinaryExpr>(both->left))
    {
        namingConditions.insert(both->right);
        namingConditions.insert(both->left);
        if (const auto* inner = as<BinaryExpr>(both->right); inner != nullptr && inner->op == BinaryOperator::And)
        {
            allowNames(inner); // In parentheses.
        }
    }
}

Expr* Checker::checkIs(const IsExpr& node)
{
    const SourceRange range = rangeOf(&node);
    const bool pointsIntoIt =
        !node.isTaken && std::ranges::any_of(node.pattern.bindings, [](const Binding& binding) { return binding.kind != BindingKind::Value; });
    Expr* subject = checkSubject(node.subject, node.isTaken, pointsIntoIt);
    SwitchState state{subject->type, {}, {}, {}};
    state.isTaken = node.isTaken;
    if (subject->type->is(TypeKind::Enum))
    {
        resolveEnum(*subject->type->enumeration);
        state.variants.resize(subject->type->enumeration->variants.size());
        if (pointsIntoIt && !isPlace(subject))
        {
            error(subject->range, "this is a temporary value, so nothing can point into it").help("store it in a variable first");
            state.type = types.error;
        }
    }
    else if (!subject->type->isError())
    {
        errorWithHint(subject->range, std::format("'is' asks for a value of an enum, but this is {}", quoted(subject->type)),
            subject->type->is(TypeKind::Optional)      ? std::format("write '{0} != null && {0} is ...'", shown(subject->range))
                : subject->type->is(TypeKind::Pointer) ? std::format("write '*{} is ...'", shown(subject->range))
                                                       : "compare it with '=='");
        state.type = types.error;
    }
    const bool hasNames = std::ranges::any_of(node.pattern.bindings, [](const Binding& binding) { return binding.name.text != "_"; });
    if (hasNames && !namingConditions.contains(&node))
    {
        error(rangeOf(node.pattern.variant), "the names behind '.{}' could stand for nothing here", node.pattern.variant.text)
            .help("use this as the condition of an 'if' or a 'while', alone or with '&&'")
            .note("data has a name only where it is certain that it is there")
            .explain("missing-case");
        state.type = types.error;
    }
    const size_t errorCount = errorsFound;
    SwitchArm arm;
    arm.body = const_cast<IsExpr*>(&node); // Where an error is shown that belongs to no pattern.
    std::vector<SwitchCase> cases;
    std::vector<SwitchBinding> bindings;
    checkPattern(node.pattern, arm, state, subject, cases, bindings);
    if (state.type->isError() || cases.empty() || errorsFound != errorCount)
    {
        return errorExpr(range);
    }
    SwitchBranch branch;
    branch.cases = program.arena.copy(cases);
    branch.bindings = program.arena.copy(bindings);
    Expr* expr = make(ExprKind::Is, types.boolean, range, subject);
    expr->branches = program.arena.copy(std::vector{branch});
    expr->byAddress = isPlace(subject);
    return expr;
}

Expr* Checker::checkSwitch(const SwitchExpr& node, const Type* wanted, bool isStatement)
{
    const SourceRange range = rangeOf(&node);
    const bool pointsIntoIt = !node.isTaken && std::ranges::any_of(node.arms,
        [](const SwitchArm& arm)
        {
            return std::ranges::any_of(arm.patterns,
                [](const Pattern& pattern) {
                    return std::ranges::any_of(pattern.bindings, [](const Binding& binding) { return binding.kind != BindingKind::Value; });
                });
        });
    Expr* subject = checkSubject(node.subject, node.isTaken, pointsIntoIt);
    if (subject->type == coreType("string"))
    {
        subject = coerce(subject, types.text);
    }
    // The data stays where it is, as long as somebody else has it.
    const bool byAddress = isPlace(subject);
    SwitchState state{subject->type, {}, {}, {}};
    state.isTaken = node.isTaken;
    const Type* type = subject->type;
    const bool isNumber = type->is(TypeKind::Integer) || type->is(TypeKind::Character) || type->is(TypeKind::Bool);
    if (type->is(TypeKind::Enum))
    {
        resolveEnum(*type->enumeration);
        state.variants.resize(type->enumeration->variants.size());
    }
    else if (!isNumber && type != types.text && !type->isError())
    {
        errorWithHint(subject->range, std::format("a 'switch' does not work on {}", quoted(type)),
            type->is(TypeKind::Optional) ? "check first that it is not null, or give another value with '\?\?'" : "use 'if' and 'else if'");
        state.type = types.error;
    }
    if (type->is(TypeKind::Character) && type->bits == 32)
    {
        state.coverage.add(literal(0xD800), literal(0xDFFF)); // No characters.
    }
    if (pointsIntoIt && !type->isError() && !byAddress)
    {
        error(subject->range, "this is a temporary value, so a case cannot point into it").help("store it in a variable first");
        state.type = types.error;
    }

    std::vector<SwitchBranch> branches;
    const Facts before = body.present;
    const bool reachable = body.isReachable;
    bool anyReachable = false;
    Facts after;
    for (const SwitchArm& arm : node.arms)
    {
        body.present = before;
        body.isReachable = reachable;
        branches.push_back(checkArm(arm, state, subject, wanted, isStatement));
        if (body.isReachable)
        {
            after = anyReachable ? common(after, body.present) : body.present;
            anyReachable = true;
        }
    }
    checkCoverage(state, range);
    body.present = anyReachable ? after : before;
    // The caller sees the type 'never' if no arm reaches its end.
    body.isReachable = reachable;
    const Type* result = anyReachable || !reachable ? types.voidType : types.never;
    if (!isStatement)
    {
        result = joinArms(branches, wanted, range);
    }
    const bool isBroken =
        std::ranges::any_of(branches, [](const SwitchBranch& branch) { return branch.value != nullptr && branch.value->type->isError(); });
    if (isBroken || state.type->isError() || result->isError())
    {
        body.isReachable = reachable && (anyReachable || branches.empty());
        return errorExpr(range);
    }
    Expr* expr = make(ExprKind::Switch, result, range, subject);
    expr->branches = program.arena.copy(branches);
    expr->byAddress = byAddress;
    return expr;
}

SwitchBranch Checker::checkArm(const SwitchArm& arm, SwitchState& state, Expr* subject, const Type* wanted, bool isStatement)
{
    SwitchBranch branch;
    std::vector<SwitchCase> cases;
    std::vector<SwitchBinding> bindings;
    const size_t scope = body.locals.size();
    for (const Pattern& pattern : arm.patterns)
    {
        if (state.hasElse)
        {
            error(patternRange(pattern, arm), "this case can never match, because it comes after 'else'")
                .help("move it above 'else'")
                .explain("unreachable-case");
        }
        if (pattern.kind == Pattern::Kind::Else)
        {
            state.hasElse = true;
            continue;
        }
        const bool hasNames = std::ranges::any_of(pattern.bindings, [](const Binding& binding) { return binding.name.text != "_"; });
        if (hasNames && arm.patterns.size() > 1)
        {
            error(rangeOf(pattern.variant), "a case that names its data must stand alone").help("write one case for each value");
        }
        checkPattern(pattern, arm, state, subject, cases, bindings);
    }
    branch.cases = program.arena.copy(cases);
    branch.bindings = program.arena.copy(bindings);
    if (const auto* block = as<Block>(arm.body))
    {
        branch.body = checkBlock(*block);
        if (!isStatement && body.isReachable)
        {
            errorWithHint(rangeOf(block), "this block must provide a value or leave", "end it with 'return', 'fail', 'break' or 'continue'")
                .note("the result of the 'switch' is used, and a block has no value");
        }
    }
    else if (arm.body->kind == NodeKind::AssignStmt)
    {
        branch.body = checkStatement(arm.body);
        if (!isStatement)
        {
            errorWithHint(rangeOf(arm.body), "an assignment has no value, but this case needs one",
                "write '==' to compare, or put the assignment in braces");
        }
    }
    else
    {
        branch.value = checkValue(arm.body, isStatement ? nullptr : wanted);
        const Type* type = branch.value->type;
        if (isStatement && !type->isError() && !type->is(TypeKind::Void) && !type->is(TypeKind::Never))
        {
            errorWithHint(rangeOf(arm.body),
                type->is(TypeKind::Result) ? "this call can fail, but its error is not handled" : "this value is not used",
                type->is(TypeKind::Result) ? "write 'try' before it to pass the error on"
                                           : "use the result of the 'switch', or put the call in braces")
                .explain(type->is(TypeKind::Result) ? "unhandled-error" : "unused-result");
            branch.value = errorExpr(rangeOf(arm.body));
        }
    }
    body.locals.resize(scope);
    return branch;
}

SourceRange Checker::patternRange(const Pattern& pattern, const SwitchArm& arm) const
{
    return pattern.low != nullptr ? rangeOf(pattern.low) : pattern.variant ? rangeOf(pattern.variant) : rangeOf(arm.body);
}

void Checker::checkPattern(const Pattern& pattern, const SwitchArm& arm, SwitchState& state, Expr* subject, std::vector<SwitchCase>& cases,
    std::vector<SwitchBinding>& bindings)
{
    const Type* type = state.type;
    const SourceRange range = patternRange(pattern, arm);
    if (pattern.kind == Pattern::Kind::Variant)
    {
        int index = -1;
        if (isSuggested(pattern.variant))
        {
            suggestVariants(type);
        }
        if (type->is(TypeKind::Enum) && pattern.variant)
        {
            index = findVariant(*type->enumeration, pattern.variant);
        }
        else if (!type->isError() && pattern.variant)
        {
            error(range, "'.{}' is a value of an enum, but this switches on {}", pattern.variant.text, quoted(type));
        }
        if (index >= 0)
        {
            addVariant(static_cast<size_t>(index), range, state, cases);
        }
        bindData(pattern, index, state, subject, bindings);
        return;
    }
    const Type* wanted = type->isError() ? nullptr : type;
    Expr* low = checkConstant(pattern.low, wanted, "a case");
    Expr* high = pattern.high != nullptr ? checkConstant(pattern.high, wanted, "a case") : low;
    if (type->isError() || low->kind == ExprKind::Error || high->kind == ExprKind::Error || low->kind == ExprKind::Unknown ||
        high->kind == ExprKind::Unknown)
    {
        return;
    }
    if (type == types.text)
    {
        if (pattern.high != nullptr)
        {
            error(range, "a text cannot be in a range").help("write each text, separated by ','");
        }
        else if (std::ranges::contains(state.texts, low->text))
        {
            error(range, "this case can never match, because an earlier one already does").help("remove it").explain("unreachable-case");
        }
        state.texts.push_back(low->text);
        cases.push_back({nullptr, nullptr, low});
        return;
    }
    if (low->kind == ExprKind::Variant)
    {
        if (pattern.high != nullptr)
        {
            error(range, "the values of an enum have no ranges").help("write each value, separated by ','");
            return;
        }
        addVariant(static_cast<size_t>(low->index), range, state, cases);
        return;
    }
    if (*low->integer > *high->integer)
    {
        error(range, "this range is empty").help("write the smaller number first");
        return;
    }
    if (!state.coverage.add(widened(*low->integer), widened(*high->integer)))
    {
        error(range, "this case can never match, because earlier ones already cover it").help("remove it").explain("unreachable-case");
    }
    cases.push_back({low->integer, high->integer, nullptr});
}

void Checker::addVariant(size_t index, SourceRange range, SwitchState& state, std::vector<SwitchCase>& cases)
{
    if (state.variants[index])
    {
        error(range, "this case can never match, because an earlier one already does").help("remove it").explain("unreachable-case");
    }
    state.variants[index] = true;
    const APSInt* value = state.type->enumeration->variants[index].value;
    cases.push_back({value, value, nullptr});
}

void Checker::bindData(const Pattern& pattern, int index, SwitchState& state, Expr* subject, std::vector<SwitchBinding>& bindings)
{
    const List<const Type*> payload =
        index >= 0 ? state.type->enumeration->variants[static_cast<size_t>(index)].payload : List<const Type*>();
    if (index >= 0 && !pattern.bindings.empty() && pattern.bindings.size() != payload.size())
    {
        error(rangeOf(pattern.variant), "'{}' holds {} value{}, but {} are named here", pattern.variant.text, payload.size(),
            payload.size() == 1 ? "" : "s", pattern.bindings.size())
            .help("write one name for each value, or '_' for one that is not needed")
            .explain("missing-case");
        index = -1;
    }
    for (size_t i = 0; i < pattern.bindings.size(); ++i)
    {
        const Binding& binding = pattern.bindings[i];
        const bool isChange = binding.kind == BindingKind::Change;
        const bool byPointer = binding.kind != BindingKind::Value && !isChange;
        const bool isMutable = binding.kind == BindingKind::MutablePointer;
        const Type* type = index >= 0 ? payload[i] : types.error;
        if (byPointer && index >= 0)
        {
            if (isMutable && !requireMutable(subject, "point into"))
            {
                type = types.error;
            }
            type = types.pointer(type, isMutable);
        }
        if (byPointer && state.isTaken)
        {
            errorWithHint(
                rangeOf(binding.name), "a pointer into this value would outlive it", "remove '*', because the case already owns the data")
                .explain("dangling-pointer");
        }
        if (isChange && index >= 0 && !state.isTaken && !requireMutable(subject, "change"))
        {
            type = types.error;
        }
        Local* local = declareLocal(binding.name, type, isChange);
        local->isAlias = (isChange && !state.isTaken) || (!byPointer && isPlace(subject) && !type->isError() && !isCopyable(type));
        local->isOfCase = true;
        if (index >= 0 && binding.name.text != "_")
        {
            bindings.push_back({local, static_cast<uint32_t>(index), static_cast<uint32_t>(i), byPointer});
        }
    }
}

std::string Checker::emptyValue(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Integer: return "0";
    case TypeKind::Float: return "0";
    case TypeKind::Bool: return "false";
    case TypeKind::Character: return "'\\0'";
    case TypeKind::Optional: return "null";
    case TypeKind::Slice: return type->element != nullptr && type->element->is(TypeKind::Character) ? "\"\"" : "[]";
    case TypeKind::Enum: return type->enumeration->variants.empty() ? "" : std::format(".{}", type->enumeration->variants[0].name);
    case TypeKind::Struct: return type == coreType("string") ? "\"\"" : toString(type) + " {}";
    default: return "null";
    }
}

void Checker::checkCoverage(const SwitchState& state, SourceRange range)
{
    const Type* type = state.type;
    if (type->isError())
    {
        return;
    }
    const SourceRange word{range.begin, range.begin + 6}; // `switch`
    if (type->is(TypeKind::Enum))
    {
        std::string names;
        std::vector<std::string> missing;
        size_t count = 0;
        for (size_t i = 0; i < state.variants.size(); ++i)
        {
            if (state.variants[i])
            {
                continue;
            }
            const Variant& variant = type->enumeration->variants[i];
            if (noted != nullptr && !state.hasElse)
            {
                std::string bindings;
                for (size_t k = 0; k < variant.payload.size(); ++k)
                {
                    bindings += variant.payload.size() == 1 ? "value" : std::format("{}value{}", k == 0 ? "" : ", ", k + 1);
                }
                missing.push_back(std::format(".{}{} => {{}}", variant.name, bindings.empty() ? "" : "(" + bindings + ")"));
            }
            if (++count <= 3)
            {
                names += std::format("{}'.{}'", names.empty() ? "" : ", ", variant.name);
            }
        }
        if (count == 0 && state.hasElse && !state.variants.empty())
        {
            error(word, "'else' can never match, because every value has a case").help("remove it").explain("unreachable-case");
        }
        else if (count > 0 && !state.hasElse)
        {
            if (noted != nullptr)
            {
                noted->missing[{module, word.begin}] = std::move(missing);
            }
            errorWithHint(word, std::format("this 'switch' has no case for {}{}", names, count > 3 ? " and more" : ""),
                "add a case for each, or 'else => ...' for all others")
                .explain("missing-case");
        }
        return;
    }
    bool isComplete = false;
    if (type != types.text)
    {
        const unsigned bits = type->is(TypeKind::Bool) ? 1u : type->bits;
        const unsigned width = std::max(LiteralBits, bits + 1);
        const bool isUnicode = type->is(TypeKind::Character) && bits == 32;
        const APInt largest = isUnicode ? APInt(width, 0x10FFFF)
            : type->isSigned            ? APInt::getSignedMaxValue(bits).sext(width)
                                        : APInt::getMaxValue(bits).zext(width);
        const APInt smallest = type->isSigned ? APInt::getSignedMinValue(bits).sext(width) : APInt(width, 0);
        isComplete = state.coverage.isCovered(APSInt(smallest, false), APSInt(largest, false));
    }
    if (isComplete && state.hasElse)
    {
        error(word, "'else' can never match, because every value has a case").help("remove it").explain("unreachable-case");
    }
    else if (!isComplete && !state.hasElse)
    {
        errorWithHint(
            word, std::format("this 'switch' does not cover every '{}'", toString(type)), "add 'else => ...' for all other values")
            .explain("missing-case");
    }
}

const Type* Checker::joinArms(List<SwitchBranch> branches, const Type* wanted, SourceRange range)
{
    std::vector<Expr**> values;
    for (SwitchBranch& branch : branches)
    {
        if (branch.value == nullptr || branch.value->type->is(TypeKind::Never))
        {
            continue;
        }
        if (branch.value->type->isError())
        {
            return types.error;
        }
        if (branch.value->type->is(TypeKind::Void))
        {
            error(branch.value->range, "this case gives no value, but the others do")
                .help("write a value, or leave with 'return', 'fail', 'break' or 'continue'");
            return types.error;
        }
        values.push_back(&branch.value);
    }
    if (values.empty())
    {
        return types.never;
    }
    const auto canBecome = [&](Expr* value, const Type* type)
    {
        const Quiet quiet(*this);
        const Expr* result = value->isUntyped ? value : tryCoerce(value, type);
        return result != nullptr && result->kind != ExprKind::Error;
    };
    std::vector<Expr*> given;
    std::ranges::transform(values, std::back_inserter(given), [](Expr** value) { return *value; });
    const Type* type = wouldEndEarly(given, wanted) ? nullptr : wanted;
    const bool allFit =
        type != nullptr && std::ranges::all_of(values, [&](Expr** value) { return (*value)->isUntyped || canBecome(*value, type); });
    if (!allFit)
    {
        type = nullptr;
        bool hasNull = false;
        for (Expr** value : values)
        {
            if ((*value)->kind == ExprKind::Null)
            {
                hasNull = true;
            }
            else if (!(*value)->isUntyped && (type == nullptr || !canBecome(*value, type)))
            {
                type = (*value)->type;
            }
        }
        for (Expr** value : values)
        {
            if (type == nullptr && (*value)->isUntyped)
            {
                type = settle(*value)->type;
            }
        }
        if (type == nullptr)
        {
            error(range, "the type of 'null' cannot be inferred here")
                .help("write the type of the variable, as in '?int32 name'")
                .explain("cannot-infer");
            return types.error;
        }
        if (hasNull && !type->is(TypeKind::Optional))
        {
            type = types.optional(type);
        }
    }
    for (Expr** value : values)
    {
        *value = coerce(*value, type);
        if ((*value)->kind == ExprKind::Error)
        {
            return types.error;
        }
    }
    return type;
}

} // namespace tempra
