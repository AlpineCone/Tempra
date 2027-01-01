#include "semantic/Checker.h"

#include "semantic/LibraryFiles.h"
#include "syntax/Walk.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

Expr* Checker::checkValue(const Node* node, const Type* wanted)
{
    Expr* value = checkExpr(node, wanted);
    if (value->type->is(TypeKind::Never) && body.isReachable)
    {
        body.isReachable = false;
    }
    return value;
}

Expr* Checker::checkExpr(const Node* node, const Type* wanted)
{
    const SourceRange range = rangeOf(node);
    // `?T` around a literal wants the same as T.
    while (wanted != nullptr && (wanted->is(TypeKind::Optional) || wanted->is(TypeKind::Result)) && node->kind != NodeKind::NameExpr)
    {
        wanted = wanted->element;
    }
    if (body.buildsType && wanted != nullptr && wanted->is(TypeKind::Type) &&
        (node->kind == NodeKind::NameExpr || node->kind == NodeKind::MemberExpr))
    {
        if (const Type* type = asTypeName(node))
        {
            return typeExpr(type, range);
        }
    }
    if (const auto* name = as<NameExpr>(node); name != nullptr && isSuggested(name->name))
    {
        suggestNames(Suggestions::Place::Value, wanted);
    }
    switch (node->kind)
    {
    case NodeKind::ErrorNode: ++errorsFound; return errorExpr(range);
    case NodeKind::LiteralExpr:
        if (isText(*as<LiteralExpr>(node)))
        {
            return checkText(*as<LiteralExpr>(node), wanted);
        }
        return checkLiteral(*as<LiteralExpr>(node));
    case NodeKind::StructExpr: return checkStructType(*as<StructExpr>(node));
    case NodeKind::NameExpr: return checkName(*as<NameExpr>(node));
    case NodeKind::ThisExpr: return thisValue(range);
    case NodeKind::BaseExpr:
        errorWithHint(range, "'base' cannot be used alone", "call a method of the base class, as in 'base.draw()'");
        return errorExpr(range);
    case NodeKind::VarArgument:
        errorWithHint(range, "'var' is allowed only before an argument of a call", "remove 'var'");
        return errorExpr(range);
    case NodeKind::NamedArgument:
    {
        const auto& named = *as<NamedArgument>(node);
        errorWithHint(rangeOf(named.name), "this argument cannot have a name", std::format("remove '{} ='", named.name.text))
            .note("only the parameters of functions, methods and constructors have names that a call can use")
            .explain("wrong-arguments");
        const auto* changed = as<VarArgument>(named.value);
        checkValue(changed != nullptr ? changed->value : named.value, nullptr);
        return errorExpr(range);
    }
    case NodeKind::NewExpr: return checkNew(*as<NewExpr>(node), wanted);
    case NodeKind::MemberExpr: return checkMember(*as<MemberExpr>(node));
    case NodeKind::IndexExpr: return checkIndex(*as<IndexExpr>(node));
    case NodeKind::SliceExpr: return checkSlice(*as<SliceExpr>(node), false);
    case NodeKind::CallExpr: return checkCall(*as<CallExpr>(node), wanted);
    case NodeKind::UnaryExpr: return checkUnary(*as<UnaryExpr>(node), wanted);
    case NodeKind::BinaryExpr: return checkBinary(*as<BinaryExpr>(node), wanted);
    case NodeKind::IfExpr: return checkIfExpr(*as<IfExpr>(node), wanted);
    case NodeKind::ArrayLiteral: return checkArray(*as<ArrayLiteral>(node), wanted);
    case NodeKind::ArrayFill: return checkFill(*as<ArrayFill>(node), wanted);
    case NodeKind::StructLiteral: return checkStruct(*as<StructLiteral>(node), wanted);
    case NodeKind::JumpExpr:
    {
        Expr* expr = make(ExprKind::Jump, types.never, range);
        expr->jump = checkJump(*as<JumpExpr>(node));
        return expr->jump != nullptr ? expr : errorExpr(range);
    }
    case NodeKind::VariantExpr: return checkVariant(as<VariantExpr>(node)->name, wanted, nullptr, range);
    case NodeKind::CatchExpr: return checkCatch(*as<CatchExpr>(node), wanted);
    case NodeKind::IsExpr: return checkIs(*as<IsExpr>(node));
    case NodeKind::NamedValue: return checkNamedValue(*as<NamedValue>(node));
    case NodeKind::InRange: return checkInRange(*as<InRange>(node));
    case NodeKind::SwitchExpr: return checkSwitch(*as<SwitchExpr>(node), wanted, false);
    case NodeKind::LambdaExpr: return checkLambda(*as<LambdaExpr>(node), wanted);
    default: unsupported(node, "this is"); break;
    }
    return errorExpr(range);
}

TypeInfo* Checker::typeAround(const Function& function) const
{
    const auto context = lambdaContexts.find(&function);
    return context != lambdaContexts.end() ? context->second.type : function.owner;
}

std::string Checker::described(const Function& function) const
{
    return lambdaContexts.contains(&function) ? "this function" : std::format("'{}'", function.name);
}

void Checker::enterLambdaContext(const Function& function)
{
    if (const auto context = lambdaContexts.find(&function); context != lambdaContexts.end())
    {
        body.locals = context->second.locals;
        body.outerLocals = body.locals.size();
        body.present = context->second.present;
    }
}

Expr* Checker::checkLambda(const LambdaExpr& node, const Type* wanted)
{
    std::vector<const Type*> parameters;
    if (wanted != nullptr && !wanted->isError() && !wanted->is(TypeKind::Function))
    {
        error(rangeOf(&node), "expected {}, found a function", quoted(wanted))
            .help("call the function with '(...)' if you want its result")
            .explain("type-mismatch");
        return errorExpr(rangeOf(&node));
    }
    if (wanted == nullptr || wanted->isError())
    {
        return checkLambda(node, parameters, nullptr);
    }
    if (wanted->parameters.size() != node.parameters.size())
    {
        error(rangeOf(&node), "this function has {} parameter{}, but one with {} is needed here", node.parameters.size(),
            node.parameters.size() == 1 ? "" : "s", wanted->parameters.size())
            .explain("wrong-arguments");
        return errorExpr(rangeOf(&node));
    }
    parameters.assign(wanted->parameters.begin(), wanted->parameters.end());
    return checkLambda(node, parameters, wanted->element, {const_cast<PassMode*>(wanted->modes.data()), wanted->modes.size()});
}

