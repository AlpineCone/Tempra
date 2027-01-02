#include "semantic/Checker.h"

#include "semantic/Registers.h"
#include "syntax/Walk.h"

#include <algorithm>
#include <format>
#include <ranges>
#include <utility>

namespace tempra
{

std::optional<PlacePath> Checker::pathOf(const Expr* place)
{
    PlacePath path;
    for (;; place = place->a)
    {
        switch (place->kind)
        {
        case ExprKind::Local: path.root = place->local; return path;
        case ExprKind::Field: path.steps.push_back(place->index); break;
        case ExprKind::Dereference:
            if (place->a->type->isRaw())
            {
                return std::nullopt; // Anybody may change what is there.
            }
            path.steps.push_back(PlacePath::followed);
            break;
        case ExprKind::Convert:
            if (place->conversion != Conversion::Unwrap)
            {
                return std::nullopt;
            }
            break;
        default: return std::nullopt;
        }
    }
}

void Checker::forget(const Expr* place, bool isInside)
{
    // What was changed, or something around it that has a path.
    PlacePath changed;
    for (;; place = place->a)
    {
        if (place->kind == ExprKind::Local)
        {
            changed.root = place->local;
            break;
        }
        if (place->a == nullptr)
        {
            return;
        }
        if (place->kind == ExprKind::Field && !place->a->type->structure->fields[place->index].isShared)
        {
            changed.steps.push_back(place->index);
        }
        else if (place->kind == ExprKind::Dereference && !place->a->type->isRaw())
        {
            changed.steps.push_back(PlacePath::followed);
        }
        else if (place->kind != ExprKind::Convert || place->conversion != Conversion::Unwrap)
        {
            changed.steps.clear();
            isInside = false;
        }
    }
    std::erase_if(body.present,
        [&](const PlacePath& known)
        {
            // What is around it is still there, and so is what is next to it.
            return known.root == changed.root && known.steps.size() >= changed.steps.size() + (isInside ? 1 : 0) &&
                std::equal(changed.steps.rbegin(), changed.steps.rend(), known.steps.rbegin());
        });
}

/// The names of the fields that lead to a place, from the first one to the last one.
static std::vector<std::string_view> namesOf(const PlacePath& path)
{
    std::vector<std::string_view> names;
    const Type* type = path.root->type;
    for (const uint64_t step : path.steps | std::views::reverse)
    {
        while (type->is(TypeKind::Optional) || (type->is(TypeKind::Pointer) && step != PlacePath::followed))
        {
            type = type->element;
        }
        if (step == PlacePath::followed)
        {
            type = type->element;
            continue;
        }
        const Field& field = type->structure->fields[step];
        names.push_back(field.isShared ? std::string_view() : field.name);
        type = field.type;
    }
    return names;
}

void Checker::forgetChanged(const Node* node)
{
    const auto drop = [&](const Node* place)
    {
        std::vector<std::string_view> names; // The last one comes first.
        for (;;)
        {
            if (const auto* member = as<MemberExpr>(place))
            {
                names.push_back(member->name.text);
                place = member->base;
            }
            else if (const auto* index = as<IndexExpr>(place))
            {
                names.clear();
                place = index->base;
            }
            else if (const auto* unary = as<UnaryExpr>(place))
            {
                names.clear();
                place = unary->operand;
            }
            else
            {
                break;
            }
        }
        const auto* name = as<NameExpr>(place);
        // A field can be written with or without 'this'.
        const bool isThis = as<ThisExpr>(place) != nullptr || (name != nullptr && findLocal(name->name.text) == nullptr);
        if (isThis && name != nullptr)
        {
            names.push_back(name->name.text);
        }
        std::erase_if(body.present,
            [&](const PlacePath& known)
            {
                if (known.root->isThis ? !isThis : isThis || name == nullptr || known.root->name != name->name.text)
                {
                    return false;
                }
                // What is around the place is still there, and so is what is next to it. A part of a
                // union has no name, because it changes with the others.
                const std::vector<std::string_view> path = namesOf(known);
                for (size_t i = 0; i < std::min(path.size(), names.size()); ++i)
                {
                    if (!path[i].empty() && path[i] != names[names.size() - 1 - i])
                    {
                        return false;
                    }
                }
                return path.size() >= names.size() || std::ranges::contains(path, std::string_view());
            });
    };
    if (const auto* assign = as<AssignStmt>(node))
    {
        drop(assign->target);
    }
    else if (const auto* argument = as<VarArgument>(node))
    {
        drop(argument->value);
    }
    else if (const auto* unary = as<UnaryExpr>(node); unary != nullptr && unary->op == UnaryOperator::MutableAddress)
    {
        drop(unary->operand);
    }
    else if (const auto* call = as<CallExpr>(node))
    {
        // The method may be one that changes the value.
        if (const auto* member = as<MemberExpr>(call->callee))
        {
            drop(member->base);
        }
        else if (const auto* name = as<NameExpr>(call->callee); name != nullptr && findLocal(name->name.text) == nullptr)
        {
            std::erase_if(body.present, [](const PlacePath& known) { return known.root->isThis; });
        }
    }
    forEachChild(node, [&](const Node* child) { forgetChanged(child); });
}

Checker::Facts Checker::unite(Facts a, const Facts& b)
{
    for (const PlacePath& place : b)
    {
        if (!std::ranges::contains(a, place))
        {
            a.push_back(place);
        }
    }
    return a;
}

Checker::Facts Checker::common(const Facts& a, const Facts& b)
{
    Facts result;
    std::ranges::copy_if(a, std::back_inserter(result), [&](const PlacePath& place) { return std::ranges::contains(b, place); });
    return result;
}

Checker::ConditionFacts Checker::factsOf(const Expr* condition)
{
    switch (condition->kind)
    {
    case ExprKind::Unary:
    {
        ConditionFacts facts = factsOf(condition->a);
        std::swap(facts.whenTrue, facts.whenFalse);
        return facts;
    }
    case ExprKind::And:
    {
        const ConditionFacts a = factsOf(condition->a);
        const ConditionFacts b = factsOf(condition->b);
        return {unite(a.whenTrue, b.whenTrue), common(a.whenFalse, b.whenFalse)};
    }
    case ExprKind::Or:
    {
        const ConditionFacts a = factsOf(condition->a);
        const ConditionFacts b = factsOf(condition->b);
        return {common(a.whenTrue, b.whenTrue), unite(a.whenFalse, b.whenFalse)};
    }
    case ExprKind::Binary:
    {
        const Expr* value = condition->b->kind == ExprKind::Null ? condition->a
            : condition->a->kind == ExprKind::Null               ? condition->b
                                                                 : nullptr;
        const std::optional<PlacePath> place = value != nullptr ? pathOf(value) : std::nullopt;
        if (!place)
        {
            return {};
        }
        if (condition->binary == BinaryOperator::NotEqual)
        {
            return {{*place}, {}};
        }
        if (condition->binary == BinaryOperator::Equal)
        {
            return {{}, {*place}};
        }
        return {};
    }
    default: return {};
    }
}

void Checker::joinBranches(bool firstReachable, const Facts& first)
{
    if (!body.isReachable)
    {
        body.present = first;
    }
    else if (firstReachable)
    {
        body.present = common(first, body.present);
    }
    body.isReachable |= firstReachable;
}

Local* Checker::findLocal(std::string_view name) const
{
    for (size_t i = body.locals.size(); i-- > 0;)
    {
        if (body.locals[i]->name == name)
        {
            return body.locals[i];
        }
    }
    return nullptr;
}

Local* Checker::declareLocal(const Name& name, const Type* type, bool isMutable)
{
    Local* local = program.arena.create<Local>();
    local->name = name.text;
    local->range = name ? rangeOf(name) : SourceRange{};
    local->type = type;
    local->isMutable = isMutable;
    if (!name || name.text == "_")
    {
        return local;
    }
    if (findLocal(name.text) != nullptr)
    {
        const Local& other = *findLocal(name.text);
        pointTo(error(rangeOf(name), "'{}' is already declared in this function", name.text)
                    .help("choose another name{}",
                        other.isMutable ? std::format(", or write '{} = ...' to change the variable that exists", name.text) : "")
                    .explain("duplicate-name"),
            module, other.range, "it is declared here first");
    }
    else if (isMember(name.text))
    {
        error(rangeOf(name), "'{}' already has a member named '{}'", currentType->name, name.text)
            .help("choose another name")
            .explain("duplicate-name");
    }
    else if (findArgument(name.text) != nullptr)
    {
        error(rangeOf(name), "'{}' is already the name of a generic parameter", name.text)
            .help("choose another name")
            .explain("duplicate-name");
    }
    else if (types.find(name.text) != nullptr)
    {
        error(rangeOf(name), "'{}' is the name of a built-in type", name.text).help("choose another name");
    }
    body.locals.push_back(local);
    noteLocal(local->range, *local);
    if (set.warnings != WarningLevel::None && !name.text.contains('#') && isWatched(*module))
    {
        namedLocals.insert_or_assign({module, local->range.begin}, NamedLocal{.local = local, .cleansUp = cleansUp(type)});
    }
    return local;
}

const Stmt* Checker::findOther(const Stmt* stmt)
{
    if (stmt == nullptr)
    {
        return nullptr; // Reported already.
    }
    if (stmt->kind == StmtKind::Block || stmt->kind == StmtKind::Group)
    {
        for (const Stmt* inner : stmt->statements)
        {
            if (const Stmt* other = findOther(inner))
            {
                return other;
            }
        }
        return nullptr;
    }
    const bool isPlain = stmt->kind == StmtKind::Asm &&
        std::ranges::all_of(stmt->operands, [](const AssemblyOperand& each) { return each.value == nullptr; });
    return isPlain ? nullptr : stmt;
}

void Checker::checkBody(Function& function)
{
    std::optional<Loud> loud;
    if (!lambdaContexts.contains(&function))
    {
        loud.emplace(*this);
    }
    if (function.check != State::New || function.isTemplate || function.isRequirement || function.declaration->body == nullptr)
    {
        return;
    }
    resolveSignature(function);
    if (function.signature != State::Done)
    {
        return;
    }
    function.check = State::Busy;
    // This may happen in the middle of another body, which `visit` keeps.
    const Visit visit(*this, function.module, typeAround(function), &function.arguments);
    enterLambdaContext(function);
    const Node* const outerCalled = std::exchange(calledNode, nullptr);
    ++bodyDepth;
    body.function = &function;
    body.buildsType = function.success != nullptr && function.success->is(TypeKind::Type);
    if (function.self != nullptr)
    {
        body.locals.push_back(function.self);
    }
    for (Local* parameter : function.parameters)
    {
        if (parameter->name != "_")
        {
            body.locals.push_back(parameter);
        }
    }
    const size_t errorCount = errorsFound;
    const size_t unknownCount = unknownsFound;
    checkDelegation(function);
    const Node* const code = writtenBody(function);
    const auto* block = as<Block>(code);
    function.body = block != nullptr ? checkBlock(*block) : checkShortBody(function, code);
    const bool isKnown = unknownsFound == unknownCount;
    function.isUncertain = body.isUncertain || !isKnown;
    const SourceRange name = rangeOf(function.declaration->name);
    if (function.success == nullptr)
    {
        // A short function without any 'return'.
        function.result = function.success = types.voidType;
    }
    const Type* success = function.success;
    if (function.isNaked)
    {
        if (const Stmt* stmt = findOther(function.body))
        {
            error(stmt->range, "a function with '@naked' can contain only assembly without values")
                .note("nothing prepares the stack for more");
        }
    }
    else if (body.isReachable && !body.isUncertain && !success->isError())
    {
        if (success->is(TypeKind::Never))
        {
            error(name, "{} is declared as 'never', but its end can be reached", described(function))
                .help("end it with 'panic(...)' or an endless loop, or change the result to 'void'")
                .explain("missing-return");
        }
        else if (!success->is(TypeKind::Void))
        {
            error(name, "{} must return {} on every path", described(function), quoted(success))
                .help("add a 'return' at the end, or in the branch that lacks one")
                .explain("missing-return");
        }
    }
    if (function.infersErrors)
    {
        function.result = types.result(success, errorSet(function.errors));
    }
    if (function.type == nullptr)
    {
        function.type = typeOf(function);
    }
    function.isBroken = errorsFound != errorCount;
    function.check = State::Done;
    --bodyDepth;
    calledNode = outerCalled;
}

const Type* Checker::typeOf(const Function& function)
{
    std::vector<const Type*> parameters;
    std::vector<PassMode> modes;
    for (const Local* parameter : function.parameters)
    {
        parameters.push_back(parameter->type);
        modes.push_back(parameter->mode);
    }
    return types.function(function.result, parameters, modes);
}

Stmt* Checker::checkShortBody(Function& function, const Node* node)
{
    const SourceRange range = rangeOf(node);
    Stmt* stmt = makeStmt(StmtKind::Block, range);
    Stmt* inner = nullptr;
    if (const auto* jump = as<JumpExpr>(node))
    {
        inner = checkJump(*jump);
    }
    else if (const auto* assignment = as<AssignStmt>(node))
    {
        if (!function.success->is(TypeKind::Void) && !function.success->isError())
        {
            error(range, "{} must return {}, and an assignment gives no value", described(function), quoted(function.success))
                .help("write the value after '=>', or change the result to 'void'")
                .explain("missing-return");
        }
        inner = checkAssign(*assignment);
        body.isReachable = function.success->is(TypeKind::Void);
    }
    else
    {
        Expr* value = checkValue(node, function.success);
        if (function.success == nullptr)
        {
            // The result of a short function is what its body gives.
            value = settle(value);
            if (value->kind == ExprKind::Null)
            {
                error(value->range, "the type of 'null' cannot be inferred here")
                    .help("write the type, as in '?int32'")
                    .explain("cannot-infer");
                value = errorExpr(value->range);
            }
            function.success = value->type;
            function.result = value->type;
        }
        inner = returnValue(value, range);
        body.isReachable = false;
    }
    stmt->statements = inner != nullptr ? program.arena.copy(std::vector<Stmt*>{inner}) : List<Stmt*>();
    return stmt;
}

void Checker::checkDelegation(Function& function)
{
    const Delegation& delegation = function.declaration->delegation;
    if (function.kind != FunctionKind::Constructor || !function.owner->type->is(TypeKind::Struct))
    {
        return;
    }
    StructInfo& info = *function.owner->type->structure;
    const bool isOwn = as<ThisExpr>(delegation.target) != nullptr;
    if (!isOwn && info.base == nullptr)
    {
        if (delegation.target != nullptr)
        {
            error(rangeOf(delegation.target), "'{}' has no base class", info.name).help("remove ': base(...)'").explain("constructor");
        }
        return;
    }
    StructInfo& target = isOwn ? info : *info.base;
    resolveStruct(target);
    CallExpr call;
    call.firstToken = delegation.target != nullptr ? delegation.target->firstToken : function.declaration->name.token;
    call.endToken = delegation.target != nullptr ? function.declaration->body->firstToken : call.firstToken + 1;
    call.arguments = delegation.arguments;
    // Fields of this class cannot be used yet, which the check of the graph finds.
    Expr* made = construct(target, *program.arena.create<CallExpr>(call), rangeOf(&call));
    if (made->type->is(TypeKind::Result))
    {
        if (!canFail(made->range, "try") || !passError(made->type->failure, made->range))
        {
            return;
        }
    }
    function.delegation = made->kind == ExprKind::Error ? nullptr : made;
}

Stmt* Checker::checkBlock(const Block& block)
{
    Stmt* stmt = makeStmt(StmtKind::Block, rangeOf(&block));
    const size_t scope = body.locals.size();
    std::vector<Stmt*> statements;
    for (const Node* node : block.statements)
    {
        if (body.isReachable)
        {
            body.isCutOff = false;
        }
        else if (body.isCutOff)
        {
            break;
        }
        if (!body.isReachable && !body.reportedUnreachable && node->kind != NodeKind::ErrorNode)
        {
            error(rangeOf(node), "this code can never run")
                .help("remove it, or move it above the statement that leaves")
                .explain("unreachable-code");
            body.reportedUnreachable = true;
        }
        if (Stmt* statement = checkStatement(node))
        {
            statements.push_back(statement);
        }
    }
    body.locals.resize(scope);
    stmt->statements = program.arena.copy(statements);
    return stmt;
}

Stmt* Checker::checkStatement(const Node* node)
{
    const SourceRange range = rangeOf(node);
    switch (node->kind)
    {
    case NodeKind::ErrorNode: ++errorsFound; return nullptr;
    case NodeKind::Block: return checkBlock(*as<Block>(node));
    case NodeKind::LocalStmt: return checkLocal(*as<LocalStmt>(node));
    case NodeKind::TakeApartStmt: return checkTakeApart(*as<TakeApartStmt>(node));
    case NodeKind::UnpackStmt: return checkUnpack(*as<UnpackStmt>(node));
    case NodeKind::AssignStmt: return checkAssign(*as<AssignStmt>(node));
    case NodeKind::CallStmt: return checkCallStatement(*as<CallStmt>(node));
    case NodeKind::JumpExpr: return checkJump(*as<JumpExpr>(node));
    case NodeKind::IfStmt: return checkIf(*as<IfStmt>(node));
    case NodeKind::WhileStmt: return checkWhile(*as<WhileStmt>(node));
    case NodeKind::ForStmt: return checkFor(*as<ForStmt>(node));
    case NodeKind::DeferStmt:
    {
        const auto& defer = *as<DeferStmt>(node);
        if (defer.onErrorOnly && !body.function->isFallible)
        {
            errorWithHint(range, std::format("'{}' cannot fail, so this never runs", body.function->name),
                "write 'defer', which runs whenever the block ends")
                .explain("cannot-fail");
        }
        Stmt* stmt = makeStmt(StmtKind::Defer, range);
        stmt->onErrorOnly = defer.onErrorOnly;
        const int outer = std::exchange(body.deferLoops, static_cast<int>(body.loops.size()));
        const Facts before = body.present;
        const size_t errorCount = errorsFound;
        stmt->body = checkStatement(defer.body);
        if (!body.isReachable)
        {
            // A jump out of it was reported already.
            if (errorsFound == errorCount)
            {
                error(range, "a 'defer' must reach its end").help("remove what leaves it, such as an endless loop");
            }
            body.isReachable = true;
        }
        body.present = before;
        body.deferLoops = outer;
        return stmt->body != nullptr ? stmt : nullptr;
    }
    case NodeKind::UnsafeStmt:
    {
        const Node* inner = as<UnsafeStmt>(node)->body;
        if (inner->kind != NodeKind::Block)
        {
            const bool outer = std::exchange(body.inUnsafe, true);
            Stmt* stmt = checkAssembly(*as<AsmStmt>(inner));
            body.inUnsafe = outer;
            return stmt;
        }
        const bool outer = std::exchange(body.inUnsafe, true);
        Stmt* stmt = checkBlock(*as<Block>(inner));
        body.inUnsafe = outer;
        return stmt;
    }
    case NodeKind::SwitchExpr:
    {
        Stmt* stmt = makeStmt(StmtKind::Expr, range);
        stmt->value = checkSwitch(*as<SwitchExpr>(node), nullptr, true);
        if (stmt->value->type->is(TypeKind::Never))
        {
            body.isReachable = false;
        }
        return stmt;
    }
    case NodeKind::AsmStmt: return checkAssembly(*as<AsmStmt>(node));
    case NodeKind::DiscardStmt: return checkDiscard(range);
    default: return checkComptime(*as<ComptimeStmt>(node));
    }
}

Stmt* Checker::checkDiscard(SourceRange range)
{
    const Function* function = body.function;
    const bool isGood = function != nullptr && function->self != nullptr && function->self->mode == PassMode::Take &&
        function->owner->type->is(TypeKind::Struct) && function->owner->destructor != nullptr;
    if (!isGood)
    {
        errorWithHint(range, "'discard this;' has no meaning here", "remove it")
            .note("it belongs in a method that ends with 'own', of a type with a destructor, and leaves that destructor out")
            .explain("destructor");
        return nullptr;
    }
    if (function->owner->type->structure->isOpen)
    {
        errorWithHint(range, "the destructor of an open class cannot be left out", "declare the class without 'open'")
            .note("the object may be one of a class that derives from it")
            .explain("destructor");
        return nullptr;
    }
    return makeStmt(StmtKind::Discard, range);
}

Stmt* Checker::checkComptime(const ComptimeStmt& node)
{
    const SourceRange range = rangeOf(&node);
    if (const auto* block = as<Block>(node.body))
    {
        runBlock(*block);
        return nullptr;
    }
    if (const auto* local = as<LocalStmt>(node.body))
    {
        if (local->isMutable)
        {
            errorWithHint(range, "a compile-time variable cannot change", "write 'comptime val'").explain("compile-time");
        }
        const Type* wanted = local->type != nullptr ? resolveValueType(local->type, "a variable is") : nullptr;
        if (local->value == nullptr)
        {
            errorWithHint(range, "a compile-time variable needs a value", std::format("write 'comptime val {} = ...;'", local->name.text))
                .explain("compile-time");
            declareLocal(local->name, types.error, false);
            return nullptr;
        }
        Expr* value = checkConstant(local->value, wanted, "this value", true);
        if (value->type->is(TypeKind::Void) || value->type->is(TypeKind::Never))
        {
            error(value->range, "this gives no value").help("use a function that returns something");
            value = errorExpr(value->range);
        }
        else if (value->kind == ExprKind::Null && wanted == nullptr)
        {
            error(value->range, "the type of 'null' cannot be inferred here")
                .help("write the type, as in '?int32'")
                .explain("cannot-infer");
            value = errorExpr(value->range);
        }
        Local* made = declareLocal(local->name, value->type, false);
        made->constant = makeGlobal(local->name.text, value);
        return nullptr;
    }
    if (const auto* choice = as<IfStmt>(node.body))
    {
        return checkComptimeIf(*choice);
    }
    if (const auto* loop = as<ForStmt>(node.body))
    {
        return checkComptimeFor(*loop);
    }
    errorWithHint(range, "a loop at compile time is written 'comptime for'", "put other loops into a function, and call it with 'comptime'")
        .explain("compile-time");
    return nullptr;
}

Stmt* Checker::checkComptimeFor(const ForStmt& node)
{
    const SourceRange range = rangeOf(&node);
    std::vector<Expr*> elements;
    if (!node.names.empty())
    {
        errorWithHint(rangeOf(node.names.front()), "a compile-time loop gives one name to each element",
            "write 'comptime for (item in items)', and read its fields in the body")
            .explain("compile-time");
        return nullptr;
    }
    if (node.item.kind != BindingKind::Value)
    {
        error(rangeOf(node.item.name), "an element of a compile-time loop has no address")
            .help("remove '*'")
            .note("the elements are constants");
    }
    if (!listElements(node, elements))
    {
        return nullptr;
    }
    uint64_t step = 1;
    if (node.step != nullptr)
    {
        const Expr* const wanted = checkConstant(node.step, types.usize, "the step of this loop");
        if (wanted->kind != ExprKind::Integer)
        {
            return nullptr;
        }
        step = wanted->integer->getLimitedValue();
        if (step == 0)
        {
            error(wanted->range, "a step must be greater than 0").explain("for-loop");
            return nullptr;
        }
    }
    std::vector<size_t> order;
    for (size_t i = 0; i < elements.size(); i += static_cast<size_t>(std::min<uint64_t>(step, elements.size())))
    {
        order.push_back(i);
    }
    if (node.isReversed)
    {
        std::ranges::reverse(order);
    }
    std::vector<Stmt*> rounds;
    const size_t scope = body.locals.size();
    const Facts before = body.present;
    body.loops.push_back({nullptr, node.label.text, false, {}});
    for (const size_t i : order)
    {
        if (body.isCutOff)
        {
            break;
        }
        if (node.index)
        {
            declareConstant(node.index, typedInteger(APSInt(APInt(64, i), true), types.usize, range));
        }
        declareConstant(node.item.name, elements[i]);
        rounds.push_back(checkBlock(*node.body));
        body.locals.resize(scope);
        body.isCutOff = !body.isReachable;
    }
    body.loops.pop_back();
    body.present = before;
    Stmt* stmt = makeStmt(StmtKind::Block, range);
    stmt->statements = program.arena.copy(rounds);
    return stmt;
}

void Checker::declareConstant(const Name& name, Expr* value)
{
    declareLocal(name, value->type, false)->constant = makeGlobal(name.text, value);
}

bool Checker::listElements(const ForStmt& node, std::vector<Expr*>& elements)
{
    constexpr uint64_t most = 10'000;
    const SourceRange range = rangeOf(node.sequence);
    const auto tooMany = [&]
    {
        error(range, "a compile-time loop can have at most {} elements", most)
            .help("use an ordinary loop, or split it")
            .explain("compile-time");
        return false;
    };
    if (node.isRange)
    {
        const Body outer = enterComptime();
        Expr* low = checkValue(node.sequence, nullptr);
        Expr* high = checkValue(node.rangeEnd, nullptr);
        const bool isGood = unify(low, high);
        body = outer;
        low = isGood ? computeConstant(low, node.sequence, "the start of this loop") : low;
        high = isGood ? computeConstant(high, node.rangeEnd, "the end of this loop") : high;
        body.isUncertain |= low->kind == ExprKind::Unknown || high->kind == ExprKind::Unknown;
        if (!isGood || low->kind != ExprKind::Integer || high->kind != ExprKind::Integer)
        {
            return false;
        }
        const APSInt end = widened(*high->integer);
        for (APSInt i = widened(*low->integer); node.isInclusive ? i <= end : i < end; ++i)
        {
            if (elements.size() == most)
            {
                return tooMany();
            }
            elements.push_back(typedInteger(i, low->type, range));
        }
        return true;
    }
    Expr* sequence = checkConstant(node.sequence, nullptr, "what this loop goes over");
    const Type* type = sequence->type;
    if (type->isError())
    {
        return false;
    }
    if (!type->isRow() && !type->is(TypeKind::Slice))
    {
        error(range, "a loop needs a range, an array or a slice, found {}", quoted(type)).explain("for-loop");
        return false;
    }
    if (sequence->kind == ExprKind::Unknown)
    {
        body.isUncertain = true;
        return false;
    }
    Expr* place = make(ExprKind::Global, type, range);
    place->global = makeGlobal("elements", sequence);
    const bool isArray = type->isRow();
    const uint64_t length = isArray             ? type->length
        : sequence->kind == ExprKind::String    ? sequence->text.size()
        : sequence->kind == ExprKind::MakeSlice ? sequence->b->integer->getZExtValue()
                                                : 0;
    if (length > most)
    {
        return tooMany();
    }
    for (uint64_t i = 0; i < length; ++i)
    {
        Expr* element = make(isArray ? ExprKind::Element : ExprKind::SliceElement, type->element, range, place);
        element->b = typedInteger(APSInt(APInt(64, i), true), types.usize, range);
        elements.push_back(computeConstant(element, node.sequence, "an element of this loop"));
    }
    return true;
}

Stmt* Checker::checkComptimeIf(const IfStmt& first)
{
    const Node* node = &first;
    while (const auto* branch = as<IfStmt>(node))
    {
        const Expr* condition = checkConstant(branch->condition, types.boolean, "the condition");
        if (condition->kind == ExprKind::Unknown)
        {
            body.isUncertain = true;
            return nullptr;
        }
        if (condition->kind != ExprKind::Integer)
        {
            return nullptr;
        }
        if (!condition->integer->isZero())
        {
            node = branch->thenBody;
            break;
        }
        node = branch->elseBody;
    }
    if (node == nullptr)
    {
        return nullptr;
    }
    Stmt* stmt = checkBlock(*as<Block>(node));
    body.isCutOff = !body.isReachable;
    return stmt;
}

Stmt* Checker::checkLocal(const LocalStmt& node)
{
    const Type* wanted = node.type != nullptr ? resolveValueType(node.type, "a variable is") : nullptr;
    if (node.value == nullptr)
    {
        // It gets its value later, and only once if it is immutable.
        Stmt* stmt = makeStmt(StmtKind::Local, rangeOf(&node));
        stmt->local = declareLocal(node.name, wanted != nullptr ? wanted : types.error, node.isMutable);
        stmt->local->isLate = true;
        if (wanted == nullptr)
        {
            error(rangeOf(node.name), "the type of '{}' cannot be inferred without a value", node.name.text)
                .help("write its type instead of 'var', or give it a value")
                .explain("cannot-infer");
        }
        return stmt;
    }
    const bool isName = node.value->kind == NodeKind::NameExpr || node.value->kind == NodeKind::MemberExpr;
    const bool isType = body.buildsType && wanted == nullptr && isName && asTypeName(node.value) != nullptr;
    Expr* value = checkValue(node.value, isType ? types.typeType : wanted);
    if (wanted != nullptr)
    {
        value = coerce(value, wanted);
    }
    else
    {
        value = settle(value);
        if (value->kind == ExprKind::Null)
        {
            errorWithHint(value->range, "the type of 'null' cannot be inferred here", "write the type, as in '?int32 name = null;'")
                .explain("cannot-infer");
            value = errorExpr(value->range);
        }
        else if (value->type->is(TypeKind::Void) || value->type->is(TypeKind::Never))
        {
            error(value->range, "this gives no value").help("call it as a statement of its own, or use a function that returns something");
            value = errorExpr(value->range);
        }
    }
    // Declared after its value is checked, so it cannot refer to itself.
    Stmt* stmt = makeStmt(StmtKind::Local, rangeOf(&node));
    stmt->local = declareLocal(node.name, wanted != nullptr ? wanted : value->type, node.isMutable);
    stmt->value = value;
    if (node.name.text == "_")
    {
        errorWithHint(rangeOf(node.name), "'_' cannot be declared", "write '_ = ...;' to discard a value");
    }
    return stmt;
}

Stmt* Checker::checkTakeApart(const TakeApartStmt& node)
{
    const auto declareAll = [&]
    {
        for (const Name& name : node.names)
        {
            declareLocal(name, types.error, node.isMutable);
        }
        return nullptr;
    };
    Expr* value = settle(checkValue(node.value, nullptr));
    const Type* const type = value->type;
    if (type->isError())
    {
        return declareAll();
    }
    if (type->is(TypeKind::Pointer) && type->element->is(TypeKind::Struct) && !type->element->structure->isClass)
    {
        errorWithHint(value->range, std::format("{} is a pointer, and only a struct can be taken apart", quoted(type)),
            std::format("write '*{}' for the value that it points to", program.texts.emplace_back(module->file->text(value->range))))
            .explain("declaration");
        return declareAll();
    }
    if (!type->is(TypeKind::Struct) || type->structure->isClass || type->structure->isUnion || type->structure->isCpp)
    {
        error(value->range, "{} cannot be taken apart", quoted(type))
            .help("{}",
                type->is(TypeKind::Enum) ? "write 'if (value is .Name(data))' for the data of an enum"
                                         : "this is only for structs. Declare each variable in a statement of its own")
            .explain("declaration");
        return declareAll();
    }
    StructInfo& info = *type->structure;
    resolveStruct(info);
    const List<Field> fields = info.fields;
    if (info.destructor != nullptr)
    {
        errorWithHint(value->range, std::format("'{}' has a destructor, so it cannot be taken apart", type->name),
            "read the fields that you need, one by one")
            .explain("destructor");
        return declareAll();
    }
    if (node.names.size() != fields.size())
    {
        std::string names;
        for (const Field& field : fields)
        {
            names += std::format("{}{}", names.empty() ? "" : ", ", field.name);
        }
        Report report = error(value->range, "'{}' has {} field{}, but {} name{} given", type->name, fields.size(),
            fields.size() == 1 ? "" : "s", node.names.size(), node.names.size() == 1 ? " is" : "s are");
        report.explain("declaration");
        fields.empty() ? report.help("remove this statement")
                       : report.help("write a name for each field, as in '({})', and '_' for one that you do not need", names);
        return declareAll();
    }
    bool isGood = true;
    for (size_t i = 0; i < fields.size(); ++i)
    {
        const Name& name = node.names[i];
        if (!name || name.text == "_")
        {
            isGood &= static_cast<bool>(name);
            continue;
        }
        const auto same = std::ranges::find(fields, name.text, &Field::name);
        if (same != fields.end() && same->name != fields[i].name)
        {
            errorWithHint(rangeOf(name), std::format("'{}' would get the field '{}' of '{}' here", name.text, fields[i].name, type->name),
                "write the names in the order of the fields, or choose names that are not those of other fields")
                .explain("declaration");
            isGood = false;
        }
        const size_t before = errorsFound;
        checkAccess(fields[i].access, info, Name{fields[i].name, name.token});
        isGood &= before == errorsFound;
    }
    if (!isGood)
    {
        return declareAll();
    }
    std::vector<Stmt*> statements;
    // What a call has made has to be somewhere while its fields go to the variables.
    if (!isPlace(value) || !pathOf(value))
    {
        statements.push_back(declareHidden(value, false, Name{{}, node.firstToken}));
        value = localValue(statements.back()->local, value->range);
    }
    for (size_t i = 0; i < fields.size(); ++i)
    {
        const Name& name = node.names[i];
        if (name.text == "_")
        {
            continue;
        }
        Expr* field = make(ExprKind::Field, fields[i].type, rangeOf(name), value);
        field->index = i;
        Stmt* stmt = makeStmt(StmtKind::Local, rangeOf(name));
        stmt->local = declareLocal(name, fields[i].type, node.isMutable);
        // What belongs to a list stays there, and the name stands for its place.
        stmt->local->isAlias = value->kind == ExprKind::Local && value->local->isAlias && !isCopyable(fields[i].type);
        stmt->value = field;
        statements.push_back(stmt);
    }
    Stmt* group = makeStmt(StmtKind::Group, rangeOf(&node));
    group->statements = program.arena.copy(statements);
    return group;
}

Stmt* Checker::checkUnpack(const UnpackStmt& node)
{
    const SourceRange range = rangeOf(&node);
    auto* test = program.arena.create<IsExpr>();
    test->firstToken = node.firstToken;
    test->endToken = node.value->endToken;
    test->subject = node.value;
    test->isTaken = node.isTaken;
    test->pattern = node.pattern;
    namingConditions.insert(test);
    const auto scope = static_cast<ptrdiff_t>(body.locals.size());
    Stmt* stmt = makeStmt(StmtKind::Unpack, range);
    stmt->value = checkIs(*test, true);
    // Nothing has these names where the value is another one.
    const std::vector<Local*> names(body.locals.begin() + scope, body.locals.end());
    body.locals.resize(static_cast<size_t>(scope));
    const Facts facts = body.present;
    const bool reachable = body.isReachable;
    if (const auto* block = as<Block>(node.otherwise))
    {
        stmt->elseBody = checkBlock(*block);
    }
    else
    {
        stmt->elseBody = makeStmt(StmtKind::Expr, rangeOf(node.otherwise));
        stmt->elseBody->value = checkValue(node.otherwise, nullptr);
        if (!stmt->elseBody->value->type->is(TypeKind::Never) && !stmt->elseBody->value->type->isError())
        {
            errorWithHint(rangeOf(node.otherwise), "the code after 'else' must leave the function or the loop",
                "write 'return', 'fail', 'break' or 'continue', alone or at the end of a block")
                .note("the names have no data if the value is not '.{}'", node.pattern.variant.text)
                .explain("missing-case");
        }
        body.isReachable = false;
    }
    if (body.isReachable && !body.isUncertain)
    {
        errorWithHint(rangeOf(node.otherwise), "the block after 'else' must leave the function or the loop",
            "end it with 'return', 'fail', 'break' or 'continue'")
            .note("the names have no data if the value is not '.{}'", node.pattern.variant.text)
            .explain("missing-case");
    }
    body.present = facts;
    body.isReachable = reachable;
    body.locals.insert(body.locals.end(), names.begin(), names.end());
    return stmt;
}

const ForStmt& Checker::withOneName(const ForStmt& node)
{
    // `for (point in points) { val (x, y) = point; ... }`
    // A name that is missing has no place.
    const bool isComplete = node.names.front() && node.names.back();
    const uint32_t open = isComplete ? node.names.front().token - 1 : node.firstToken;
    const Name name{program.texts.emplace_back(std::format("element #{}", program.texts.size())), open};
    auto* value = program.arena.create<NameExpr>();
    value->firstToken = open;
    value->endToken = isComplete ? node.names.back().token + 2 : open + 1;
    value->name = name;
    auto* apart = program.arena.create<TakeApartStmt>();
    apart->firstToken = open;
    apart->endToken = value->endToken;
    apart->names = node.names;
    apart->value = value;
    auto* block = program.arena.create<Block>(*node.body);
    std::vector<Node*> statements{apart};
    statements.insert(statements.end(), node.body->statements.begin(), node.body->statements.end());
    block->statements = program.arena.copy(statements);
    auto* loop = program.arena.create<ForStmt>(node);
    loop->item = {.name = name};
    loop->names = {};
    loop->body = block;
    return *loop;
}

Stmt* Checker::checkAssign(const AssignStmt& node)
{
    Stmt* stmt = makeStmt(StmtKind::Assign, rangeOf(&node));
    const auto* name = as<NameExpr>(node.target);
    if (name != nullptr && name->name.text == "_")
    {
        if (node.isCompound)
        {
            error(rangeOf(node.target), "'_' has no value").help("use a variable with a name");
        }
        stmt->kind = StmtKind::Expr;
        stmt->value = settle(checkValue(node.value, nullptr));
        if (stmt->value->type->is(TypeKind::Void) || stmt->value->type->is(TypeKind::Never) || stmt->value->kind == ExprKind::Null)
        {
            error(stmt->value->range, "there is no value here to discard").help("remove '_ ='").note("the function returns nothing");
        }
        return stmt;
    }
    // The target keeps its declared type, even where it is known not to be
    // null.
    const Node* const outer = std::exchange(assignedNode, node.isCompound ? nullptr : node.target);
    Expr* target = checkPlace(node.target);
    assignedNode = outer;
    // Whether a place without a value yet may get one is checked on the graph.
    const Expr* root = target;
    while (root->kind == ExprKind::Field)
    {
        root = root->a;
    }
    const bool isFirst = root->kind == ExprKind::Local && root->local->isLate && !node.isCompound;
    if (!isFirst && !requireMutable(target, "assign to"))
    {
        checkValue(node.value, target->type);
        return nullptr;
    }
    stmt->target = target;
    if (!node.isCompound)
    {
        stmt->value = coerce(checkValue(node.value, target->type), target->type);
        forget(target);
        if (const std::optional<PlacePath> path = pathOf(target);
            path && stmt->value->kind == ExprKind::Convert && stmt->value->conversion == Conversion::Wrap)
        {
            body.present.push_back(*path); // It has just got a value.
        }
        if (const Field* field = bitFieldOf(target))
        {
            checkBits(*field, stmt->value);
        }
        return stmt;
    }
    stmt->isCompound = true;
    stmt->binary = node.op;
    Expr* right = checkValue(node.value, target->type);
    if (isShift(node.op))
    {
        right = settle(right);
    }
    // Checks the types as for `target op value`.
    Expr* whole = binaryOperation(node.op, target, right, rangeOf(&node));
    if (whole->type->isError())
    {
        return nullptr;
    }
    if (whole->type != target->type)
    {
        error(rangeOf(&node), "the result is {}, which does not fit back into {}", quoted(whole->type), quoted(target->type))
            .help("convert the result: 'x = cast<{}>(x + ...)'", toString(target->type))
            .explain("mixed-types");
        return nullptr;
    }
    // An operator of the program is a call, which gives the new value.
    stmt->value = whole->kind == ExprKind::Binary ? whole->b : whole;
    return stmt;
}

std::string_view Checker::textOf(uint32_t token)
{
    const Token& read = module->tree.source.tokens[token];
    std::string_view text = module->file->text(read.range);
    const bool isRaw = read.kind == TokenKind::RawString;
    const size_t quotes = isRaw ? 3 : 1;
    text = text.size() < 2 * quotes ? std::string_view() : text.substr(quotes, text.size() - 2 * quotes);
    return isRaw ? text : program.texts.emplace_back(unescape(text));
}

Stmt* Checker::checkAssembly(const AsmStmt& node)
{
    const SourceRange range = rangeOf(&node);
    if (!body.inUnsafe)
    {
        errorWithHint(range, "inline assembly is unsafe", "write 'unsafe' before it")
            .note("the compiler does not know what it does")
            .explain("unsafe-code");
    }
    Stmt* stmt = makeStmt(StmtKind::Asm, range);
    std::vector<AssemblyOperand> operands;
    const std::string_view architecture = program.target.architecture;
    const RegisterSet registers = architecture == "Arm64" ? RegisterSet::Arm64
        : architecture == "X86"                           ? RegisterSet::X86
        : architecture != "Arm32"                         ? RegisterSet::X64
        : program.target.isThumb                          ? RegisterSet::Thumb
                                                          : RegisterSet::Arm32;
    std::set<std::string> ins;
    std::set<std::string> outs;
    bool isGood = true;
    for (const AsmOperand& operand : node.operands)
    {
        AssemblyOperand made{operand.kind, textOf(operand.place), nullptr};
        const SourceRange where = module->tree.source.tokens[operand.place].range;
        if ((made.place == "memory") != (operand.kind == AsmOperand::Kind::Clobber) && (made.place == "memory" || made.place == "reg"))
        {
            error(where, "{}", made.place == "memory" ? "only 'clobber' can name the memory" : "name the register that the code changes");
            isGood = false;
        }
        if (operand.kind == AsmOperand::Kind::In)
        {
            made.value = settle(checkValue(operand.value, nullptr));
        }
        else if (operand.kind != AsmOperand::Kind::Clobber)
        {
            const Node* const outer = std::exchange(assignedNode, operand.kind == AsmOperand::Kind::Out ? operand.value : nullptr);
            made.value = checkPlace(operand.value);
            assignedNode = outer;
            isGood &= requireMutable(made.value, "assign to") && requireAligned(made.value);
        }
        if (made.value != nullptr && made.value->kind != ExprKind::Error)
        {
            const Type* type = made.value->type;
            if (!isAbstract(type) && !fitsRegister(type, registers))
            {
                error(made.value->range, "{} does not fit in a register", quoted(type)).help("use a number, a pointer or a character");
                isGood = false;
            }
        }
        isGood &= made.value == nullptr || made.value->kind != ExprKind::Error;
        if (isGood && made.place != "reg" && made.place != "memory" && (made.value == nullptr || !isAbstract(made.value->type)))
        {
            Register found =
                made.value == nullptr ? findChanged(made.place, registers) : findRegister(made.place, made.value->type, registers);
            // One register can bring a value in and another one out.
            const bool isIn = operand.kind != AsmOperand::Kind::Out;
            const bool isOut = operand.kind != AsmOperand::Kind::In;
            const bool isTakenIn = isIn && !ins.insert(found.family).second;
            const bool isTakenOut = isOut && !outs.insert(found.family).second;
            if (found.problem.empty() && (isTakenIn || isTakenOut))
            {
                found.problem = std::format("the register '{}' is used twice", made.place);
            }
            if (!found.problem.empty())
            {
                error(where, "{}", found.problem);
                isGood = false;
            }
            made.place = program.texts.emplace_back(std::move(found.name));
        }
        operands.push_back(made);
    }
    stmt->code = textOf(node.code);
    stmt->operands = program.arena.copy(operands);
    return checkAssemblyText(*stmt, module->tree.source.tokens[node.code].range) && isGood ? stmt : nullptr;
}

bool Checker::checkAssemblyText(const Stmt& stmt, SourceRange range)
{
    for (size_t at = stmt.code.find('{'); at != std::string_view::npos; at = stmt.code.find('{', at + 1))
    {
        const std::optional<AssemblyReference> found = readReference(stmt.code, at);
        if (found && (found->operand >= stmt.operands.size() || stmt.operands[found->operand].value == nullptr))
        {
            error(range, "this assembly has no operand {}", stmt.code.substr(at, found->length))
                .help("name one of the operands after the code");
            return false;
        }
    }
    return true;
}

Stmt* Checker::checkCallStatement(const CallStmt& node)
{
    Expr* value = checkValue(node.call, nullptr);
    const Type* type = value->type;
    const Function* called = value->kind == ExprKind::Call && value->a->kind == ExprKind::Function ? value->a->function : nullptr;
    const bool isOptional = called != nullptr && called->isResultOptional;
    if (type->is(TypeKind::Result))
    {
        errorWithHint(value->range, "this call can fail, but its error is not handled",
            "write 'try' before it to pass the error on, or 'catch (e) { ... }' after it")
            .explain("unhandled-error");
    }
    else if (!type->isError() && !type->is(TypeKind::Void) && !type->is(TypeKind::Never) && !isOptional)
    {
        errorWithHint(value->range, "the result of this call is not used",
            std::format("use the value, or write '_ = {};' to discard it", shown(value->range)))
            .note("it returns {}", quoted(type))
            .explain("unused-result");
    }
    Stmt* stmt = makeStmt(StmtKind::Expr, rangeOf(&node));
    stmt->value = value;
    return stmt;
}

Expr* Checker::checkCondition(const Node* node)
{
    Expr* value = checkValue(node, types.boolean);
    if (!value->type->isError() && !value->type->is(TypeKind::Bool) && !value->type->is(TypeKind::Never))
    {
        std::string hint;
        const std::string code = shown(value->range);
        if (value->type->is(TypeKind::Optional))
        {
            hint = std::format("write '{} != null'", code);
        }
        else if (value->type->is(TypeKind::Integer))
        {
            hint = std::format("write '{} != 0'", code);
        }
        else if (!methodsOf(value->type, "isEmpty").empty() || value->type->is(TypeKind::Slice))
        {
            hint = std::format("write '!{}.isEmpty'", code);
        }
        else if (value->type->is(TypeKind::Result))
        {
            hint = "write 'try' before it to pass the error on, or 'catch (e) ...' after it to handle the error";
        }
        else if (value->type->is(TypeKind::Pointer))
        {
            hint = "remove the condition, because this pointer is never null";
        }
        errorWithHint(
            value->range, std::format("a condition must be a 'bool', found {}", value->isUntyped ? "a number" : quoted(value->type)), hint)
            .explain("condition");
        return errorExpr(value->range);
    }
    return coerce(value, types.boolean);
}

Stmt* Checker::checkIf(const IfStmt& first)
{
    // A loop, so a long `else if` chain does not use up the stack.
    struct Branch
    {
        bool isReachable;
        Facts present;
    };

    std::vector<Branch> branches;
    Stmt* result = nullptr;
    Stmt* previous = nullptr;
    const Node* node = &first;
    while (const auto* branch = as<IfStmt>(node))
    {
        Stmt* stmt = makeStmt(StmtKind::If, rangeOf(branch));
        const size_t scope = body.locals.size();
        allowNames(branch->condition);
        stmt->value = checkCondition(branch->condition);
        const ConditionFacts facts = factsOf(stmt->value);
        const Facts before = body.present;
        const bool reachable = body.isReachable;
        body.present = unite(before, facts.whenTrue);
        stmt->body = checkBlock(*branch->thenBody);
        body.locals.resize(scope);
        branches.push_back({body.isReachable, body.present});
        body.isReachable = reachable;
        body.present = unite(before, facts.whenFalse);
        (previous != nullptr ? previous->elseBody : result) = stmt;
        previous = stmt;
        node = branch->elseBody;
    }
    if (node != nullptr)
    {
        previous->elseBody = checkBlock(*as<Block>(node));
    }
    for (const Branch& branch : branches)
    {
        joinBranches(branch.isReachable, branch.present);
    }
    return result;
}

void Checker::checkLabel(const Name& label)
{
    for (const Loop& loop : body.loops)
    {
        if (label && loop.label == label.text)
        {
            error(rangeOf(label), "there is already a loop named '{}' around this one", label.text)
                .help("choose another label")
                .explain("duplicate-name");
        }
    }
}

Stmt* Checker::checkWhile(const WhileStmt& node)
{
    checkLabel(node.label);
    Stmt* stmt = makeStmt(StmtKind::While, rangeOf(&node));
    forgetChanged(&node); // It may be another round.
    const size_t scope = body.locals.size();
    allowNames(node.condition);
    stmt->value = checkCondition(node.condition);
    const ConditionFacts facts = factsOf(stmt->value);
    const Facts before = body.present;
    const bool isEndless = stmt->value->kind == ExprKind::Integer && stmt->value->integer->getBoolValue();
    const bool reachable = body.isReachable;
    body.loops.push_back({stmt, node.label.text, false, {}});
    body.present = unite(before, facts.whenTrue);
    stmt->body = checkBlock(*node.body);
    body.locals.resize(scope);
    const Loop loop = std::move(body.loops.back());
    body.loops.pop_back();
    body.present = unite(before, facts.whenFalse);
    body.isReachable = reachable && !isEndless;
    if (loop.hasBreak)
    {
        joinBranches(true, loop.atBreak);
    }
    return stmt;
}

Stmt* Checker::checkFor(const ForStmt& node)
{
    if (!node.names.empty())
    {
        return checkFor(withOneName(node));
    }
    checkLabel(node.label);
    forgetChanged(&node);
    Expr* sequence = nullptr;
    if (!node.isRange)
    {
        sequence = settle(checkValue(node.sequence, nullptr));
        if (givesItems(sequence->type))
        {
            return checkIteration(node, sequence);
        }
        const bool isBehind = sequence->type->is(TypeKind::Pointer) && itemOf(sequence->type->element) != nullptr;
        if (Expr* view = viewOf(isBehind ? followPointer(sequence) : sequence))
        {
            sequence = view;
            const bool changes = node.item.kind == BindingKind::Change || node.item.kind == BindingKind::MutablePointer;
            if (changes && !requireChangeableView(sequence))
            {
                sequence = errorExpr(sequence->range);
            }
        }
        else if (Stmt* loop = checkWalk(node, sequence))
        {
            return loop;
        }
        else if (Stmt* pairs = checkPairs(node, sequence))
        {
            return pairs;
        }
    }
    return checkElements(node, sequence, nullptr);
}

Stmt* Checker::checkElements(const ForStmt& node, Expr* sequence, Expr* keys)
{
    Stmt* stmt = makeStmt(node.isRange ? StmtKind::ForRange : StmtKind::ForEach, rangeOf(&node));
    const size_t scope = body.locals.size();
    const Type* itemType = types.error;
    if (node.isRange)
    {
        itemType = checkRange(node, *stmt);
    }
    else
    {
        itemType = checkSequence(node, *stmt, sequence);
        stmt->step = checkStep(node, types.usize);
        stmt->isReversed = node.isReversed;
    }
    if (node.index)
    {
        if (node.isRange)
        {
            error(rangeOf(node.index), "a loop over a range has no separate index")
                .help("remove the first name")
                .note("the numbers of the range already count");
        }
        stmt->index = declareLocal(node.index, keys != nullptr ? keys->type->element : types.usize, false);
        stmt->index->isAlias = keys != nullptr && !isCopyable(keys->type->element);
        stmt->keys = keys;
    }
    stmt->local = declareLocal(node.item.name, itemType, node.item.kind == BindingKind::Change);
    stmt->local->isAlias = stmt->isAlias;
    const Facts before = body.present;
    const bool reachable = body.isReachable;
    body.loops.push_back({stmt, node.label.text, false, {}});
    stmt->body = checkBlock(*node.body);
    body.loops.pop_back();
    // The body may not run at all, so it proves nothing.
    body.present = before;
    body.isReachable = reachable;
    body.locals.resize(scope);
    return stmt;
}

const Type* Checker::checkRange(const ForStmt& node, Stmt& stmt)
{
    stmt.isInclusive = node.isInclusive;
    Expr* low = checkValue(node.sequence, nullptr);
    Expr* high = checkValue(node.rangeEnd, nullptr);
    if (node.item.kind != BindingKind::Value)
    {
        error(rangeOf(node.item.name), "the numbers of a range have no address").help("remove '*'").explain("for-loop");
    }
    if (!unify(low, high))
    {
        return types.error;
    }
    const Type* type = low->type;
    if (!type->isError() && !isIntegral(type) && !type->is(TypeKind::Character))
    {
        error(low->range, "a range counts integers or characters, found {}", quoted(type))
            .help("convert the ends with 'cast<int32>(...)'")
            .explain("for-loop");
        return types.error;
    }
    if (low->kind == ExprKind::Integer && high->kind == ExprKind::Integer && *high->integer < *low->integer)
    {
        errorWithHint(low->range, "this range ends before it starts, so the loop never runs",
            "to count down, write the smaller number first and 'reversed' at the end, as in '0..10 reversed'")
            .explain("for-loop");
    }
    stmt.value = low;
    stmt.end = high;
    stmt.step = checkStep(node, type);
    stmt.isReversed = node.isReversed;
    return type;
}

Expr* Checker::checkStep(const ForStmt& node, const Type* type)
{
    if (node.step == nullptr || type->isError())
    {
        return nullptr;
    }
    if (type->is(TypeKind::Character))
    {
        error(rangeOf(node.step), "a loop over characters cannot have a step").help("remove 'by'").explain("for-loop");
        return nullptr;
    }
    Expr* step = checkValue(node.step, type);
    if (step->kind == ExprKind::Integer)
    {
        if (!step->integer->isStrictlyPositive())
        {
            errorWithHint(
                step->range, "a step must be greater than 0", "to count down, write 'reversed' at the end, as in '0..10 by 2 reversed'")
                .explain("for-loop");
            return nullptr;
        }
    }
    return coerce(step, type);
}

void Checker::requireForward(const ForStmt& node, const Expr* sequence)
{
    if (node.isReversed || node.step != nullptr)
    {
        errorWithHint(sequence->range,
            std::format("{} gives its items one by one, so it cannot have a step or be reversed", quoted(sequence->type)),
            "put the items into a list first")
            .explain("for-loop");
    }
}

bool Checker::givesItems(const Type* type)
{
    const auto isIterable = [&](const TypeInfo* one) { return isCore(*one, "Iterable"); };
    if (type->is(TypeKind::InterfacePointer))
    {
        resolveBases(*type->element->info);
        return isIterable(type->element->info) || std::ranges::any_of(type->element->info->interfaces, isIterable);
    }
    if (type->is(TypeKind::Pointer))
    {
        type = type->element;
    }
    TypeInfo* const info = type->is(TypeKind::Struct) ? static_cast<TypeInfo*>(type->structure)
        : type->is(TypeKind::Enum)                    ? type->enumeration
        : type->is(TypeKind::Parameter)               ? type->info
                                                      : nullptr;
    if (info == nullptr)
    {
        return false;
    }
    resolveBases(*info);
    return std::ranges::any_of(info->interfaces, isIterable);
}

Stmt* Checker::declareHidden(Expr* value, bool isMutable, const Name& place)
{
    Stmt* stmt = makeStmt(StmtKind::Local, value->range);
    const Name name{program.texts.emplace_back(std::format("iterator #{}", program.texts.size())), place.token};
    stmt->local = declareLocal(name, value->type, isMutable);
    stmt->value = value;
    return stmt;
}

Expr* Checker::localValue(Local* local, SourceRange range)
{
    Expr* value = make(ExprKind::Local, local->type, range);
    value->local = local;
    return value;
}

Stmt* Checker::checkWalk(const ForStmt& node, Expr* sequence)
{
    const bool isChanging = node.item.kind == BindingKind::Change;
    const char* const name = isChanging ? "varWalk" : "walk";
    const Type* type = sequence->type->is(TypeKind::Pointer) ? sequence->type->element : sequence->type;
    if (!type->is(TypeKind::Struct) || !type->structure->isCpp || isOpaque(type) || methodsOf(type, name).empty())
    {
        return nullptr;
    }
    const size_t scope = body.locals.size();
    // An object that was made only for the loop has to live as long as the loop.
    Stmt* kept = isPlace(sequence) ? nullptr : declareHidden(sequence, true, node.item.name);
    Expr* list = objectOf(kept != nullptr ? localValue(kept->local, sequence->range) : sequence);
    Stmt* stmt = makeStmt(StmtKind::Block, rangeOf(&node));
    std::vector<Stmt*> all;
    if (kept != nullptr)
    {
        all.push_back(kept);
    }
    if (!isChanging || requireMutable(list, "change"))
    {
        all.push_back(checkIteration(node, callOperator(name, list, {}, sequence->range)));
    }
    stmt->statements = program.arena.copy(all);
    body.locals.resize(scope);
    return stmt;
}

Stmt* Checker::checkPairs(const ForStmt& node, Expr* sequence)
{
    const Type* type = sequence->type->is(TypeKind::Pointer) ? sequence->type->element : sequence->type;
    if (!isMap(type))
    {
        return nullptr;
    }
    if (!node.index)
    {
        errorWithHint(
            sequence->range, "a loop over a map gives a key and a value", "write a name for both, as in 'for (key, value in map)'")
            .explain("for-loop");
        sequence = errorExpr(sequence->range);
        return checkElements(node, sequence, nullptr);
    }
    const bool isChanging = node.item.kind == BindingKind::Change || node.item.kind == BindingKind::MutablePointer;
    const size_t scope = body.locals.size();
    std::vector<Stmt*> all;
    if (!isPlace(sequence))
    {
        // A map that was made only for the loop has to live as long as the loop.
        all.push_back(declareHidden(sequence, true, node.item.name));
        sequence = localValue(all.back()->local, sequence->range);
    }
    Expr* map = followPointer(sequence);
    if (!isChanging || requireMutable(map, "change"))
    {
        all.push_back(declareHidden(callOperator(isChanging ? "varEntries" : "entries", map, {}, sequence->range), false, node.item.name));
        const auto part = [&](std::string_view name)
        { return memberOf(localValue(all.back()->local, sequence->range), {name, node.item.name.token}, {}, sequence->range); };
        Expr* const keys = part("keys");
        all.push_back(checkElements(node, part("values"), keys));
    }
    Stmt* stmt = makeStmt(StmtKind::Block, rangeOf(&node));
    stmt->statements = program.arena.copy(all);
    body.locals.resize(scope);
    return stmt;
}

Stmt* Checker::checkIteration(const ForStmt& node, Expr* sequence)
{
    const SourceRange range = rangeOf(&node);
    const Type* const walker = sequence->type->is(TypeKind::Pointer) ? sequence->type->element : sequence->type;
    const bool isOfCpp = walker->is(TypeKind::Struct) && walker->structure->isCpp;
    const bool isPointer = !isOfCpp && (sequence->type->is(TypeKind::Pointer) || sequence->type->is(TypeKind::InterfacePointer));
    if (node.item.kind != BindingKind::Value && !(isOfCpp && node.item.kind == BindingKind::Change))
    {
        error(rangeOf(node.item.name), "the items of an iterator have no address").help("remove '*'").explain("for-loop");
    }
    requireForward(node, sequence);
    const size_t scope = body.locals.size();
    const Facts before = body.present;
    const bool reachable = body.isReachable;
    std::vector<Stmt*> outside{declareHidden(sequence, !isPointer, node.item.name)};
    Stmt* counter = nullptr;
    if (node.index)
    {
        counter = declareHidden(typedInteger(APSInt(LiteralBits, false), types.usize, range), true, node.index);
        outside.push_back(counter);
    }

    Stmt* loop = makeStmt(StmtKind::While, range);
    loop->value = booleanExpr(true, range);
    body.loops.push_back({loop, node.label.text, false, {}});
    const size_t inner = body.locals.size();
    const auto at = [&](auto* expr)
    {
        expr->firstToken = node.sequence->firstToken;
        expr->endToken = node.sequence->endToken;
        return expr;
    };
    auto* iterator = at(program.arena.create<NameExpr>());
    iterator->name = {outside[0]->local->name, node.sequence->firstToken};
    auto* method = at(program.arena.create<MemberExpr>());
    method->base = iterator;
    method->name = {"next", node.sequence->firstToken};
    auto* call = at(program.arena.create<CallExpr>());
    call->callee = method;
    Expr* next = settle(checkValue(call, nullptr));
    std::vector<Stmt*> inside;
    const Type* itemType = types.error;
    Expr* item = next;
    if (next->type->is(TypeKind::Optional))
    {
        Stmt* kept = declareHidden(next, false, node.item.name);
        inside.push_back(kept);
        Stmt* test = makeStmt(StmtKind::If, range);
        test->value =
            binaryOperation(BinaryOperator::Equal, localValue(kept->local, range), make(ExprKind::Null, next->type, range), range);
        Stmt* leave = makeStmt(StmtKind::Break, range);
        leave->loop = loop;
        test->body = makeStmt(StmtKind::Block, range);
        test->body->statements = program.arena.copy(std::vector<Stmt*>{leave});
        inside.push_back(test);
        itemType = next->type->element;
        item = convert(localValue(kept->local, range), Conversion::Unwrap, itemType);
        // C++ gives the address of an element, and a class is only used through one.
        if (isOfCpp && itemType->is(TypeKind::Pointer) &&
            !(itemType->element->is(TypeKind::Struct) && itemType->element->structure->isClass))
        {
            itemType = itemType->element;
            item = make(ExprKind::Dereference, itemType, range, item);
            if (node.item.kind == BindingKind::Change)
            {
                errorWithHint(rangeOf(node.item.name), "the plain values of this C++ class can only be read in a loop", "remove 'var'");
            }
        }
    }
    if (counter != nullptr)
    {
        Stmt* index = makeStmt(StmtKind::Local, range);
        index->local = declareLocal(node.index, types.usize, false);
        index->value = localValue(counter->local, range);
        inside.push_back(index);
        Stmt* step = makeStmt(StmtKind::Assign, range);
        step->target = localValue(counter->local, range);
        step->value = typedInteger(APSInt(APInt(LiteralBits, 1), false), types.usize, range);
        step->isCompound = true;
        step->binary = BinaryOperator::Add;
        inside.push_back(step);
    }
    Stmt* local = makeStmt(StmtKind::Local, range);
    local->local = declareLocal(node.item.name, itemType, false);
    local->value = item;
    if (node.item.name.text == "_")
    {
        local->kind = StmtKind::Expr;
    }
    inside.push_back(local);
    inside.push_back(checkBlock(*node.body));
    body.locals.resize(inner);
    loop->body = makeStmt(StmtKind::Block, range);
    loop->body->statements = program.arena.copy(inside);
    body.loops.pop_back();

    outside.push_back(loop);
    Stmt* stmt = makeStmt(StmtKind::Block, range);
    stmt->statements = program.arena.copy(outside);
    body.present = before;
    body.isReachable = reachable;
    body.locals.resize(scope);
    return stmt;
}

const Type* Checker::checkSequence(const ForStmt& node, Stmt& stmt, Expr* sequence)
{
    const Type* type = sequence->type;
    bool isAddress = false;
    bool isMutable = false;
    if (type->is(TypeKind::Pointer) && type->element->isRow())
    {
        isAddress = true;
        isMutable = type->isMutable;
        sequence = make(ExprKind::Dereference, type->element, sequence->range, sequence);
        type = type->element;
    }
    else if (type->is(TypeKind::Slice))
    {
        isAddress = true;
        isMutable = type->isMutable;
    }
    if (type->isError())
    {
        return type;
    }
    if (!type->isRow() && !type->is(TypeKind::Slice))
    {
        error(sequence->range, "a loop needs a range, an array, a slice, a list or an iterator, found {}", quoted(type))
            .help("write 'for (i in 0..count)' to count")
            .explain("for-loop");
        return types.error;
    }
    const Type* element = type->element;
    if (type->isRow())
    {
        if (node.item.kind == BindingKind::Change && !isAddress)
        {
            if (!isPlace(sequence))
            {
                error(sequence->range, "this is a temporary value, so changing it has no effect")
                    .help("store it in a 'var' variable first")
                    .explain("mutable-argument");
                return types.error;
            }
            if (!requireMutable(sequence, "change"))
            {
                return types.error;
            }
            isMutable = true;
        }
        sequence = make(ExprKind::ArraySlice, types.slice(element, isMutable), sequence->range, sequence);
    }
    stmt.value = sequence;
    if (node.item.kind == BindingKind::Change)
    {
        stmt.isAlias = true;
        if (!isMutable)
        {
            errorWithHint(sequence->range, "these elements can only be read",
                std::format("the type would have to be '{}'", toString(types.slice(element, true))))
                .explain("immutable");
        }
        return element;
    }
    if (node.item.kind == BindingKind::Value)
    {
        // What cannot be copied is read where it is.
        stmt.isAlias = !isCopyable(element);
        return element;
    }
    stmt.byPointer = true;
    const bool wantsMutable = node.item.kind == BindingKind::MutablePointer;
    if (!isAddress || (wantsMutable && !isMutable))
    {
        errorWithHint(rangeOf(node.item.name), "the elements cannot be reached through this pointer",
            wantsMutable ? "loop over '&var ...'" : "loop over '&...'");
    }
    return types.pointer(element, wantsMutable);
}

Stmt* Checker::checkJump(const JumpExpr& node)
{
    const SourceRange range = rangeOf(&node);
    if (body.function == nullptr)
    {
        error(range, "this is allowed only inside a function").help("move it into a function");
        return nullptr;
    }
    Stmt* stmt = nullptr;
    switch (node.jump)
    {
    case JumpKind::Fail: stmt = checkFail(node); break;
    case JumpKind::Return: stmt = checkReturn(node); break;
    case JumpKind::Break:
    case JumpKind::Continue: stmt = checkLoopJump(node); break;
    }
    body.isReachable = false;
    return stmt;
}

Stmt* Checker::checkReturn(const JumpExpr& node)
{
    const SourceRange range = rangeOf(&node);
    Stmt* stmt = makeStmt(StmtKind::Return, range);
    const Type* result = body.function->success;
    if (body.deferLoops >= 0)
    {
        error(range, "'return' is not allowed inside 'defer'").help("remove it").note("the function is already being left when this runs");
    }
    if (result == nullptr)
    {
        return returnFirst(node, range);
    }
    if (result->is(TypeKind::Never))
    {
        error(range, "'{}' is declared as 'never', so it cannot return", body.function->name)
            .help("change the type of its result")
            .explain("missing-return");
    }
    if (node.value == nullptr)
    {
        if (!result->is(TypeKind::Void) && !result->is(TypeKind::Never) && !result->isError())
        {
            error(range, "'{}' must return {}", body.function->name, quoted(result))
                .help("write a value after 'return'")
                .explain("missing-return");
        }
        return stmt;
    }
    return returnValue(checkValue(node.value, result), range);
}

Stmt* Checker::returnValue(Expr* value, SourceRange range)
{
    Stmt* stmt = makeStmt(StmtKind::Return, range);
    const Type* result = body.function->success;
    if (value->type->is(TypeKind::Result))
    {
        errorWithHint(value->range, "this can be an error, but the function cannot return one here", "write 'return try ...'")
            .explain("unhandled-error");
        return stmt;
    }
    if (result->is(TypeKind::Void))
    {
        if (!value->type->is(TypeKind::Void) && !value->type->isError())
        {
            error(value->range, "'{}' returns nothing, but a value is given", body.function->name)
                .help("remove the value, or write its type instead of 'void'")
                .explain("type-mismatch");
        }
        stmt->value = value;
        return stmt;
    }
    stmt->value = result->is(TypeKind::Never) ? value : coerce(value, result);
    return stmt;
}

Stmt* Checker::returnFirst(const JumpExpr& node, SourceRange range)
{
    // The first 'return' of a short function says what it gives.
    Function& function = *body.function;
    if (node.value == nullptr)
    {
        function.result = function.success = types.voidType;
        return makeStmt(StmtKind::Return, range);
    }
    Expr* value = settle(checkValue(node.value, nullptr));
    if (value->kind == ExprKind::Null)
    {
        errorWithHint(value->range, "the type of 'null' cannot be inferred here", "write a function with a name and a result type")
            .explain("cannot-infer");
        value = errorExpr(value->range);
    }
    function.result = function.success = value->type;
    return returnValue(value, range);
}

bool Checker::canFail(SourceRange range, std::string_view word)
{
    if (body.function == nullptr)
    {
        error(range, "'{}' is allowed only inside a function", word).help("move it into a function");
    }
    else if (body.deferLoops >= 0)
    {
        error(range, "'{}' is not allowed inside 'defer'", word)
            .help("handle the error with 'catch (e) {{ ... }}'")
            .note("the function is already being left when this runs");
    }
    else if (!body.function->isFallible)
    {
        errorWithHint(range, std::format("'{}' cannot fail, so '{}' is not allowed in it", body.function->name, word),
            body.function->success != nullptr ? std::format("write '!{}' as its result type", toString(body.function->success)) : "")
            .explain("cannot-fail");
    }
    else
    {
        return true;
    }
    return false;
}

bool Checker::passError(const Type* failure, SourceRange range)
{
    Function& function = *body.function;
    if (function.infersErrors)
    {
        for (const Type* member : membersOf(failure))
        {
            if (!std::ranges::contains(function.errors, member))
            {
                function.errors.push_back(member);
            }
        }
        return true;
    }
    if (function.result->isError())
    {
        return false;
    }
    const Type* wanted = function.result->failure;
    if (std::ranges::all_of(membersOf(failure), [&](const Type* member) { return member == wanted; }))
    {
        return true;
    }
    errorWithHint(range, std::format("'{}' fails with {}, but this error is {}", function.name, quoted(wanted), quoted(failure)),
        "handle it with 'catch', or remove the error type before '!' to allow any error")
        .explain("unhandled-error");
    return false;
}

Stmt* Checker::checkFail(const JumpExpr& node)
{
    const SourceRange range = rangeOf(&node);
    const bool isAllowed = canFail(range, "fail");
    if (node.value == nullptr)
    {
        return nullptr;
    }
    const Type* wanted =
        isAllowed && !body.function->infersErrors && !body.function->result->isError() ? body.function->result->failure : nullptr;
    Expr* value = checkValue(node.value, wanted);
    if (!isAllowed || value->type->isError())
    {
        return nullptr;
    }
    if (!value->type->is(TypeKind::Enum))
    {
        error(
            value->range, "an error must be a value of an enum, found {}", value->isUntyped ? describeLiteral(value) : quoted(value->type))
            .help("declare one, as in 'enum LoadError {{ NotFound }}', and write 'fail LoadError.NotFound;'")
            .explain("unhandled-error");
        return nullptr;
    }
    if (!passError(value->type, value->range))
    {
        return nullptr;
    }
    Stmt* stmt = makeStmt(StmtKind::Fail, range);
    stmt->value = value;
    return stmt;
}

Stmt* Checker::checkLoopJump(const JumpExpr& node)
{
    const SourceRange range = rangeOf(&node);
    const bool isBreak = node.jump == JumpKind::Break;
    const std::string_view word = isBreak ? "break" : "continue";
    for (size_t i = body.loops.size(); i-- > 0;)
    {
        Loop& loop = body.loops[i];
        if (node.label && loop.label != node.label.text)
        {
            continue;
        }
        if (loop.stmt == nullptr)
        {
            errorWithHint(range, std::format("'{}' cannot leave a compile-time loop", word), "use 'comptime if' to skip code")
                .note("the code of the loop is written out once for each element")
                .explain("compile-time");
            return nullptr;
        }
        if (static_cast<int>(i) < body.deferLoops)
        {
            error(range, "'{}' cannot leave a 'defer'", word).help("remove it");
            return nullptr;
        }
        if (isBreak)
        {
            loop.atBreak = loop.hasBreak ? common(loop.atBreak, body.present) : body.present;
            loop.hasBreak = true;
        }
        Stmt* stmt = makeStmt(isBreak ? StmtKind::Break : StmtKind::Continue, range);
        stmt->loop = loop.stmt;
        return stmt;
    }
    if (node.label)
    {
        error(rangeOf(node.label), "there is no loop named '{}' around this", node.label.text)
            .help("put the label in front of the loop, as in '{}: for (...)'", node.label.text);
    }
    else
    {
        error(range, "'{}' is allowed only inside a loop", word).help("use 'return' to leave a function");
    }
    return nullptr;
}

} // namespace tempra
