#include "semantic/Checker.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

Expr* Checker::checkSubject(const Node* node, bool isTaken, bool pointsIntoIt)
{
    Expr* subject = settle(pointsIntoIt ? checkPlace(node) : checkValue(node, nullptr));
    if (pointsIntoIt && isPlace(subject) && !requireAligned(subject))
    {
        return errorExpr(subject->range);
    }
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

namespace
{

/// Whether a name in a pattern leads back to what it looks at.
bool pointsInto(const Pattern& pattern)
{
    return std::ranges::any_of(pattern.bindings,
        [](const Binding& binding) { return binding.inner != nullptr ? pointsInto(*binding.inner) : binding.kind != BindingKind::Value; });
}

bool givesNames(const Pattern& pattern)
{
    return std::ranges::any_of(pattern.bindings,
        [](const Binding& binding) { return binding.inner != nullptr ? givesNames(*binding.inner) : binding.name.text != "_"; });
}

bool looksInside(const Pattern& pattern)
{
    return std::ranges::any_of(pattern.bindings, [](const Binding& binding) { return binding.inner != nullptr; });
}

} // namespace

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

Expr* Checker::checkNamedValue(const NamedValue& node)
{
    const SourceRange range = rangeOf(&node);
    Expr* value = settle(checkValue(node.value, nullptr));
    const Type* type = value->type;
    if (type->is(TypeKind::Pointer) && !type->isOwned() && !type->isRaw() && type->element->is(TypeKind::Optional))
    {
        // `&maybe` leads to what is in it, if there is something.
        type = types.optional(types.pointer(type->element->element, type->isMutable));
        value = coerce(value, type);
    }
    const Type* found = types.error;
    if (value->kind == ExprKind::Null)
    {
        error(value->range, "this is always null, so the condition never holds").help("remove the 'if'").explain("optional");
    }
    else if (type->is(TypeKind::Optional))
    {
        found = type->element;
    }
    else if (!type->isError())
    {
        const std::string code = shown(value->range);
        errorWithHint(value->range,
            std::format("a condition can only name a value that may be null, but this is {}", value->isUntyped ? "a number" : quoted(type)),
            type->is(TypeKind::Result)     ? "write 'try' before it to pass the error on, or 'catch (e) ...' after it to handle the error"
                : type->is(TypeKind::Bool) ? std::format("write 'if ({})', or declare the variable in a statement of its own", code)
                                           : "declare the variable in a statement of its own, without a condition")
            .explain("condition");
    }
    const bool isAllowed = namingConditions.contains(&node);
    if (!isAllowed)
    {
        error(rangeOf(node.name), "'{}' might not have a value here", node.name.text)
            .help("use this as the condition of an 'if' or a 'while', alone or with '&&'")
            .note("the variable exists only where it is certain that it has a value")
            .explain("optional");
    }
    if (node.name.text == "_")
    {
        errorWithHint(rangeOf(node.name), "'_' does not give the value a name", std::format("write '{} != null'", shown(value->range)))
            .explain("optional");
        found = types.error;
    }
    Local* local = declareLocal(node.name, found, node.isMutable);
    if (found->isError() || !isAllowed)
    {
        return errorExpr(range);
    }
    Expr* expr = make(ExprKind::NamedValue, types.boolean, range, value);
    expr->local = local;
    return expr;
}

Expr* Checker::checkInRange(const InRange& node)
{
    const SourceRange range = rangeOf(&node);
    Expr* value = checkValue(node.value, nullptr);
    Expr* low = checkValue(node.low, nullptr);
    Expr* high = checkValue(node.high, nullptr);
    if (value->type->isError() || low->type->isError() || high->type->isError())
    {
        return errorExpr(range);
    }
    if (value->type->is(TypeKind::Optional))
    {
        errorWithHint(value->range, std::format("this may be null, because its type is {}", quoted(value->type)),
            std::format("write '{0} != null && {0} in ...'", shown(value->range)))
            .explain("optional");
        return errorExpr(range);
    }
    // Any one of them can give the others its type.
    if ((value->isUntyped && !unify(low, high)) || !unify(value, low) || !unify(value, high) || !unify(value, low))
    {
        return errorExpr(range);
    }
    const Type* type = value->type;
    if (type != low->type || type != high->type || (!isNumeric(type) && !type->is(TypeKind::Character)))
    {
        const Expr* const wrong = !isNumeric(type) && !type->is(TypeKind::Character) ? value : low->type != type ? low : high;
        errorWithHint(wrong->range, std::format("a range has numbers or characters of one type, found {}", quoted(wrong->type)),
            "compare the value with '<' and '<='")
            .explain("mixed-types");
        return errorExpr(range);
    }
    if (low->kind == ExprKind::Integer && high->kind == ExprKind::Integer &&
        (*high->integer < *low->integer || (!node.isInclusive && *high->integer == *low->integer)))
    {
        errorWithHint({low->range.begin, high->range.end}, "this range is empty, so nothing is in it",
            *high->integer < *low->integer ? "write the smaller number first" : "write '..=' to include the last number");
        return errorExpr(range);
    }
    Expr* expr = make(ExprKind::InRange, types.boolean, range, value, low);
    expr->c = high;
    expr->isInclusive = node.isInclusive;
    return expr;
}

Expr* Checker::checkIs(const IsExpr& node, bool isUnpacked)
{
    const SourceRange range = rangeOf(&node);
    const bool pointsIntoIt = !node.isTaken && pointsInto(node.pattern);
    Expr* subject = checkSubject(node.subject, node.isTaken, pointsIntoIt);
    SwitchState state;
    state.type = subject->type;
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
        const bool isOptional = subject->type->is(TypeKind::Optional);
        const std::string code = shown(subject->range);
        errorWithHint(subject->range,
            std::format("{} a value of an enum, but this is {}", isUnpacked ? "only data can be unpacked from" : "'is' checks for",
                quoted(subject->type)),
            subject->type->is(TypeKind::Pointer) ? std::format("write '*{}{}'", code, isUnpacked ? "" : " is ...")
                : isOptional && isUnpacked       ? std::format("write '({} ?? return)' for the value, or what else should happen", code)
                : isOptional                     ? std::format("write '{0} != null && {0} is ...'", code)
                : isUnpacked                     ? "declare each variable in a statement of its own"
                                                 : "compare it with '=='");
        state.type = types.error;
    }
    if (givesNames(node.pattern) && !namingConditions.contains(&node))
    {
        error(rangeOf(node.pattern.variant), "the names in '.{}' might not have values here", node.pattern.variant.text)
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
    const bool pointsIntoIt =
        !node.isTaken && std::ranges::any_of(node.arms, [](const SwitchArm& arm) { return std::ranges::any_of(arm.patterns, pointsInto); });
    Expr* subject = checkSubject(node.subject, node.isTaken, pointsIntoIt);
    if (subject->type == coreType("string"))
    {
        subject = coerce(subject, types.text);
    }
    // The data stays where it is, as long as somebody else has it.
    const bool byAddress = isPlace(subject);
    SwitchState state;
    state.type = subject->type;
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
    Facts before = body.present;
    const bool reachable = body.isReachable;
    bool anyReachable = false;
    Facts after;
    for (const SwitchArm& arm : node.arms)
    {
        body.present = before;
        body.isReachable = reachable;
        if (arm.guard != nullptr)
        {
            forgetChanged(arm.guard); // The cases after this one run after its condition.
            before = body.present;
        }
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
    state.isGuarded = arm.guard != nullptr;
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
        if (givesNames(pattern) && arm.patterns.size() > 1)
        {
            error(rangeOf(pattern.variant), "a case that names its data must stand alone").help("write one case for each value");
        }
        checkPattern(pattern, arm, state, subject, cases, bindings);
    }
    branch.cases = program.arena.copy(cases);
    branch.bindings = program.arena.copy(bindings);
    if (arm.guard != nullptr)
    {
        checkGuard(arm, branch, scope);
    }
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

void Checker::checkGuard(const SwitchArm& arm, SwitchBranch& branch, size_t scope)
{
    const std::vector<Local*> own(body.locals.begin() + static_cast<ptrdiff_t>(scope), body.locals.end());
    std::vector<SwitchBinding> bindings(branch.bindings.begin(), branch.bindings.end());
    for (SwitchBinding& binding : bindings)
    {
        Local* const copy = program.arena.create<Local>(*binding.local);
        copy->isMutable = false;
        copy->isOfGuard = true;
        if (binding.byPointer)
        {
            copy->type = copy->type->isError() ? copy->type : types.pointer(copy->type->element, false);
        }
        else
        {
            copy->isAlias = !copy->type->isError() && !isCopyable(copy->type);
        }
        std::ranges::replace(body.locals, binding.local, copy);
        binding.local = copy;
    }
    allowNames(arm.guard);
    branch.guard = checkCondition(arm.guard);
    branch.guardBindings = program.arena.copy(bindings);
    body.present = unite(body.present, factsOf(branch.guard).whenTrue);
    // The names that the condition has given stay, after those of the case.
    std::ranges::copy(own, body.locals.begin() + static_cast<ptrdiff_t>(scope));
}

SourceRange Checker::patternRange(const Pattern& pattern, const SwitchArm& arm) const
{
    return pattern.low != nullptr ? rangeOf(pattern.low) : pattern.variant ? rangeOf(pattern.variant) : rangeOf(arm.body);
}

/// Whether all patterns inside of this one ask for a variant that exists, and name all of its data.
static bool namesAll(const Pattern& pattern, const Variant& variant)
{
    if (pattern.bindings.empty())
    {
        return true;
    }
    if (pattern.bindings.size() != variant.payload.size())
    {
        return false;
    }
    for (size_t i = 0; i < variant.payload.size(); ++i)
    {
        const Pattern* const inner = pattern.bindings[i].inner;
        const Type* const type = variant.payload[i]->is(TypeKind::Pointer) ? variant.payload[i]->element : variant.payload[i];
        if (inner == nullptr)
        {
            continue;
        }
        if (!type->is(TypeKind::Enum))
        {
            return false;
        }
        const auto found = std::ranges::find(type->enumeration->variants, inner->variant.text, &Variant::name);
        if (found == type->enumeration->variants.end() || !namesAll(*inner, *found))
        {
            return false;
        }
    }
    return true;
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
        const size_t errorCount = errorsFound;
        std::vector<SwitchPart> parts;
        bindData(pattern, index, state, subject, {.type = type}, parts, bindings);
        if (index >= 0)
        {
            if (looksInside(pattern) && (errorsFound != errorCount || !namesAll(pattern, type->enumeration->variants[static_cast<size_t>(index)])))
            { // Nobody knows what it takes, so nothing more is said about the cases.
                state.isBroken = true;
                cases.push_back({});
            }
            else
            {
                addVariant(static_cast<size_t>(index), range, state, cases, looksInside(pattern) ? &pattern : nullptr);
            }
            cases.back().parts = program.arena.copy(parts);
        }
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
        else if (!state.isGuarded)
        {
            state.texts.push_back(low->text);
        }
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
        addVariant(static_cast<size_t>(low->index), range, state, cases, nullptr);
        return;
    }
    if (*low->integer > *high->integer)
    {
        error(range, "this range is empty").help("write the smaller number first");
        return;
    }
    if (state.isGuarded ? state.coverage.isCovered(widened(*low->integer), widened(*high->integer))
                        : !state.coverage.add(widened(*low->integer), widened(*high->integer)))
    {
        error(range, "this case can never match, because earlier ones already cover it").help("remove it").explain("unreachable-case");
    }
    cases.push_back({low->integer, high->integer, nullptr});
}

void Checker::addVariant(size_t index, SourceRange range, SwitchState& state, std::vector<SwitchCase>& cases, const Pattern* narrow)
{
    if (state.variants[index] || (narrow != nullptr && !isUseful(state, index, narrow)))
    {
        const bool isOne = std::ranges::count(state.narrow, index, [](const auto& each) { return each.first; }) < 2;
        error(range, "this case can never match, because {}", isOne ? "an earlier one already does" : "earlier ones already cover it")
            .help("remove it")
            .explain("unreachable-case");
    }
    if (state.isGuarded)
    {
        state.guarded.push_back(index);
    }
    else if (narrow != nullptr)
    {
        state.narrow.emplace_back(index, narrow);
        state.variants[index] = state.variants[index] || !isUseful(state, index, nullptr);
    }
    else
    {
        state.variants[index] = true;
    }
    const APSInt* value = state.type->enumeration->variants[index].value;
    cases.push_back({value, value, nullptr});
}

bool Checker::isUseful(const SwitchState& state, size_t index, const Pattern* pattern)
{
    const List<const Type*> payload = state.type->enumeration->variants[index].payload;
    const auto rowOf = [&](const Pattern* from)
    {
        PatternRow row(payload.size());
        if (from != nullptr)
        {
            std::ranges::transform(from->bindings, row.begin(), &Binding::inner);
        }
        return row;
    };
    std::vector<PatternRow> others;
    for (const auto& [variant, earlier] : state.narrow)
    {
        if (variant == index)
        {
            others.push_back(rowOf(earlier));
        }
    }
    int64_t budget = 100'000;
    return isUseful({payload.begin(), payload.end()}, others, rowOf(pattern), budget);
}

bool Checker::isUseful(
    const std::vector<const Type*>& columns, const std::vector<PatternRow>& others, const PatternRow& row, int64_t& budget)
{
    budget -= static_cast<int64_t>(others.size() + 1);
    if (budget <= 0 || others.empty())
    {
        return true;
    }
    if (columns.empty())
    {
        return false;
    }
    std::vector<const Type*> rest(columns.begin(), columns.end() - 1);
    const Pattern* const own = row.back();
    if (own == nullptr && std::ranges::all_of(others, [](const PatternRow& other) { return other.back() == nullptr; }))
    {
        // Nobody looks at the last one.
        std::vector<PatternRow> shorter = others;
        std::ranges::for_each(shorter, [](PatternRow& other) { other.pop_back(); });
        return isUseful(rest, shorter, {row.begin(), row.end() - 1}, budget);
    }
    // One variant after the other, whose data takes the place of the last one.
    const Type* const type = columns.back()->is(TypeKind::Pointer) ? columns.back()->element : columns.back();
    for (const Variant& variant : type->enumeration->variants)
    {
        const auto within = [&](const PatternRow& from) -> std::optional<PatternRow>
        {
            const Pattern* const last = from.back();
            if (last != nullptr && last->variant.text != variant.name)
            {
                return std::nullopt;
            }
            PatternRow result(from.begin(), from.end() - 1);
            for (size_t i = 0; i < variant.payload.size(); ++i)
            {
                result.push_back(last != nullptr && i < last->bindings.size() ? last->bindings[i].inner : nullptr);
            }
            return result;
        };
        const std::optional<PatternRow> inner = within(row);
        if (!inner)
        {
            continue;
        }
        std::vector<PatternRow> left;
        for (const PatternRow& other : others)
        {
            if (std::optional<PatternRow> same = within(other))
            {
                left.push_back(std::move(*same));
            }
        }
        std::vector<const Type*> types = rest;
        types.insert(types.end(), variant.payload.begin(), variant.payload.end());
        if (isUseful(types, left, *inner, budget))
        {
            return true;
        }
    }
    return false;
}

void Checker::checkInner(const Pattern& pattern, const Type* type, SwitchPart part, SwitchState& state, Expr* subject,
    const PatternPlace& place, std::vector<SwitchPart>& parts, std::vector<SwitchBinding>& bindings)
{
    const SourceRange range = rangeOf(pattern.variant);
    PatternPlace inner = place;
    inner.type = type;
    if (type->is(TypeKind::Pointer) && type->element->is(TypeKind::Enum) && !type->isRaw())
    {
        part.isBehindPointer = true;
        inner.type = type->element;
        inner.isBorrowed |= !type->isOwned();
        inner.isReadOnly |= !type->isOwned() && !type->isMutable;
    }
    int index = -1;
    if (isSuggested(pattern.variant))
    {
        suggestVariants(inner.type);
    }
    if (inner.type->is(TypeKind::Enum) && pattern.variant)
    {
        resolveEnum(*inner.type->enumeration);
        index = findVariant(*inner.type->enumeration, pattern.variant);
    }
    else if (!type->isError() && pattern.variant)
    {
        errorWithHint(range, std::format("'.{}' is a value of an enum, but this data is {}", pattern.variant.text, quoted(type)),
            type->is(TypeKind::Optional) ? "it may be null: give it a name, and look at it in the condition, as in 'if (val inner = name)'"
                : type->isRaw()          ? "give it a name, and look through the raw pointer in the body, with 'unsafe'"
                                         : "give it a name, or '_' if it is not needed")
            .explain("missing-case");
    }
    if (index >= 0)
    {
        part.type = inner.type;
        part.tag = inner.type->enumeration->variants[static_cast<size_t>(index)].value;
        parts.push_back(part);
        inner.part = static_cast<uint32_t>(parts.size());
    }
    bindData(pattern, index, state, subject, inner, parts, bindings);
}

void Checker::bindData(const Pattern& pattern, int index, SwitchState& state, Expr* subject, const PatternPlace& place,
    std::vector<SwitchPart>& parts, std::vector<SwitchBinding>& bindings)
{
    const List<const Type*> payload =
        index >= 0 ? place.type->enumeration->variants[static_cast<size_t>(index)].payload : List<const Type*>();
    if (index >= 0 && !pattern.bindings.empty() && pattern.bindings.size() != payload.size())
    {
        error(rangeOf(pattern.variant), "'{}' holds {} value{}, but {} {} named here", pattern.variant.text, payload.size(),
            payload.size() == 1 ? "" : "s", pattern.bindings.size(), pattern.bindings.size() == 1 ? "is" : "are")
            .help("write one name for each value, or '_' for one that is not needed")
            .explain("missing-case");
        index = -1;
    }
    for (size_t i = 0; i < pattern.bindings.size(); ++i)
    {
        const Binding& binding = pattern.bindings[i];
        if (binding.inner != nullptr)
        {
            checkInner(*binding.inner, index >= 0 ? payload[i] : types.error,
                {.around = place.part, .variant = static_cast<uint32_t>(index), .index = static_cast<uint32_t>(i)}, state, subject, place, parts,
                bindings);
            continue;
        }
        const bool isChange = binding.kind == BindingKind::Change;
        const bool byPointer = binding.kind != BindingKind::Value && !isChange;
        const bool isMutable = binding.kind == BindingKind::MutablePointer;
        const Type* type = index >= 0 ? payload[i] : types.error;
        if (place.isReadOnly && index >= 0 && (isMutable || (isChange && !state.isTaken)))
        {
            error(rangeOf(binding.name), "'{}' cannot change, because it is reached through a read-only pointer", binding.name.text)
                .help("remove 'var'")
                .explain("immutable");
            type = types.error;
        }
        else if (place.isBorrowed && !isPlace(subject) && !byPointer && index >= 0 && binding.name.text != "_" && !isCopyable(type) && !type->isError())
        {
            error(rangeOf(binding.name), "'{}' would move something that has another owner", binding.name.text)
                .help("give the pointer a name instead, and look at what it points to in the body")
                .note("a pointer that does not own its value leads to this data")
                .explain("moved-value");
            type = types.error;
        }
        if (byPointer && index >= 0 && !type->isError())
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
        if (isChange && index >= 0 && !type->isError() && !state.isTaken && !requireMutable(subject, "change"))
        {
            type = types.error;
        }
        Local* local = declareLocal(binding.name, type, isChange);
        local->isAlias = (isChange && !state.isTaken) || (!byPointer && isPlace(subject) && !type->isError() && !isCopyable(type));
        local->isOfCase = true;
        if (index >= 0 && binding.name.text != "_")
        {
            bindings.push_back({local, static_cast<uint32_t>(index), static_cast<uint32_t>(i), byPointer, place.part});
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
    if (type->isError() || state.isBroken)
    {
        return;
    }
    const SourceRange word{range.begin, range.begin + 6}; // `switch`
    if (type->is(TypeKind::Enum))
    {
        std::string names;
        std::vector<std::string> missing;
        size_t count = 0;
        bool isNarrow = false;
        bool isGuarded = false;
        for (size_t i = 0; i < state.variants.size(); ++i)
        {
            if (state.variants[i])
            {
                continue;
            }
            const Variant& variant = type->enumeration->variants[i];
            isNarrow |= std::ranges::contains(state.narrow, i, [](const auto& each) { return each.first; });
            isGuarded |= std::ranges::contains(state.guarded, i);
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
            Report report = errorWithHint(word,
                std::format("this 'switch' {} {}{}", isNarrow || isGuarded ? "does not handle every" : "has no case for", names,
                    count > 3 ? " and more" : ""),
                "add a case for each, or 'else => ...' for all others");
            if (isGuarded)
            {
                report.note("a case with a condition does not count, because the condition may not hold");
            }
            else if (isNarrow)
            {
                report.note("some of its data matches none of the patterns");
            }
            report.explain("missing-case");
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