Expr* Checker::checkLambda(const LambdaExpr& node, const std::vector<const Type*>& parameters, const Type* result, List<PassMode> modes)
{
    const SourceRange range = rangeOf(&node);
    FunctionDecl*& declaration = lambdaDeclarations[&node];
    if (declaration == nullptr)
    {
        declaration = program.arena.create<FunctionDecl>();
        declaration->firstToken = node.firstToken;
        declaration->endToken = node.endToken;
        declaration->name = {"short function", node.firstToken};
        declaration->parameters = node.parameters;
        declaration->body = node.body;
    }
    Function& function = *declareFunction(*declaration, nullptr, false);
    const Function* const outer = body.function;
    function.outer = outer;
    const bool isInside = outer != nullptr && outer->declaration != nullptr && outer->module == module;
    const uint32_t start = isInside ? module->tree.source.tokens[outer->declaration->firstToken].range.begin : 0;
    function.linkName = std::format("{}.function{}", outer != nullptr ? outer->linkName : module->name, range.begin - start);
    if (currentArguments != nullptr)
    {
        function.arguments = *currentArguments;
    }
    function.ownsCaptures = node.isOwning;
    // It may run more than once, so nothing holds that it changes itself.
    const Facts before = body.present;
    forgetChanged(node.body);
    LambdaContext& context = lambdaContexts[&function];
    context = {currentType, body.locals, body.present, {}};
    body.present = before;
    function.isAbstract = (outer != nullptr && outer->isAbstract) || (currentType != nullptr && currentType->isAbstract);
    function.isIdentity = outer != nullptr && outer->isIdentity;
    if (!declareLambda(function, node, parameters, modes))
    {
        function.signature = function.check = State::Done; // Its parameters may have no types to look for.
        function.isBroken = true;
        return errorExpr(range);
    }
    if (result != nullptr)
    {
        function.result = result;
        function.success = result->is(TypeKind::Result) ? result->element : result;
        function.isFallible = result->is(TypeKind::Result);
    }
    function.signature = State::Done;
    checkBody(function); // While the types around it are known.
    if (function.isBroken || function.type == nullptr || function.type->isError())
    {
        return errorExpr(range);
    }
    // The function around this one may have to capture them first.
    for (const auto& [local, place] : context.captures)
    {
        if (!isUsable(local, place))
        {
            return errorExpr(range);
        }
        function.captures.push_back(local);
    }
    markUsed(function, range);
    Expr* value = make(function.captures.empty() ? ExprKind::Function : ExprKind::Closure,
        node.isOwning ? types.withOwnership(function.type, Ownership::Owned) : function.type, range);
    value->function = &function;
    return value;
}

bool Checker::declareLambda(Function& function, const LambdaExpr& node, const std::vector<const Type*>& parameters, List<PassMode> modes)
{
    for (size_t i = 0; i < node.parameters.size(); ++i)
    {
        const Parameter& parameter = node.parameters[i];
        if (parameter.type != nullptr)
        {
            declareParameter(function, parameter);
        }
        else
        {
            const Type* known = i < parameters.size() ? parameters[i] : nullptr;
            if (known == nullptr)
            {
                errorWithHint(rangeOf(parameter.name), std::format("the type of '{}' cannot be inferred here", parameter.name.text),
                    std::format("write it, as in '(int32 {}) => ...'", parameter.name.text))
                    .explain("cannot-infer");
                return false;
            }
            Local* local = program.arena.create<Local>();
            local->name = parameter.name.text;
            local->range = rangeOf(parameter.name);
            local->isParameter = true;
            local->type = known;
            local->mode = parameter.mode != PassMode::Read ? parameter.mode : i < modes.size() ? modes[i] : PassMode::Read;
            local->isMutable = local->mode == PassMode::Change;
            function.parameters.push_back(local);
            function.defaults.push_back(nullptr);
            noteLocal(local->range, *local);
        }
        const Local* local = function.parameters.back();
        if (local->name != "_" && findLocal(local->name) != nullptr)
        {
            error(local->range, "'{}' is already declared around this function", local->name)
                .help("choose another name")
                .explain("duplicate-name");
        }
    }
    return true;
}

Expr* Checker::thisValue(SourceRange range, bool isBase)
{
    Local* self = findLocal("this");
    if (self == nullptr)
    {
        errorWithHint(range, "'this' has no meaning here, because there is no object",
            body.function != nullptr && body.function->isStatic ? "remove 'static' from the method, or pass the object as a parameter"
                                                                : "'this' can be used only in methods and constructors of a type");
        return errorExpr(range);
    }
    if (!isUsable(self, range))
    {
        return errorExpr(range);
    }
    const Type* type = self->type;
    if (isBase)
    {
        const StructInfo* base = type->is(TypeKind::Struct) ? type->structure->base : nullptr;
        if (base == nullptr)
        {
            error(range, "{} has no base class", quoted(type))
                .help("name one behind it, as in 'class Circle : Shape'")
                .explain("base-class");
            return errorExpr(range);
        }
        type = base->type;
    }
    // A base class is at the start of the object.
    Expr* value = make(ExprKind::Local, type, range);
    value->local = self;
    return value;
}

bool Checker::isMember(std::string_view name)
{
    if (currentType == nullptr || currentType->type->is(TypeKind::Parameter))
    {
        return false;
    }
    if (!methodsOf(currentType->type, name).empty())
    {
        return true;
    }
    return currentType->type->is(TypeKind::Struct) && std::ranges::contains(currentType->type->structure->fields, name, &Field::name);
}

Expr* Checker::checkVariant(const Name& name, const Type* type, const CallExpr* call, SourceRange range)
{
    const auto checkData = [&]
    {
        for (const Node* argument : call != nullptr ? call->arguments : List<Node*>())
        {
            const auto* named = as<NamedArgument>(argument);
            checkValue(named != nullptr ? named->value : argument, nullptr);
        }
        return errorExpr(range);
    };
    if (isSuggested(name))
    {
        suggestVariants(type);
    }
    if (!name || (type != nullptr && type->isError()))
    {
        return checkData();
    }
    if (type == nullptr || !type->is(TypeKind::Enum))
    {
        if (type != nullptr)
        {
            error(range, "expected {}, found the value '.{}' of an enum", quoted(type), name.text).explain("type-mismatch");
        }
        else
        {
            errorWithHint(range, std::format("the enum of '.{}' cannot be inferred here", name.text),
                std::format("write its name in front, as in 'Color.{}'", name.text))
                .explain("cannot-infer");
        }
        return checkData();
    }
    resolveEnum(*type->enumeration);
    const int index = findVariant(*type->enumeration, name);
    if (index < 0)
    {
        return checkData();
    }
    const Variant& variant = type->enumeration->variants[static_cast<size_t>(index)];
    const size_t given = call != nullptr ? call->arguments.size() : 0;
    std::vector<const Node*> data;
    const List<Parameter> names = variant.declaration != nullptr ? variant.declaration->payload : List<Parameter>();
    for (size_t i = 0; i < given; ++i)
    {
        const auto* named = as<NamedArgument>(call->arguments[i]);
        data.push_back(named != nullptr ? named->value : call->arguments[i]);
        if (named == nullptr)
        {
            continue;
        }
        const auto found = std::ranges::find(names, named->name.text, [](const Parameter& each) { return each.name.text; });
        const auto place = static_cast<size_t>(found - names.begin());
        if (found == names.end() || place >= variant.payload.size())
        {
            std::string all;
            for (const Parameter& each : names)
            {
                all += std::format("{}'{}'", all.empty() ? "" : ", ", each.name.text);
            }
            errorWithHint(rangeOf(named->name), std::format("'{}' has no value named '{}'", name.text, named->name.text),
                all.empty() ? "" : std::format("its values are {}", all))
                .explain("wrong-arguments");
            return checkData();
        }
        if (place != i)
        {
            // In the order of the declaration, so that the code runs in the order in which it is written.
            errorWithHint(rangeOf(named->name),
                place < i ? std::format("the value '{}' is given twice", named->name.text)
                          : std::format("the value '{}' of '{}' is missing", names[i].name.text, name.text),
                place < i ? "remove one of them" : std::format("pass a value for '{}' before this one", names[i].name.text))
                .explain("wrong-arguments");
            return checkData();
        }
        noteData(rangeOf(named->name), variant, i);
    }
    if (given != variant.payload.size() || (call != nullptr && given == 0))
    {
        if (variant.payload.empty())
        {
            errorWithHint(range, std::format("'{}' holds no data", name.text), "remove the parentheses");
        }
        else
        {
            error(range, "'{}' holds {} value{}, but {} are given", name.text, variant.payload.size(),
                variant.payload.size() == 1 ? "" : "s", given)
                .help("give one argument for each value")
                .explain("wrong-arguments");
        }
        return checkData();
    }
    std::vector<Expr*> items;
    bool good = true;
    for (size_t i = 0; i < given; ++i)
    {
        Expr* item = coerce(checkValue(data[i], variant.payload[i]), variant.payload[i]);
        good &= item->kind != ExprKind::Error;
        items.push_back(item);
    }
    if (!good)
    {
        return errorExpr(range);
    }
    Expr* value = make(ExprKind::Variant, type, range);
    value->index = static_cast<uint64_t>(index);
    value->items = program.arena.copy(items);
    return value;
}

int Checker::findVariant(const EnumInfo& info, const Name& name)
{
    int found = -1;
    for (size_t i = 0; i < info.variants.size(); ++i)
    {
        if (info.variants[i].name != name.text)
        {
            continue;
        }
        if (found >= 0)
        {
            error(rangeOf(name), "more than one enum here has an error named '{}'", name.text)
                .help("write the name of the enum in front, as in 'LoadError.{}'", name.text);
            return -1;
        }
        found = static_cast<int>(i);
    }
    if (found < 0)
    {
        error(rangeOf(name), "'{}' has no value named '{}'", info.name, name.text)
            .helpText(meantVariant(info, name.text))
            .explain("unknown-member");
    }
    else
    {
        noteVariant(name, info.variants[static_cast<size_t>(found)]);
    }
    return found;
}

Expr* Checker::checkTry(const UnaryExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    const bool isAllowed = canFail(range, "try");
    Expr* value = checkValue(node.operand, wanted);
    if (value->type->isError() || !isAllowed)
    {
        return errorExpr(range);
    }
    if (!value->type->is(TypeKind::Result))
    {
        errorWithHint(range, "this cannot fail, so 'try' has no effect", "remove 'try'").explain("cannot-fail");
        return errorExpr(range);
    }
    if (!passError(value->type->failure, range))
    {
        return errorExpr(range);
    }
    return make(ExprKind::Try, value->type->element, range, value);
}

Expr* Checker::checkCatch(const CatchExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    Expr* value = settle(checkValue(node.value, wanted));
    const Type* type = value->type;
    const bool isResult = type->is(TypeKind::Result);
    if (!isResult && !type->isError())
    {
        error(value->range, "this cannot fail, so there is no error to catch")
            .help("remove 'catch' and what follows it")
            .explain("cannot-fail");
    }
    const Type* success = isResult ? type->element : types.error;
    Expr* result = make(ExprKind::Catch, success, range, value);
    const size_t scope = body.locals.size();
    const Block* block = as<Block>(node.fallback);
    checkBranches(
        {}, [] {},
        [&]
        {
            result->local = declareLocal(node.error, isResult ? type->failure : types.error, false);
            if (block == nullptr)
            {
                result->b = checkValue(node.fallback, isResult ? success : nullptr);
                return;
            }
            result->body = checkBlock(*block);
            if (body.isReachable && isResult && !success->is(TypeKind::Void) && !success->isError())
            {
                errorWithHint(rangeOf(node.fallback), "this block must provide a value or leave",
                    "end it with 'return', 'fail', 'break' or 'continue'")
                    .note("a value is needed when the call fails, and a block has none")
                    .explain("unhandled-error");
            }
        });
    body.locals.resize(scope);
    if (!isResult || success->isError())
    {
        return errorExpr(range);
    }
    if (result->b != nullptr)
    {
        const bool isNothing = success->is(TypeKind::Void) && (result->b->type->is(TypeKind::Void) || result->b->type->is(TypeKind::Never));
        if (!isNothing)
        {
            // `f() catch (_) null` can be null, and so can the value of another optional.
            const bool isOptional = result->b->kind == ExprKind::Null || result->b->type->is(TypeKind::Optional);
            if (isOptional && !success->is(TypeKind::Optional) && !success->is(TypeKind::Void))
            {
                result->type = types.optional(success);
            }
            result->b = coerce(result->b, result->type);
        }
        if (result->b->kind == ExprKind::Error)
        {
            return errorExpr(range);
        }
    }
    return result;
}

bool Checker::isUsable(Local* local, SourceRange range)
{
    const auto end = body.locals.begin() + static_cast<ptrdiff_t>(body.outerLocals);
    if (std::find(body.locals.begin(), end, local) == end)
    {
        return true;
    }
    if (const auto context = lambdaContexts.find(body.function); context != lambdaContexts.end())
    {
        auto& captures = context->second.captures;
        if (!std::ranges::contains(captures, local, &std::pair<Local*, SourceRange>::first))
        {
            captures.emplace_back(local, range);
        }
        return true;
    }
    errorWithHint(
        range, std::format("'{}' is known only while the program runs", local->name), "declare it with 'comptime val' to use it here")
        .explain("compile-time");
    return false;
}

bool Checker::isKnownName(std::string_view name)
{
    return findLocal(name) != nullptr || isMember(name) || findArgument(name) != nullptr || symbols().contains(name) ||
        coreSymbol(name) != nullptr;
}

Expr* Checker::checkName(const NameExpr& node)
{
    const SourceRange range = rangeOf(&node);
    const std::string_view name = node.name.text;
    if (name.empty())
    {
        ++errorsFound;
        return errorExpr(range);
    }
    if (name == "_")
    {
        error(range, "'_' has no value").help("give it a name if you need the value");
        return errorExpr(range);
    }
    if (Local* local = findLocal(name))
    {
        noteLocal(range, *local);
        if (local->constant != nullptr)
        {
            return globalValue(*local->constant, range);
        }
        if (!isUsable(local, range))
        {
            return errorExpr(range);
        }
        Expr* value = make(ExprKind::Local, local->type, range);
        value->local = local;
        return known(value);
    }
    if (isMember(name))
    {
        return memberByName(node.name, node.arguments, calledNode == &node, range);
    }
    if (isBuiltinFunction(name))
    {
        error(range, "'{}' is a built-in function and must be called", name).help("write '{}(...)'", name);
        return errorExpr(range);
    }
    if (const GenericArgument* argument = findArgument(name))
    {
        noteArgument(node.name, *argument);
        if (argument->value == nullptr)
        {
            error(range, "expected a value, found the type '{}'", name).explain("not-a-value");
            return errorExpr(range);
        }
        Expr* copy = program.arena.create<Expr>(*argument->value);
        copy->range = range;
        return copy;
    }
    const auto found = symbols().find(name);
    if (found == symbols().end())
    {
        if (Symbol* common = coreSymbol(name))
        {
            noteSymbol(node.name, *common, coreModuleOf(name));
            return symbolValue(*common, node.name, &node, node.arguments);
        }
        types.find(name) != nullptr
            ? error(range, "expected a value, found the type '{}'", name)
                  .help("a type is no value; write 'typeName<{}>()' for its name, or 'cast<{}>(...)' to convert one", name, name)
                  .explain("not-a-value")
            : error(range, "there is nothing named '{}' here", name).helpText(meantName(name)).explain("unknown-name");
        return errorExpr(range);
    }
    noteSymbol(node.name, found->second, module);
    return symbolValue(found->second, node.name, &node, node.arguments);
}

Expr* Checker::symbolValue(Symbol& symbol, const Name& name, const Node* node, List<Node*> arguments)
{
    const SourceRange range = rangeOf(node);
    if (symbol.functions.size() > 1)
    {
        errorWithHint(range, std::format("'{}' is ambiguous here, because {} functions have this name", name.text, symbol.functions.size()),
            std::format("write a short function that calls the right one, as in '(x) => {}(x)'", name.text))
            .explain("ambiguous-call");
        return errorExpr(range);
    }
    if (!symbol.functions.empty())
    {
        Function* function = withArguments(*symbol.functions[0], arguments, range);
        return function != nullptr ? functionValue(*function, range, calledNode == node) : errorExpr(range);
    }
    if (!arguments.empty() && symbol.generic == nullptr)
    {
        error(range, "'{}' is not generic, so it takes no type arguments", name.text)
            .help("remove the types between '<' and '>'")
            .explain("generic-arguments");
        return errorExpr(range);
    }
    if (symbol.global != nullptr)
    {
        return globalValue(*symbol.global, range);
    }
    if (symbol.value != nullptr)
    {
        if (symbol.isChangeable && !body.inUnsafe && !isVouchedFor(*symbol.value->a->a->function))
        {
            errorWithHint(range, std::format("using '{}' is unsafe, because all threads can change it at once", name.text),
                "write 'unsafe' before this, or before the import")
                .explain("thread-safety");
        }
        Expr* copy = program.arena.create<Expr>(*symbol.value);
        copy->range = range;
        return copy;
    }
    if (!symbol.problem.empty())
    {
        error(rangeOf(name), "'{}' cannot be used: {}", name.text, symbol.problem);
        return errorExpr(range);
    }
    symbol.isUsed = true;
    if (symbol.type != nullptr && symbol.type->isError())
    {
        return errorExpr(range);
    }
    error(range, "expected a value, found the {} '{}'",
        symbol.import != nullptr                                ? "module"
            : symbol.scope != nullptr && symbol.type == nullptr ? "namespace"
            : symbol.genericInCpp != nullptr                    ? "template"
                                                                : "type",
        name.text)
        .explain("not-a-value");
    return errorExpr(range);
}

void Checker::markUsed(Function& function, SourceRange range)
{
    if (!function.isUsed)
    {
        function.isUsed = foundUse = true;
        if (range.begin != range.end || !usePlaces.contains(&function))
        {
            usePlaces[&function] = {module, range, body.function};
        }
    }
}

Expr* Checker::functionValue(Function& function, SourceRange range, bool isCalled)
{
    markUsed(function, range);
    resolveSignature(function);
    if (function.type == nullptr && function.signature == State::Done)
    {
        // Its errors are known only after its body.
        if (function.check == State::Busy || bodyDepth > 200)
        {
            errorWithHint(range, std::format("the errors of '{}' cannot be inferred, because it calls itself", function.name),
                "name its error type, as in 'ParseError!int32'")
                .explain("cannot-infer");
            return errorExpr(range);
        }
        checkBody(function);
    }
    if (function.type == nullptr)
    {
        error(range, "the parameters of '{}' depend on '{}' itself", function.name, function.name);
        return errorExpr(range);
    }
    if (function.type->isError())
    {
        return errorExpr(range);
    }
    if (!isCalled && function.isVariadic)
    {
        error(range, "a function with '...' can only be called").help("write a short function that calls it");
        return errorExpr(range);
    }
    if (!isCalled && std::ranges::any_of(function.parameters, [](const Local* each) { return each->isSent || each->isShared; }))
    {
        error(range, "'{}' can only be called", function.name)
            .help("write a short function that calls it")
            .note("other threads use one of its arguments, and the type of a function does not show that")
            .explain("thread-safety");
        return errorExpr(range);
    }
    if (!isCalled && function.made != nullptr)
    {
        errorWithHint(range, std::format("'{}' can only be called", function.name), "write a short function that calls it")
            .note("it returns an object of C++");
        return errorExpr(range);
    }
    if (!isCalled && function.isUnsafe && !body.inUnsafe && !isVouchedFor(function))
    {
        errorWithHint(
            range, std::format("'{}' is unsafe, and the type of a function does not show that", function.name), "write 'unsafe' before it")
            .explain("unsafe-code");
    }
    if (function.success->is(TypeKind::Type) && (!isCalled || !body.buildsType))
    {
        errorWithHint(range, std::format("'{}' builds a type, so it cannot be used as a value", function.name),
            std::format("write 'type Name = comptime {}(...);' outside of all functions", function.name))
            .explain("compile-time");
        return errorExpr(range);
    }
    Expr* value = make(ExprKind::Function, function.type, range);
    value->function = &function;
    return value;
}

Expr* Checker::globalValue(Global& global, SourceRange range)
{
    resolveGlobal(global);
    if (global.state != State::Done)
    {
        error(range, "the value of '{}' depends on itself", global.name).help("give it a value that does not use '{}'", global.name);
        return errorExpr(range);
    }
    if (global.type->isError() || (global.value != nullptr && global.value->kind == ExprKind::Error))
    {
        return errorExpr(range);
    }
    if (global.isMutable && !body.inUnsafe && !isSharedSafely(global.type) && !isVouchedFor(&global))
    {
        errorWithHint(range, std::format("using '{}' is unsafe, because all threads can change it at once", global.name),
            "use a type such as 'Atomic' or 'Locked', or write 'unsafe' before this")
            .explain("thread-safety");
    }
    if (global.isExtern)
    {
        Expr* expr = make(ExprKind::Global, global.type, range);
        expr->global = &global;
        return expr;
    }
    // An immutable number is as good as a literal, for example as a length.
    const Expr* value = global.value;
    if (!global.isMutable && (value->kind == ExprKind::Integer || value->kind == ExprKind::Float))
    {
        Expr* copy = program.arena.create<Expr>(*value);
        copy->range = range;
        return copy;
    }
    if (value->kind == ExprKind::Unknown)
    {
        Expr* copy = program.arena.create<Expr>(*value);
        copy->range = range;
        return copy;
    }
    Expr* expr = make(ExprKind::Global, global.type, range);
    expr->global = &global;
    return expr;
}

bool Checker::isSharedSafely(const Type* type)
{
    return infoOf(type) != nullptr && hasInterface(*infoOf(type), "ThreadSafe") && isSendable(type);
}

Expr* Checker::followPointer(Expr* value)
{
    while (value->type->is(TypeKind::Pointer) || value->type->is(TypeKind::InterfacePointer))
    {
        const Type* target = value->type->element;
        if (isOpaque(target) || target->is(TypeKind::Void))
        {
            break;
        }
        if (value->type->isRaw() && !body.inUnsafe)
        {
            errorWithHint(value->range, "reading through a raw pointer is unsafe", "write 'unsafe' before it")
                .note("nobody checks whether it still points to a value")
                .explain("unsafe-code");
        }
        value = make(ExprKind::Dereference, target, value->range, value);
    }
    return value;
}

const Type* Checker::itemOf(const Type* type)
{
    TypeInfo* const info = infoOf(type);
    if (info == nullptr)
    {
        return nullptr;
    }
    if (type->is(TypeKind::Struct) && type->structure->isCpp)
    {
        const Headers::Items* items = headers.itemsOf(*type->structure);
        return items != nullptr ? items->element : nullptr;
    }
    resolveBases(*info);
    const auto found = std::ranges::find_if(info->interfaces, [&](const TypeInfo* one) { return isCore(*one, "Sequence"); });
    return found != info->interfaces.end() ? (*found)->arguments[0].type : nullptr;
}

Expr* Checker::viewOf(Expr* value)
{
    return itemOf(value->type) != nullptr ? callOperator("view", value, {}, value->range) : nullptr;
}

Expr* Checker::known(Expr* place)
{
    if (body.present.empty() || !place->type->is(TypeKind::Optional))
    {
        return place;
    }
    const std::optional<PlacePath> path = pathOf(place);
    return path && std::ranges::contains(body.present, *path) ? convert(place, Conversion::Unwrap, place->type->element) : place;
}

Expr* Checker::memberByName(const Name& name, List<Node*> arguments, bool isCalled, SourceRange range)
{
    const std::vector<Function*> methods = methodsOf(currentType->type, name.text);
    const bool needsThis = methods.empty() || std::ranges::any_of(methods, [](const Function* method) { return !method->isStatic; });
    if (!methods.empty() && !needsThis && !isCalled)
    {
        Function* function = methods.size() == 1 ? withArguments(*methods[0], arguments, range) : nullptr;
        if (methods.size() > 1)
        {
            error(range, "'{}' is ambiguous here, because {} methods have this name", name.text, methods.size())
                .help("call one of them with its arguments")
                .explain("ambiguous-call");
        }
        return function != nullptr ? functionValue(*function, range, false) : errorExpr(range);
    }
    if (findLocal("this") == nullptr)
    {
        errorWithHint(range, std::format("'{}' belongs to an object, and there is none here", name.text),
            body.function != nullptr && body.function->isStatic ? "remove 'static' from the method, or pass the object as a parameter"
                                                                : "'this' can be used only in methods and constructors of a type")
            .explain("static-method");
        return errorExpr(range);
    }
    return memberOf(thisValue(range), name, arguments, range);
}

Expr* Checker::checkMember(const MemberExpr& node)
{
    const SourceRange range = rangeOf(&node);
    const std::string_view name = node.name.text;
    if (name.empty())
    {
        ++errorsFound;
        checkValue(node.base, nullptr);
        return errorExpr(range);
    }
    if (isSuggested(node.name))
    {
        suggestMembers(node);
    }
    if (const Outside outside = asOutside(&node); outside.isOutside)
    {
        return outside.symbol != nullptr ? symbolValue(*outside.symbol, node.name, &node, node.arguments) : errorExpr(range);
    }
    if (const Type* type = asTypeName(node.base))
    {
        if (type->isError())
        {
            return errorExpr(range);
        }
        if (infoOf(type) != nullptr)
        {
            const std::vector<Function*> methods = methodsOf(type, name);
            if (methods.size() > 1 || (methods.size() == 1 && !methods[0]->isStatic))
            {
                errorWithHint(rangeOf(node.name),
                    methods.size() > 1 ? std::format("'{}' is ambiguous here, because {} methods have this name", name, methods.size())
                                       : std::format("'{}' is a method and needs an object", name),
                    "write a short function that calls it");
                return errorExpr(range);
            }
            if (!methods.empty())
            {
                noteMethod(node.name, *methods[0]);
                checkAccess(methods[0]->access, *methods[0]->owner, node.name);
                Function* function = withArguments(*methods[0], node.arguments, range);
                return function != nullptr ? functionValue(*function, range, false) : errorExpr(range);
            }
            if (type->is(TypeKind::Enum))
            {
                return checkVariant(node.name, type, nullptr, range);
            }
        }
        error(rangeOf(node.name), "{} has no static method '{}'", quoted(type), name)
            .helpText(meantMember(type, name))
            .explain("unknown-member");
        return errorExpr(range);
    }
    if (as<BaseExpr>(node.base) != nullptr)
    {
        return memberOf(thisValue(rangeOf(node.base), true), node.name, node.arguments, range);
    }
    return memberOf(settle(checkValue(node.base, nullptr)), node.name, node.arguments, range);
}

Expr* Checker::memberOf(Expr* base, const Name& member, List<Node*> arguments, SourceRange range)
{
    const std::string_view name = member.text;
    base = followPointer(base);
    const Type* type = base->type;
    if (type->isError())
    {
        return errorExpr(range);
    }
    if (type->isRow() && name == "length")
    {
        return lengthOf(type, range);
    }
    if (type->is(TypeKind::Vector))
    {
        const size_t index = name.size() == 1 ? std::string_view("xyzw").find(name) : std::string_view::npos;
        if (index < 4 && index < type->length)
        {
            return make(ExprKind::Element, type->element, range, base, typedInteger(APSInt(APInt(64, index), true), types.usize, range));
        }
    }
    if (type->is(TypeKind::Slice) && name == "length")
    {
        return make(ExprKind::Length, types.usize, range, base);
    }
    if (type->is(TypeKind::Slice) && name == "isEmpty")
    {
        Expr* length = make(ExprKind::Length, types.usize, range, base);
        return binaryOperation(BinaryOperator::Equal, length, typedInteger(APSInt(APInt(64, 0), true), types.usize, range), range);
    }
    if (type->is(TypeKind::Slice) && name == "pointer")
    {
        return make(ExprKind::Data, types.pointer(type->element, type->isMutable, Ownership::Raw), range, base);
    }
    if (type->is(TypeKind::Struct))
    {
        resolveStruct(*type->structure);
        const List<Field> fields = type->structure->fields;
        for (size_t i = 0; i < fields.size(); ++i)
        {
            if (fields[i].name == name)
            {
                return fieldOf(base, i, member, range);
            }
        }
        if (type->structure->hidden.contains(name))
        {
            error(rangeOf(member), "'{}' cannot be used: {}", name, type->structure->hidden.at(name));
            return errorExpr(range);
        }
    }
    if (const std::vector<Function*> methods = methodsOf(type, name); !methods.empty())
    {
        noteMethod(member, *methods[0]);
        checkAccess(methods[0]->access, *methods[0]->owner, member);
        if (methods[0]->kind == FunctionKind::Computed)
        {
            Candidates candidates{methods, base, arguments, std::string(name), rangeOf(member)};
            Arguments nothing;
            CallExpr* call = program.arena.create<CallExpr>();
            call->firstToken = member.token;
            call->endToken = member.token + 1;
            return callFunction(*methods[0], candidates, *call, nothing);
        }
        errorWithHint(rangeOf(member), std::format("'{}' is a method and must be called", name), std::format("write '{}()'", name))
            .note("a method without '()' is not a value");
        return errorExpr(range);
    }
    std::string hint;
    if (isOpaque(type))
    {
        hint = "only C knows what is in it; pass a pointer to it on to a function of C";
    }
    if (type->is(TypeKind::Result))
    {
        hint = "write 'try' before it to pass the error on, or 'catch (e) ...' after it to handle the error";
    }
    if (type->is(TypeKind::Optional))
    {
        hint = std::format("check it first, as in 'if ({} != null)', or give another value with '\?\?'", shown(base->range));
    }
    if (const std::string source = hint.empty() ? libraryModuleWith(name, toString(type)) : ""; !source.empty())
    {
        hint = std::format("write 'import {};' at the start of the file, which adds it", source);
    }
    hint = hint.empty() ? meantMember(type, name) : hint;
    if (hint.empty() && type->is(TypeKind::Array))
    {
        constexpr std::string_view OfList[] = {
            "add", "append", "push", "push_back", "insert", "remove", "removeAt", "removeLast", "pop", "clear"};
        hint = std::ranges::contains(OfList, name)
            ? std::format("use a 'List<{}>', which can grow and shrink; an array always has the same length", toString(type->element))
            : "";
    }
    const bool isHidden = type->is(TypeKind::Optional) || type->is(TypeKind::Result);
    Report report = errorWithHint(rangeOf(member),
        isHidden ? std::format("{} has no member '{}', because it may be {}", quoted(type), name,
                       type->is(TypeKind::Optional) ? "null" : "an error")
                 : std::format("{} has no member named '{}'", quoted(type), name),
        hint);
    report.explain(type->is(TypeKind::Optional) ? "optional" : type->is(TypeKind::Result) ? "unhandled-error" : "unknown-member");
    if (const TypeInfo* const info = infoOf(type); info != nullptr && info->origin != nullptr && !isHidden && info->module != nullptr)
    {
        const Node* const origin = info->origin;
        const auto* const structure = as<StructDecl>(origin);
        const auto* const enumeration = as<EnumDecl>(origin);
        const Name* const place = structure != nullptr ? &structure->name : enumeration != nullptr ? &enumeration->name : nullptr;
        if (place != nullptr && *place)
        {
            pointTo(report, info->module, info->module->tree.source.tokens[place->token].range,
                std::format("'{}' is declared here", info->name));
        }
    }
    return errorExpr(range);
}

Expr* Checker::fieldOf(Expr* base, size_t index, const Name& name, SourceRange range)
{
    StructInfo& info = *base->type->structure;
    const Field& field = info.fields[index];
    noteField(name, field, info);
    if (field.type->isError())
    {
        return errorExpr(range);
    }
    const StructInfo* owner = &info;
    while (owner->base != nullptr && index < owner->inheritedFields)
    {
        owner = owner->base;
    }
    checkAccess(field.access, *owner, name);
    if (field.isShared && !body.inUnsafe && (assignedNode == nullptr || rangeOf(assignedNode).end != range.end))
    {
        errorWithHint(range, std::format("reading '{}' is unsafe, because it is a field of a union", name.text), "write 'unsafe' before it")
            .note("it has a meaning only if this field was the last one that was written")
            .explain("union");
    }
    Expr* place = make(ExprKind::Field, field.type, range, base);
    place->index = index;
    return known(place);
}

std::vector<Function*> Checker::methodsOf(const Type* type, std::string_view name)
{
    std::vector<Function*> result;
    if (type->is(TypeKind::Struct) && type->structure->isCpp)
    {
        resolveStruct(*type->structure);
        headers.addMethods(*type->structure, name); // There can be hundreds of others.
    }
    for (TypeInfo* info = infoOf(type); info != nullptr;)
    {
        if (const auto found = info->methods.find(name); found != info->methods.end())
        {
            for (Function* method : found->second)
            {
                // What a class overrides hides the older one.
                const bool isHidden = std::ranges::any_of(result,
                    [&](Function* closer)
                    {
                        if (method->isTemplate || closer->isTemplate)
                        {
                            return false;
                        }
                        resolveSignature(*method);
                        resolveSignature(*closer);
                        return closer->type != nullptr && closer->type == method->type;
                    });
                if (!isHidden)
                {
                    result.push_back(method);
                }
            }
        }
        info = info->type->is(TypeKind::Struct) ? info->type->structure->base : nullptr;
        if (info != nullptr)
        {
            infoOf(info->type);
        }
    }
    return result;
}

const Type* Checker::asTypeName(const Node* node)
{
    if (const Outside outside = asOutside(node); outside.symbol != nullptr)
    {
        const Symbol& symbol = *outside.symbol;
        const bool isType = symbol.type != nullptr || symbol.alias != nullptr || symbol.generic != nullptr ||
            (symbol.genericInCpp != nullptr && symbol.functions.empty());
        const auto* member = as<MemberExpr>(node);
        return isType ? typeOf(*outside.symbol, member->name, outside.module, member->arguments) : nullptr;
    }
    const auto* name = as<NameExpr>(node);
    if (name == nullptr || findLocal(name->name.text) != nullptr || isMember(name->name.text))
    {
        return nullptr;
    }
    if (const GenericArgument* argument = findArgument(name->name.text))
    {
        noteArgument(name->name, *argument);
        return argument->type;
    }
    if (name->name.text == "Self" && currentType != nullptr)
    {
        noteBuiltin(name->name, NameKind::Type, currentType->type);
        return currentType->type;
    }
    if (const Type* builtin = types.find(name->name.text))
    {
        noteBuiltin(name->name, NameKind::Type, builtin);
        return builtin;
    }
    const auto found = symbols().find(name->name.text);
    const Symbol* symbol = found != symbols().end() ? &found->second : coreSymbol(name->name.text);
    if (symbol == nullptr || (symbol->type == nullptr && symbol->alias == nullptr && symbol->generic == nullptr))
    {
        return nullptr;
    }
    NamedType* named = program.arena.create<NamedType>();
    named->firstToken = node->firstToken;
    named->endToken = node->endToken;
    named->path = program.arena.copy(std::vector<Name>{name->name});
    named->arguments = name->arguments;
    return resolveNamed(*named);
}

Expr* Checker::checkIndex(const IndexExpr& node)
{
    const SourceRange range = rangeOf(&node);
    Expr* base = followPointer(settle(checkValue(node.base, nullptr)));
    const bool isOwn = base->type->isError() || !methodsOf(base->type, "[").empty();
    if (!isOwn && !base->type->isRow() && !base->type->is(TypeKind::Slice) && viewOf(base) == nullptr)
    {
        checkValue(node.index, nullptr);
        const std::string code = shown(base->range);
        error(base->range, "{} has no elements that an index could select", quoted(base->type))
            .helpText(!methodsOf(base->type, "get").empty()
                    ? std::format("write '{0}.get(key)' to read a value, or '{0}.set(key, value)' to store one", code)
                    : base->type->is(TypeKind::Optional) ? std::format("check first that '{}' is not null", code)
                                                         : "")
            .explain("index-range");
        return errorExpr(range);
    }
    Expr* index = isOwn ? checkValue(node.index, nullptr) : checkIndexValue(node.index);
    if (base->type->isError() || index->kind == ExprKind::Error)
    {
        return errorExpr(range);
    }
    if (Expr* view = methodsOf(base->type, "[").empty() ? viewOf(base) : nullptr)
    {
        base = view;
    }
    const Type* type = base->type;
    if (!methodsOf(type, "[").empty())
    {
        Expr* place = callOperator("[", base, {index}, range);
        return place != nullptr && place->type->is(TypeKind::Pointer) ? make(ExprKind::Dereference, place->type->element, range, place)
                                                                      : place;
    }
    if (type->isRow())
    {
        if (index->kind == ExprKind::Integer &&
            (index->integer->isNegative() || index->integer->getActiveBits() > 64 || index->integer->getZExtValue() >= type->length))
        {
            error(index->range, "this index is outside the {}, which has {} elements", type->is(TypeKind::Array) ? "array" : "vector",
                type->length)
                .help("use an index from 0 to {}", type->length == 0 ? 0 : type->length - 1)
                .note("the first element has the index 0, so the last one is one less than the length")
                .explain("index-range");
            return errorExpr(range);
        }
        return make(ExprKind::Element, type->element, range, base, index);
    }
    if (type->is(TypeKind::Slice))
    {
        return make(ExprKind::SliceElement, type->element, range, base, index);
    }
    error(base->range, "{} has no elements that an index could select", quoted(type));
    return errorExpr(range);
}

Expr* Checker::checkIndexValue(const Node* node)
{
    Expr* index = checkValue(node, types.usize);
    if (index->isUntyped && index->kind == ExprKind::Integer && !index->type->is(TypeKind::Character))
    {
        return coerce(index, types.usize);
    }
    index = settle(index);
    if (!isIntegral(index->type) && !index->type->isError())
    {
        error(index->range, "an index must be an integer, found {}", quoted(index->type))
            .help("convert it, as in 'cast<usize>(...)'")
            .explain("index-range");
        return errorExpr(index->range);
    }
    return index;
}

Expr* Checker::checkSlice(const SliceExpr& node, bool isMutable)
{
    const SourceRange range = rangeOf(&node);
    Expr* base = followPointer(settle(checkValue(node.base, nullptr)));
    Expr* low = node.low != nullptr ? checkIndexValue(node.low) : nullptr;
    Expr* high = node.high != nullptr ? checkIndexValue(node.high) : nullptr;
    if (Expr* view = viewOf(base))
    {
        base = view;
        if (isMutable)
        {
            makeChangeable(base);
        }
    }
    const Type* type = base->type;
    if (type->isError() || (low != nullptr && low->kind == ExprKind::Error) || (high != nullptr && high->kind == ExprKind::Error))
    {
        return errorExpr(range);
    }
    if (type->isRow())
    {
        if (!isPlace(base) && !isMutable)
        {
            base = temporary(base); // The checks of memory see to it that nobody keeps it too long.
        }
        else if (!isPlace(base))
        {
            errorWithHint(base->range,
                type->is(TypeKind::Array) ? "this array is a temporary value and has no address"
                                          : "this vector is a temporary value and has no address",
                "store it in a variable first");
            return errorExpr(range);
        }
        if ((isMutable && !requireMutable(base, "change")) || !requireAligned(base))
        {
            return errorExpr(range);
        }
        for (const Expr* bound : {low, high})
        {
            if (bound != nullptr && bound->kind == ExprKind::Integer &&
                (bound->integer->isNegative() || bound->integer->getActiveBits() > 64 || bound->integer->getZExtValue() > type->length))
            {
                error(bound->range, "this is outside the {}, which has {} elements", type->is(TypeKind::Array) ? "array" : "vector",
                    type->length)
                    .note("the end of a slice is the first element that is not part of it")
                    .explain("index-range");
                return errorExpr(range);
            }
        }
        base = make(ExprKind::ArraySlice, types.slice(type->element, isMutable), base->range, base);
    }
    else if (type->is(TypeKind::Slice))
    {
        if (isMutable && !type->isMutable)
        {
            errorWithHint(base->range, "this slice can only be read",
                std::format("the type would have to be '{}'", toString(types.slice(type->element, true))))
                .explain("immutable");
            return errorExpr(range);
        }
    }
    else
    {
        error(base->range, "{} has no elements that a slice could cover", quoted(type));
        return errorExpr(range);
    }
    Expr* slice = make(ExprKind::SliceOf, types.slice(type->element, isMutable), range, base, low);
    slice->c = high;
    return slice;
}

} // namespace tempra
