#include "c/Calls.h"
#include "semantic/Checker.h"

#include "c/Cache.h"

#include <algorithm>
#include <format>
#include <utility>

#include <llvm/ADT/SmallString.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>

namespace tempra
{

bool Checker::isBuiltinFunction(std::string_view name)
{
    constexpr std::string_view names[] = {
        "cast",
        "truncate",
        "bitCast",
        "sizeOf",
        "alignOf",
        "typeInfo",
        "typeName",
        "embed",
        "compileError",
        "uninitialized",
        "offset",
        "sliceFrom",
        "volatileRead",
        "volatileWrite",
        "expect",
        "moveOut",
        "moveInto",
        "destroy",
        "hashOf",
        "panic",
    };
    return std::ranges::contains(names, name);
}

Expr* Checker::checkCall(const CallExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    if (const auto* variant = as<VariantExpr>(node.callee))
    {
        return checkVariant(variant->name, wanted, &node, range);
    }
    if (const auto* dot = as<ImpliedType>(node.callee))
    {
        const Type* type = impliedType(*dot, wanted);
        return checkConstruction(node, type, rangeOf(dot));
    }
    if (as<ThisExpr>(node.callee) != nullptr || as<BaseExpr>(node.callee) != nullptr)
    {
        errorWithHint(rangeOf(node.callee), "another constructor must be called before the body",
            "write the call after the parameters, as in 'this(int32 size) : base(size)'")
            .explain("constructor");
        return errorExpr(range);
    }
    if (const auto* member = as<MemberExpr>(node.callee))
    {
        return checkMemberCall(node, *member, wanted);
    }
    const auto* name = as<NameExpr>(node.callee);
    if (name == nullptr || findLocal(name->name.text) != nullptr)
    {
        return callValue(node, settle(checkValue(node.callee, nullptr)));
    }
    if (isSuggested(name->name))
    {
        suggestNames(Suggestions::Place::Value, wanted);
    }
    if (isBuiltinFunction(name->name.text))
    {
        noteBuiltin(name->name, NameKind::Builtin, nullptr);
        return checkBuiltinCall(node, *name);
    }
    Candidates candidates{.written = name->arguments, .name = std::string(name->name.text), .range = rangeOf(name->name)};
    if (isMember(name->name.text))
    {
        candidates.functions = methodsOf(currentType->type, name->name.text);
        if (candidates.functions.empty() || candidates.functions[0]->kind == FunctionKind::Computed)
        {
            return callValue(node, memberByName(name->name, name->arguments, false, rangeOf(name)));
        }
        const bool isStatic = std::ranges::all_of(candidates.functions, &Function::isStatic);
        if (!isStatic && findLocal("this") != nullptr)
        {
            candidates.self = thisValue(candidates.range);
        }
        return callBest(std::move(candidates), node, wanted);
    }
    if (const Type* type = asTypeName(name))
    {
        return checkConstruction(node, type, candidates.range);
    }
    const auto found = symbols().find(name->name.text);
    Symbol* const symbol = found != symbols().end() ? &found->second : coreSymbol(name->name.text);
    if (symbol == nullptr || symbol->functions.empty())
    {
        return callValue(node, checkValue(node.callee, nullptr));
    }
    candidates.functions = symbol->functions;
    return callBest(std::move(candidates), node, wanted);
}

Expr* Checker::checkMemberCall(const CallExpr& node, const MemberExpr& member, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    if (!member.name)
    {
        return callValue(node, checkMember(member));
    }
    if (isSuggested(member.name))
    {
        suggestMembers(member);
    }
    Candidates candidates{.written = member.arguments, .name = std::string(member.name.text), .range = rangeOf(member.name)};
    if (const Outside outside = asOutside(&member); outside.isOutside)
    {
        if (outside.symbol == nullptr)
        {
            return callValue(node, errorExpr(range));
        }
        Symbol* symbol = outside.symbol;
        if (symbol->genericInCpp != nullptr && symbol->type == nullptr && !member.arguments.empty())
        {
            // 'x.vector<int32>()' names a type, and 'x.max<int32>(a, b)' functions.
            symbol = instantiateCpp(*symbol, member.name, outside.module, member.arguments);
            if (symbol == nullptr)
            {
                return callValue(node, errorExpr(range));
            }
            candidates.written = symbol->functions.empty() ? candidates.written : List<Node*>();
        }
        if (!symbol->functions.empty())
        {
            candidates.functions = symbol->functions;
            std::erase_if(candidates.functions, [&](const Function* each) { return !isVisible(each->access, *outside.module); });
            return callBest(std::move(candidates), node, wanted);
        }
        const Type* type = asTypeName(&member);
        return type != nullptr ? checkConstruction(node, type, candidates.range)
                               : callValue(node, symbolValue(*outside.symbol, member.name, &member, member.arguments));
    }
    if (const auto* name = as<NameExpr>(member.base); name != nullptr && (member.name.text == "of" || member.name.text == "getDefault"))
    {
        if (const Local* field = findFieldInfo(name->name.text))
        {
            return member.name.text == "of" ? checkFieldOf(node, field) : checkFieldDefault(node, field);
        }
    }
    if (const Type* type = asTypeName(member.base))
    {
        if (type->isError())
        {
            return callValue(node, errorExpr(range));
        }
        const bool isEnum = type->is(TypeKind::Enum);
        candidates.functions = infoOf(type) != nullptr ? methodsOf(type, member.name.text) : std::vector<Function*>();
        if (candidates.functions.empty())
        {
            if (isEnum)
            {
                return checkVariant(member.name, type, &node, range);
            }
            error(candidates.range, "{} has no static method '{}'", quoted(type), member.name.text).explain("unknown-member");
            return callValue(node, errorExpr(range));
        }
        return callBest(std::move(candidates), node, wanted);
    }
    const bool isBase = as<BaseExpr>(member.base) != nullptr;
    Expr* base = followPointer(isBase ? thisValue(rangeOf(member.base), true) : settle(checkValue(member.base, nullptr)));
    if (base->type->isError())
    {
        return callValue(node, base);
    }
    candidates.functions = methodsOf(base->type, member.name.text);
    if (candidates.functions.empty())
    {
        if (member.name.text == "format" && isWritable(base->type))
        {
            return checkFormatCall(node, base, base->type);
        }
    }
    if (candidates.functions.empty() && !hasField(base->type, member.name.text))
    {
        if (Candidates more = findExtensions(base, member); !more.functions.empty())
        {
            // The value becomes the first argument.
            auto* call = program.arena.create<CallExpr>(node);
            std::vector<Node*> arguments{member.base};
            arguments.insert(arguments.end(), node.arguments.begin(), node.arguments.end());
            call->arguments = program.arena.copy(arguments);
            call->hasReceiver = true;
            return callBest(std::move(more), *call, wanted);
        }
    }
    if (candidates.functions.empty() || candidates.functions[0]->kind == FunctionKind::Computed)
    {
        return callValue(node, memberOf(base, member.name, member.arguments, rangeOf(&member)));
    }
    candidates.self = base;
    candidates.isVirtual = !isBase;
    return callBest(std::move(candidates), node, wanted);
}

Checker::Candidates Checker::findExtensions(Expr* base, const MemberExpr& member)
{
    Candidates result{.written = member.arguments, .name = std::string(member.name.text), .range = rangeOf(member.name)};
    const auto found = extensions.find(member.name.text);
    if (found == extensions.end())
    {
        return result;
    }
    const auto isNear = [&](const Module* where)
    {
        return where == module || where == &set.core ||
            std::ranges::any_of(module->imports, [&](const auto& each) { return each.second == where; });
    };
    // Some are for the elements of a list, and others for the list itself.
    std::vector<Function*> readers;
    std::vector<Function*> changers;
    for (Function* function : found->second)
    {
        if (!isNear(function->module) || !isVisible(function->access, *function->module))
        {
            continue;
        }
        const Node* type = function->declaration->parameters[0].type;
        const auto* slice = as<SliceType>(type);
        const auto* named = as<NamedType>(type);
        const bool isText = named != nullptr && named->path.size() == 1 && named->path[0].text == "str";
        std::vector<Function*>& group = slice != nullptr && slice->ownership == Ownership::Borrowed ? slice->isMutable ? changers : readers
            : isText                                                                                ? readers
                                                                                                    : result.functions;
        group.push_back(function);
    }
    result.receiver = base;
    if (const Type* text = base->type; text == types.text || text == coreType("string"))
    {
        // Those that are only for texts are most likely meant, which matters while a call is not finished.
        std::ranges::stable_partition(
            readers, [](const Function* function) { return as<SliceType>(function->declaration->parameters[0].type) == nullptr; });
    }
    // One for exactly this type is better than one for all that work like slices.
    std::vector<Function*> own;
    std::ranges::copy_if(result.functions, std::back_inserter(own),
        [&](const Function* function)
        {
            const auto* named = as<NamedType>(function->declaration->parameters[0].type);
            const auto* structure = base->type->is(TypeKind::Struct) ? as<StructDecl>(base->type->structure->origin) : nullptr;
            return named != nullptr && structure != nullptr && named->path.back().text == structure->name.text;
        });
    if (!own.empty())
    {
        result.functions = std::move(own);
        return result;
    }
    const Type* item = base->type->isRow() ? base->type->element : base->type->is(TypeKind::Slice) ? nullptr : itemOf(base->type);
    if (item == nullptr || (readers.empty() && changers.empty()))
    {
        for (const auto& group : {readers, changers})
        {
            result.functions.insert(result.functions.end(), group.begin(), group.end());
        }
        return result;
    }
    const bool changes = readers.empty();
    result.functions = std::move(changes ? changers : readers);
    result.receiver = itemsOf(base, changes);
    return result;
}

Expr* Checker::itemsOf(Expr* base, bool isMutable)
{
    if (base->type->isRow())
    {
        base = isPlace(base) ? base : temporary(base);
        const bool isFine = (!isMutable || requireMutable(base, "change")) && requireAligned(base);
        return isFine ? make(ExprKind::ArraySlice, types.slice(base->type->element, isMutable), base->range, base) : errorExpr(base->range);
    }
    Expr* view = viewOf(base);
    if (view == nullptr)
    {
        return base;
    }
    return !isMutable || requireChangeableView(view) ? view : errorExpr(base->range);
}

bool Checker::hasField(const Type* type, std::string_view name)
{
    if (!type->is(TypeKind::Struct))
    {
        return false;
    }
    resolveStruct(*type->structure);
    return std::ranges::contains(type->structure->fields, name, &Field::name);
}

Expr* Checker::callValue(const CallExpr& node, Expr* callee)
{
    const SourceRange range = rangeOf(&node);
    if (callee->type->isError())
    {
        for (const Node* argument : node.arguments)
        {
            const auto* changed = as<VarArgument>(argument);
            checkValue(changed != nullptr ? changed->value : argument, nullptr);
        }
        return errorExpr(range);
    }
    if (!callee->type->is(TypeKind::Function))
    {
        error(callee->range, "{} is not a function and cannot be called", quoted(callee->type))
            .help("remove the parentheses if you want its value");
        return errorExpr(range);
    }
    if (callee->type->isRaw() && !body.inUnsafe)
    {
        errorWithHint(range, "calling a raw function is unsafe", "write 'unsafe' before the call")
            .note("a 'raw' function can come from C, and the compiler cannot check what it does")
            .explain("unsafe-code");
    }
    if (!callee->type->isRaw() && isPlace(callee) && !isExclusive(callee))
    {
        errorWithHint(callee->range, "this function can change its variables, but it can only be read here",
            "declare the variable that holds it with 'var', or call it in a method that ends with 'var'")
            .explain("immutable");
        return errorExpr(range);
    }
    std::vector<Expr*> arguments;
    if (!checkArguments(node, callee->type, nullptr, arguments, {}))
    {
        return errorExpr(range);
    }
    Expr* call = make(ExprKind::Call, callee->type->element, range, callee);
    call->items = program.arena.copy(arguments);
    return call;
}

Expr* Checker::callBest(Candidates candidates, const CallExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    Arguments given;
    if (candidates.receiver != nullptr)
    {
        given.push_back(candidates.receiver);
    }
    std::vector<Function*>& functions = candidates.functions;
    const CallExpr* arranged = &node;
    const auto note = [&](const Function& picked)
    {
        if (picked.isExtension && picked.module != module && picked.module != &set.core)
        {
            // The import is there for this function, even if its name is nowhere.
            for (auto& [name, symbol] : symbols())
            {
                symbol.isUsed |= std::ranges::any_of(
                    module->imports, [&](const auto& each) { return each.first == symbol.import && each.second == picked.module; });
            }
        }
        if (noted != nullptr && picked.kind == FunctionKind::Plain)
        {
            noteUse(candidates.range, definitionOf(picked));
        }
    };
    if (functions.size() == 1)
    {
        note(*functions[0]);
    }
    if (functions.size() == 1 && functions[0]->isTemplate && candidates.written.size() == functions[0]->declaration->generics.size())
    {
        Function* function = withArguments(*functions[0], candidates.written, candidates.range);
        arranged = function != nullptr ? arrange(node, *function, given, true) : nullptr;
        return arranged != nullptr ? callFunction(*function, candidates, *arranged, given) : errorExpr(range);
    }
    if (functions.size() == 1 && !functions[0]->isTemplate)
    {
        if (!candidates.written.empty())
        {
            error(candidates.range, "'{}' is not generic, so it takes no type arguments", candidates.name)
                .help("remove the types between '<' and '>'")
                .explain("generic-arguments");
            return errorExpr(range);
        }
        arranged = arrange(node, *functions[0], given, true);
        return arranged != nullptr ? callFunction(*functions[0], candidates, *arranged, given) : errorExpr(range);
    }
    given = checkEarly(node, candidates.receiver);
    if (std::ranges::any_of(given, [](const Expr* value) { return value != nullptr && value->kind == ExprKind::Error; }))
    {
        note(*functions[0]);
        return errorExpr(range);
    }
    Function* function = nullptr;
    if (functions.size() == 1)
    {
        arranged = arrange(node, *functions[0], given, true);
        function = arranged != nullptr ? inferArguments(*functions[0], *arranged, candidates.written, wanted, given) : nullptr;
    }
    else
    {
        std::tie(function, arranged) = pickOverload(candidates, node, wanted, given);
        if (function != nullptr && hasNames(node))
        {
            Arguments early = given;
            arrange(node, *function, early, true); // Tells the editor what the names mean.
        }
    }
    note(function != nullptr ? *function : *functions[0]);
    return function != nullptr ? callFunction(*function, candidates, *arranged, given) : errorExpr(range);
}

bool Checker::hasNames(const CallExpr& node)
{
    return !node.arguments.empty() && as<NamedArgument>(node.arguments.back()) != nullptr;
}

const CallExpr* Checker::arrange(const CallExpr& node, Function& function, Arguments& given, bool reports)
{
    if (!hasNames(node))
    {
        return &node;
    }
    // A generic function has no parameters yet, only their declarations.
    const bool isTemplate = function.isTemplate;
    if (!isTemplate)
    {
        resolveSignature(function);
    }
    const size_t count = isTemplate ? function.declaration->parameters.size() : function.parameters.size();
    const auto nameOf = [&](size_t i) { return isTemplate ? function.declaration->parameters[i].name.text : function.parameters[i]->name; };
    const auto hasDefault = [&](size_t i)
    { return isTemplate ? function.declaration->parameters[i].defaultValue != nullptr : function.defaults[i] != nullptr; };
    const auto explain = [&](Report report)
    {
        report.explain("wrong-arguments");
        pointTo(report, function, std::format("'{}' is declared here", function.name));
    };
    std::vector<Node*> arguments;
    Arguments values;
    std::vector<const NamedArgument*> names; // Of each parameter up to now. Null for one without.
    for (size_t i = 0; i < node.arguments.size(); ++i)
    {
        Node* argument = node.arguments[i];
        const auto* named = as<NamedArgument>(argument);
        if (named != nullptr)
        {
            size_t place = 0;
            while (place < count && nameOf(place) != named->name.text)
            {
                ++place;
            }
            const std::string_view name = named->name.text;
            const SourceRange range = rangeOf(named->name);
            if (place == count)
            {
                if (reports)
                {
                    std::string list;
                    for (size_t each = arguments.size(); each < count; ++each)
                    {
                        list += std::format("{}'{}'", list.empty() ? "" : ", ", nameOf(each));
                    }
                    explain(error(range, "'{}' has no parameter named '{}'", function.name, name)
                                .help("{}",
                                    list.empty() ? "remove this argument, because all parameters have one"
                                                 : std::format("the parameters that follow here are {}", list)));
                }
                return nullptr;
            }
            if (place < arguments.size())
            {
                if (reports)
                {
                    const bool isWritten = as<OmittedArgument>(arguments[place]) == nullptr;
                    const auto next = std::ranges::find_if(names.begin() + static_cast<std::ptrdiff_t>(place), names.end(),
                        [](const NamedArgument* each) { return each != nullptr; });
                    explain(isWritten ? error(range, "the parameter '{}' gets two arguments", name).help("remove one of them")
                                      : error(range, "'{}' must be written before '{}'", name, (*next)->name.text)
                                            .help("move it to the front")
                                            .note("arguments are written in the order of the parameters, so that a call reads the same everywhere"));
                }
                return nullptr;
            }
            for (; arguments.size() < place; arguments.push_back(program.arena.create<OmittedArgument>()))
            {
                if (!hasDefault(arguments.size()))
                {
                    if (reports)
                    {
                        const std::string_view missing = nameOf(arguments.size());
                        explain(error(range, "the argument for the parameter '{}' is missing", missing)
                                    .help("pass a value for '{}' before this one", missing));
                    }
                    return nullptr;
                }
                values.push_back(nullptr);
                names.push_back(nullptr);
            }
            if (reports && noted != nullptr)
            {
                noteParameter(range, function, place);
            }
            argument = named->value;
        }
        arguments.push_back(argument);
        values.push_back(i < given.size() ? given[i] : nullptr);
        names.push_back(named);
    }
    auto* call = program.arena.create<CallExpr>(node);
    call->arguments = program.arena.copy(arguments);
    given = std::move(values);
    return call;
}

Checker::Arguments Checker::checkEarly(const CallExpr& node, Expr* receiver)
{
    Arguments given;
    for (const Node* argument : node.arguments)
    {
        if (receiver != nullptr && given.empty())
        {
            given.push_back(receiver);
            continue;
        }
        if (const auto* named = as<NamedArgument>(argument))
        {
            argument = named->value;
        }
        const bool waits = needsType(argument) || as<LambdaExpr>(argument) != nullptr || as<ArrayLiteral>(argument) != nullptr ||
            as<ArrayFill>(argument) != nullptr;
        const auto* changed = as<VarArgument>(argument);
        given.push_back(changed != nullptr ? checkPlace(changed->value) : waits ? nullptr : checkValue(argument, nullptr));
    }
    // Generic code learns the type of the elements from a list.
    return given;
}

bool Checker::hasModes(const LambdaExpr& lambda, std::span<const PassMode> modes)
{
    return std::ranges::equal(lambda.parameters, modes,
        [](const Parameter& each, PassMode mode) { return each.type == nullptr || modeOf(each.mode, each.type) == mode; });
}

bool Checker::mayTake(const FunctionDecl& generic, const CallExpr& node)
{
    for (size_t i = 0; i < std::min(node.arguments.size(), generic.parameters.size()); ++i)
    {
        const auto* lambda = as<LambdaExpr>(node.arguments[i]);
        const auto* wanted = as<FunctionType>(generic.parameters[i].type);
        if (lambda == nullptr || wanted == nullptr)
        {
            continue;
        }
        std::vector<PassMode> modes;
        for (const ParameterType& each : wanted->parameters)
        {
            modes.push_back(modeOf(each.mode, each.type));
        }
        if (!hasModes(*lambda, modes))
        {
            return false;
        }
    }
    return true;
}

int Checker::distanceTo(const Node* node, const Expr* value, const Local& parameter, bool isReceiver)
{
    constexpr int never = -1;
    const Type* const type = parameter.type;
    const Type* inner = type->is(TypeKind::Optional) ? type->element : type;
    const bool changes = isReceiver ? parameter.mode == PassMode::Change : as<VarArgument>(node) != nullptr;
    if (type->isError() || changes != (parameter.mode == PassMode::Change))
    {
        return type->isError() ? 0 : never;
    }
    if (value == nullptr)
    {
        if (const auto* lambda = as<LambdaExpr>(node))
        {
            return inner->is(TypeKind::Function) && hasModes(*lambda, inner->modes) ? 1 : never;
        }
        if (const auto* list = as<ArrayLiteral>(node); list != nullptr && !list->keys.empty())
        {
            const auto* declaration =
                inner->is(TypeKind::Struct) && inner->info == nullptr ? as<StructDecl>(inner->structure->origin) : nullptr;
            return declaration != nullptr && inner->structure->module == &set.core && declaration->name.text == "Map" ? 1 : never;
        }
        if (as<ArrayLiteral>(node) != nullptr || as<ArrayFill>(node) != nullptr)
        {
            return inner->is(TypeKind::Array) || (inner->is(TypeKind::Slice) && !inner->isMutable) ? 1 : never;
        }
        if (dotOf(node) != nullptr)
        {
            return mayImply(node, inner) ? 1 : never;
        }
        const auto* call = as<CallExpr>(node);
        const auto* variant = as<VariantExpr>(call != nullptr ? call->callee : node);
        if (!inner->is(TypeKind::Enum))
        {
            return never;
        }
        resolveEnum(*inner->enumeration);
        return std::ranges::contains(inner->enumeration->variants, variant->name.text, &Variant::name) ? 1 : never;
    }
    if (changes)
    {
        const bool isBehind = value->type->is(TypeKind::Pointer) && value->type->element == type;
        return value->type == type ? 0 : isBehind ? 1 : never;
    }
    if (value->type == type && !value->isUntyped)
    {
        return 0;
    }
    if (type == coreType("Format") && as<LiteralExpr>(node) != nullptr && isText(*as<LiteralExpr>(node)))
    {
        return value->kind == ExprKind::String ? 2 : 0;
    }
    const Quiet quiet(*this);
    Expr* copy = program.arena.create<Expr>(*value);
    if (parameter.mode == PassMode::Read && lendText(copy, type) != nullptr)
    {
        return 2;
    }
    const Expr* fitting = tryCoerce(copy, type);
    if (fitting == nullptr || fitting->kind == ExprKind::Error)
    {
        return never;
    }
    if (value->isUntyped)
    {
        const Expr* natural = settle(program.arena.create<Expr>(*value));
        const bool isWhole = value->kind == ExprKind::Integer;
        return natural->type == type ? 0 : inner->is(TypeKind::Float) == !isWhole && inner == type ? 1 : 2;
    }
    return type->is(TypeKind::Optional) && !value->type->is(TypeKind::Optional) ? 2 : 1;
}

namespace
{

/// Finds out which one of two generic functions says more about its parameters. `[]T` says
/// more than `T`, and so does `T` with an interface that it needs.
struct Precision
{
    const FunctionDecl& first;
    const FunctionDecl& second;
    bool isFirstMore = false;
    bool isSecondMore = false;

    static const GenericParameter* genericOf(const Node* node, const FunctionDecl& function)
    {
        const auto* type = as<NamedType>(node);
        const auto* value = as<NameExpr>(node);
        const bool isPlain = type != nullptr ? type->path.size() == 1 && type->arguments.empty() : value != nullptr;
        if (!isPlain)
        {
            return nullptr;
        }
        const std::string_view name = type != nullptr ? type->path[0].text : value->name.text;
        const auto found = std::ranges::find(function.generics, name, [](const GenericParameter& each) { return each.name.text; });
        return found != function.generics.end() ? &*found : nullptr;
    }

    void compare(const Node* a, const Node* b)
    {
        if (a == nullptr || b == nullptr)
        {
            return;
        }
        const GenericParameter* anyA = genericOf(a, first);
        const GenericParameter* anyB = genericOf(b, second);
        if (anyA != nullptr || anyB != nullptr)
        {
            isFirstMore |= anyB != nullptr && (anyA == nullptr || (!anyA->bounds.empty() && anyB->bounds.empty()));
            isSecondMore |= anyA != nullptr && (anyB == nullptr || (!anyB->bounds.empty() && anyA->bounds.empty()));
        }
        else if (a->kind == b->kind)
        {
            compareParts(a, b);
        }
    }

    void compareParts(const Node* a, const Node* b)
    {
        if (const auto* pointer = as<PointerType>(a))
        {
            compare(pointer->target, as<PointerType>(b)->target);
        }
        else if (const auto* slice = as<SliceType>(a))
        {
            compare(slice->element, as<SliceType>(b)->element);
        }
        else if (const auto* array = as<ArrayType>(a))
        {
            compare(array->length, as<ArrayType>(b)->length);
            compare(array->element, as<ArrayType>(b)->element);
        }
        else if (const auto* optional = as<OptionalType>(a))
        {
            compare(optional->value, as<OptionalType>(b)->value);
        }
        else if (const auto* result = as<ResultType>(a))
        {
            compare(result->error, as<ResultType>(b)->error);
            compare(result->value, as<ResultType>(b)->value);
        }
        else if (const auto* named = as<NamedType>(a); named != nullptr && named->arguments.size() == as<NamedType>(b)->arguments.size())
        {
            for (size_t i = 0; i < named->arguments.size(); ++i)
            {
                compare(named->arguments[i], as<NamedType>(b)->arguments[i]);
            }
        }
    }
};

/// Whether one of two generic functions that both take the arguments was written for fewer types.
bool isMorePrecise(const FunctionDecl& first, const FunctionDecl& second)
{
    Precision precision{first, second};
    for (size_t i = 0; i < std::min(first.parameters.size(), second.parameters.size()); ++i)
    {
        precision.compare(first.parameters[i].type, second.parameters[i].type);
    }
    return precision.isFirstMore && !precision.isSecondMore;
}

} // namespace

std::pair<Function*, const CallExpr*> Checker::pickOverload(
    const Candidates& candidates, const CallExpr& node, const Type* wanted, Arguments& given)
{
    const SourceRange range = rangeOf(&node);

    struct Fit
    {
        Function* function;
        bool isGeneric;
        std::vector<int> distances;
        Arguments given;
        int farness; ///< Of extension functions: 0 in this module, 1 in an imported one, and 2 in the core.
        const CallExpr* call = nullptr; ///< With an argument for each parameter.
    };

    std::vector<Fit> fits;
    std::vector<std::pair<Function*, const CallExpr*>> likely; // Generic ones, which take such short functions.
    for (Function* function : candidates.functions)
    {
        const int farness = !function->isExtension || function->module == module ? 0 : function->module == &set.core ? 2 : 1;
        Fit fit{function, function->isTemplate, {}, given, farness};
        const bool isCallable =
            candidates.self != nullptr || function->isStatic || function->owner == nullptr || function->kind == FunctionKind::Constructor;
        if (!isCallable || (!candidates.written.empty() && !function->isTemplate))
        {
            continue;
        }
        fit.call = arrange(node, *function, fit.given, false);
        if (fit.call == nullptr)
        {
            continue;
        }
        if (function->isTemplate)
        {
            if (!mayTake(*function->declaration, *fit.call))
            {
                continue;
            }
            likely.emplace_back(function, fit.call);
            const Quiet quiet(*this);
            fit.function = inferArguments(*function, *fit.call, candidates.written, wanted, fit.given);
        }
        if (fit.function == nullptr)
        {
            continue;
        }
        resolveSignature(*fit.function);
        const std::vector<Local*>& parameters = fit.function->parameters;
        const std::vector<Expr*> values = fit.given;
        bool isGood = values.size() <= parameters.size();
        for (size_t i = 0; i < parameters.size() && isGood; ++i)
        {
            const Node* argument = i < fit.call->arguments.size() ? fit.call->arguments[i] : nullptr;
            if (i >= values.size() || as<OmittedArgument>(argument) != nullptr)
            {
                isGood = fit.function->defaults[i] != nullptr;
                continue;
            }
            fit.distances.push_back(distanceTo(argument, values[i], *parameters[i], candidates.receiver != nullptr && i == 0));
            isGood = fit.distances.back() >= 0;
        }
        if (isGood)
        {
            fits.push_back(std::move(fit));
        }
    }
    const auto isBetter = [](const Fit& a, const Fit& b)
    {
        bool isCloser = false;
        for (size_t i = 0; i < a.distances.size(); ++i)
        {
            if (a.distances[i] > b.distances[i])
            {
                return false;
            }
            isCloser |= a.distances[i] < b.distances[i];
        }
        if (isCloser)
        {
            return true;
        }
        if (a.farness != b.farness)
        {
            return a.farness < b.farness;
        }
        // The one that was written for these types, and without defaults.
        if (a.isGeneric != b.isGeneric)
        {
            return b.isGeneric;
        }
        if (a.isGeneric && isMorePrecise(*a.function->declaration, *b.function->declaration))
        {
            return true;
        }
        return a.function->parameters.size() < b.function->parameters.size() &&
            !(a.isGeneric && isMorePrecise(*b.function->declaration, *a.function->declaration));
    };
    for (Fit& fit : fits)
    {
        if (std::ranges::all_of(fits, [&](const Fit& other) { return &other == &fit || isBetter(fit, other); }))
        {
            given = std::move(fit.given);
            // What failed was only tried out. The call checks it again and reports it.
            std::ranges::replace_if(given, [](const Expr* value) { return value != nullptr && value->kind == ExprKind::Error; }, nullptr);
            return {fit.function, fit.call};
        }
    }
    if (fits.empty() && likely.size() == 1)
    {
        // A mistake inside of a short function says more than a list of functions.
        const size_t before = errorsFound;
        const auto& [function, call] = likely.front();
        Arguments values = given;
        inferArguments(*function, *arrange(node, *function, values, false), candidates.written, wanted, values);
        if (errorsFound != before)
        {
            return {nullptr, call};
        }
    }
    std::string list;
    size_t count = 0;
    const auto show = [&](Function& function)
    {
        resolveSignature(function);
        if (count++ < 3)
        {
            list += std::format("{}'{}'", list.empty() ? "" : " or ", signatureOf(function));
        }
    };
    if (fits.empty())
    {
        std::ranges::for_each(candidates.functions, [&](Function* function) { show(*function); });
        std::string described;
        for (size_t i = candidates.receiver != nullptr ? 1 : 0; i < given.size(); ++i)
        {
            const Expr* const value = given[i];
            described += std::format("{}{}", described.empty() ? "" : ", ",
                value == nullptr || value->type == nullptr || value->type->isError() ? "..." : describe(value));
        }
        Report report = errorWithHint(range, std::format("no '{}' takes these arguments", candidates.name),
            std::format("{} {}{}", "use arguments that fit", list, count > 3 ? " and more" : ""));
        report.explain("wrong-arguments");
        if (!described.empty())
        {
            report.note("the arguments are {}", described);
        }
        if (candidates.functions.size() == 1)
        {
            pointTo(report, *candidates.functions[0], std::format("'{}' is declared here", candidates.name));
        }
    }
    else
    {
        std::ranges::for_each(fits, [&](const Fit& fit) { show(*fit.function); });
        errorWithHint(range, std::format("this call of '{}' is ambiguous", candidates.name),
            std::ranges::any_of(node.arguments, [](const Node* each) { return dotOf(each) != nullptr; })
                ? "write the name of the type instead of the '.', so that only one of them fits"
                : "convert an argument, as in 'cast<int32>(x)', so that only one of them fits")
            .note("these functions fit equally well: {}", list)
            .explain("ambiguous-call");
    }
    return {nullptr, &node};
}

bool Checker::allowsThis(const Function& method, Expr* self, SourceRange range)
{
    if (method.self->mode == PassMode::Read)
    {
        return true;
    }
    if (method.self->mode == PassMode::Change)
    {
        return requireMutable(self, std::format("call '{}' on", method.name));
    }
    if (self->type->is(TypeKind::Struct) && self->type->structure->isClass)
    {
        const bool isOwned = self->kind == ExprKind::Dereference && self->a->type->isOwned();
        if (!isOwned)
        {
            error(range, "'{}' takes over its object, but the object is only borrowed here", method.name)
                .help("call it on a variable that owns the object, or call it on a copy")
                .explain("moved-value");
        }
        return isOwned;
    }
    return true;
}

Expr* Checker::callFunction(Function& function, const Candidates& candidates, const CallExpr& node, Arguments& given)
{
    const SourceRange range = rangeOf(&node);
    if (function.owner != nullptr)
    {
        const Name name{function.name, node.firstToken};
        if (!isVisible(function.access, *function.owner->module) || function.access == Access::Protected)
        {
            checkAccess(function.access, *function.owner, name);
        }
    }
    resolveSignature(function);
    if (function.signature != State::Done)
    {
        error(candidates.range, "the parameters of '{}' depend on '{}' itself", function.name, function.name)
            .help("write the types of the parameters without using the function");
        return errorExpr(range);
    }
    const bool hasSelf = !function.isStatic && function.owner != nullptr && function.kind != FunctionKind::Constructor;
    if (hasSelf && candidates.self == nullptr)
    {
        errorWithHint(candidates.range, std::format("'{}' is a method and needs an object", function.name),
            std::format("call it on a value of the type, as in 'value.{}(...)'", function.name))
            .explain("static-method");
        return errorExpr(range);
    }
    if (!hasSelf && candidates.self != nullptr && function.owner != nullptr)
    {
        errorWithHint(candidates.range, std::format("'{}' is static and cannot be called on an object", function.name),
            std::format("call it as '{}.{}(...)'", function.owner->name, function.name))
            .explain("static-method");
        return errorExpr(range);
    }
    if (function.isUnsafe && !body.inUnsafe && !isVouchedFor(function))
    {
        errorWithHint(range, std::format("calling '{}' is unsafe", candidates.name),
            !function.isExtern              ? "write 'unsafe' before the call"
                : function.module->isCpp    ? "write 'unsafe' before the call, or before the import for all calls"
                : function.module->isHeader ? "write 'unsafe' before the call, or before the import for all calls"
                                            : "write 'unsafe' before the call")
            .note("{}",
                !function.isExtern           ? "a function that is declared 'unsafe' has rules that the compiler cannot check"
                    : function.module->isCpp ? "the compiler cannot check how long C++ keeps an address"
                                             : "the compiler cannot check what C does with a pointer")
            .explain("unsafe-code");
    }
    if (hasSelf && !allowsThis(function, candidates.self, candidates.range))
    {
        return errorExpr(range);
    }
    std::vector<const Type*> parameters;
    std::vector<PassMode> modes;
    for (const Local* parameter : function.parameters)
    {
        parameters.push_back(parameter->type);
        modes.push_back(parameter->mode);
    }
    if (std::ranges::any_of(parameters, &Type::isError))
    {
        return errorExpr(range);
    }
    std::vector<Expr*> arguments;
    const bool isGood = checkArguments(node, types.function(types.voidType, parameters, modes), &function, arguments, given);
    if (hasSelf && function.self->mode != PassMode::Read)
    {
        forget(candidates.self, true);
    }
    if (!isGood)
    {
        return errorExpr(range);
    }
    Expr* callee = functionValue(function, candidates.range, true);
    if (callee->kind == ExprKind::Error)
    {
        return errorExpr(range);
    }
    Expr* call = make(ExprKind::Call, function.result, range, callee, hasSelf ? candidates.self : nullptr);
    call->items = program.arena.copy(arguments);
    if (function.made != nullptr)
    {
        // The object has to stay where C++ makes it.
        const Type* failure = function.isFallible ? function.result->failure : nullptr;
        const Type* pointer = types.pointer(function.made, true, Ownership::Owned);
        call->type = failure != nullptr ? types.result(function.made, failure) : function.made;
        return make(ExprKind::New, failure != nullptr ? types.result(pointer, failure) : pointer, range, call);
    }
    const bool isInterface = function.owner != nullptr && function.owner->type->is(TypeKind::Interface);
    if (isInterface)
    {
        if (const std::string_view reason = whyStatic(function); !reason.empty())
        {
            errorWithHint(candidates.range,
                std::format("'{}' cannot be called through '{}': {}", function.name, function.owner->name, reason),
                std::format("call it in a generic function with a parameter 'T : {}'", function.owner->name))
                .explain("interface-value");
            return errorExpr(range);
        }
        const std::vector<Function*>& slots = static_cast<const InterfaceInfo&>(*function.owner).slots;
        call->kind = ExprKind::CallMethod;
        call->index = static_cast<uint64_t>(std::ranges::find(slots, &function) - slots.begin());
    }
    else if (function.isVirtual && candidates.isVirtual && hasSelf && Layouts::hasHeader(*function.owner->type->structure))
    {
        checkSlots(*function.owner->type->structure);
        call->kind = ExprKind::CallMethod;
        call->index = function.slot;
    }
    return call;
}

Expr* Checker::callOperator(std::string_view name, Expr* self, const std::vector<Expr*>& arguments, SourceRange range)
{
    Candidates candidates{.self = self, .name = std::format("operator {}", name == "[" ? "[]" : name), .range = range};
    const auto countOf = [](const Function* method)
    { return method->declaration != nullptr ? method->declaration->parameters.size() : method->parameters.size(); };
    for (Function* method : methodsOf(self->type, name))
    {
        // A '-' can have one side or two. What changes the value is chosen when
        // that is needed.
        const PassMode receiver = method->declaration != nullptr ? method->declaration->receiver : method->self->mode;
        if (countOf(method) == arguments.size() && (receiver == PassMode::Read || name != "["))
        {
            candidates.functions.push_back(method);
        }
    }
    if (candidates.functions.empty())
    {
        candidates.functions = methodsOf(self->type, name);
        std::erase_if(candidates.functions, [&](const Function* method) { return countOf(method) != arguments.size(); });
    }
    if (candidates.functions.empty())
    {
        return nullptr;
    }
    CallExpr& node = *program.arena.create<CallExpr>();
    const auto& tokens = module->tree.source.tokens;
    const auto at = [&](uint32_t offset)
    {
        return static_cast<uint32_t>(
            std::ranges::lower_bound(tokens, offset, {}, [](const Token& token) { return token.range.begin; }) - tokens.begin());
    };
    node.firstToken = at(range.begin);
    node.endToken = std::max(at(range.end), node.firstToken + 1);
    Arguments given = arguments;
    Function* function = candidates.functions[0];
    if (candidates.functions.size() > 1)
    {
        function = pickOverload(candidates, node, nullptr, given).first;
    }
    return function != nullptr ? callFunction(*function, candidates, node, given) : errorExpr(range);
}

Expr* Checker::checkConstruction(const CallExpr& node, const Type* type, SourceRange name)
{
    const SourceRange range = rangeOf(&node);
    if (type->isError())
    {
        return callValue(node, errorExpr(range));
    }
    if (type->is(TypeKind::Struct) && !type->structure->isClass)
    {
        return construct(*type->structure, node, name);
    }
    if (type->is(TypeKind::Struct))
    {
        errorWithHint(range, std::format("objects of the class '{}' must be created with 'new'", type->name),
            std::format("write 'new {}(...)'", type->name))
            .note("objects of a class live on the heap")
            .explain("class-objects");
    }
    else if (type->isNumber() || type->is(TypeKind::Character))
    {
        errorWithHint(range, std::format("'{}' is a type and cannot be called", type->name),
            std::format("write 'cast<{}>(...)' to convert a value", type->name))
            .explain("mixed-types");
    }
    else
    {
        error(range, "{} has no constructor", quoted(type)).explain("constructor");
    }
    return errorExpr(range);
}

Expr* Checker::construct(TypeInfo& info, const CallExpr& node, SourceRange name)
{
    const SourceRange range = rangeOf(&node);
    infoOf(info.type);
    StructInfo& structure = *info.type->structure;
    if (structure.isCpp)
    {
        headers.addConstructors(structure);
    }
    else
    {
        checkSlots(structure); // Code that runs while compiling may call its methods soon.
    }
    if (info.constructors.empty())
    {
        // Without a constructor, the defaults of the fields can be enough.
        std::vector<Expr*> items(structure.fields.size());
        bool hasAll = true;
        for (StructInfo* each = &structure; each != nullptr; each = each->base)
        {
            checkFieldDefaults(*each);
            for (size_t i = each->inheritedFields; i < each->fields.size(); ++i)
            {
                items[i] = each->fields[i].defaultValue;
            }
            hasAll &= each == &structure || each->constructors.empty();
        }
        hasAll &= std::ranges::find(items, nullptr) == items.end();
        if (!node.arguments.empty() || !hasAll || structure.isUnion)
        {
            std::string fields;
            for (const Field& field : structure.fields)
            {
                fields += std::format("{} {} = ...", fields.empty() ? "" : ",", field.name);
            }
            errorWithHint(range, std::format("'{}' has no constructor", info.name),
                structure.isCpp && (structure.isClass || structure.needsConstructor) ? "C++ does not let others create one"
                    : structure.isClass ? "write one in the class, as in 'public this() { ... }'"
                                        : std::format("write '{} {{{} }}', or add a constructor", info.name, fields))
                .explain("constructor");
            return errorExpr(range);
        }
        Expr* value = structExpr(info.type, items);
        value->range = range;
        return value;
    }
    const Candidates candidates{.functions = info.constructors, .name = std::string(info.name), .range = name};
    Expr* call = callBest(candidates, node, nullptr);
    if (call->kind != ExprKind::Call)
    {
        return call;
    }
    Function& function = *call->a->function;
    Expr* made = make(ExprKind::Construct, function.isFallible ? types.result(info.type, function.result->failure) : info.type, range);
    made->function = &function;
    made->items = call->items;
    checkFieldDefaults(structure);
    return made;
}

const Type* Checker::newType(const NewExpr& node, const Type* wanted)
{
    if (wanted == nullptr || wanted->isError())
    {
        return wanted;
    }
    if (wanted->is(TypeKind::Pointer) && wanted->isOwned())
    {
        return wanted->element;
    }
    const SourceRange range = rangeOf(dotOf(&node));
    if (wanted->is(TypeKind::InterfacePointer))
    {
        errorWithHint(range, std::format("{} can point to more than one type, so this '.' could be any of them", quoted(wanted)),
            "write the name of a type that implements this interface after 'new'")
            .explain("cannot-infer");
    }
    else
    {
        errorWithHint(range, std::format("expected {}, but 'new' creates an owned pointer", quoted(wanted)),
            wanted->is(TypeKind::Struct) && !wanted->structure->isClass ? "remove 'new'" : "")
            .explain("type-mismatch");
    }
    return types.error;
}

Expr* Checker::checkNew(const NewExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    Expr* value = nullptr;
    const Type* type = nullptr;
    if (const auto* fill = as<ArrayFill>(node.literal))
    {
        // The length may be known only when the program runs.
        const Type* element = wanted != nullptr && wanted->is(TypeKind::Slice) ? wanted->element : nullptr;
        value = checkValue(fill->value, element);
        value = element != nullptr ? coerce(value, element) : settle(value);
        Expr* count = checkIndexValue(fill->count);
        if (value->kind == ExprKind::Error || count->kind == ExprKind::Error)
        {
            return errorExpr(range);
        }
        if (!isCopyable(value->type) && value->kind != ExprKind::Null)
        {
            error(value->range, "{} cannot be copied, so it cannot fill an array", quoted(value->type))
                .help("write each element on its own")
                .note("'[value; count]' copies the value for each element");
            return errorExpr(range);
        }
        type = types.slice(value->type, true, Ownership::Owned);
        Expr* expr = make(ExprKind::New, node.isChecked ? types.optional(type) : type, range, value, count);
        expr->isChecked = node.isChecked;
        return expr;
    }
    if (as<StructLiteral>(node.literal) != nullptr)
    {
        value = checkValue(node.literal, dotOf(&node) != nullptr ? newType(node, wanted) : nullptr);
        type = types.pointer(value->type, true, Ownership::Owned);
    }
    else if (node.literal != nullptr)
    {
        const bool isSlice = wanted != nullptr && wanted->is(TypeKind::Slice);
        value = settle(checkValue(node.literal, isSlice ? types.array(wanted->element, 0) : nullptr));
        type = value->type->is(TypeKind::Array) ? types.slice(value->type->element, true, Ownership::Owned) : types.error;
    }
    else
    {
        const auto* dot = as<ImpliedType>(node.type);
        const Type* made = dot != nullptr ? impliedType(*dot, newType(node, wanted)) : resolveType(node.type);
        if (made->isError())
        {
            for (const Node* argument : dot != nullptr ? node.arguments : List<Node*>())
            {
                if (!needsType(argument))
                {
                    checkValue(argument, nullptr);
                }
            }
            return errorExpr(range);
        }
        CallExpr& call = *program.arena.create<CallExpr>();
        call.firstToken = node.firstToken;
        call.endToken = node.endToken;
        call.arguments = node.arguments;
        if (made->is(TypeKind::Struct))
        {
            if (made->structure->isUnfinished)
            {
                errorWithHint(range, std::format("'{}' is abstract, so no objects of it can be created", made->name),
                    "create an object of a class that derives from it")
                    .explain("abstract-class");
                return errorExpr(range);
            }
            value = construct(*made->structure, call, rangeOf(node.type));
        }
        else if (made->is(TypeKind::Interface) || made->is(TypeKind::Void) || made->is(TypeKind::Never) || node.arguments.size() != 1)
        {
            error(range, "{} has no constructor", quoted(made))
                .help("'new' creates objects of a struct or a class. Write 'new [0; count]' for an array");
            return errorExpr(range);
        }
        else
        {
            value = coerce(checkValue(node.arguments[0], made), made);
        }
        type = types.pointer(made, true, Ownership::Owned);
    }
    if (value->kind == ExprKind::Error || value->type->isError())
    {
        return errorExpr(range);
    }
    Expr* expr = make(ExprKind::New, node.isChecked ? types.optional(type) : type, range, value);
    expr->isChecked = node.isChecked;
    if (value->type->is(TypeKind::Result))
    {
        expr->type = types.result(expr->type, value->type->failure);
    }
    if (node.allocator != nullptr)
    {
        errorWithHint(rangeOf(node.allocator), "allocators are not supported by the compiler yet", "remove the parentheses after 'new'");
        return errorExpr(range);
    }
    return expr;
}

Expr* Checker::lendText(Expr* value, const Type* type)
{
    // Who only reads a string cannot tell whether it owns its memory.
    if (type != coreType("string") || value->kind == ExprKind::String || value->type == type)
    {
        return nullptr;
    }
    Expr* text = tryCoerce(value, types.text);
    if (text == nullptr || text->kind == ExprKind::Error)
    {
        return nullptr;
    }
    Expr* call = make(ExprKind::Call, type, value->range, functionValue(*coreFunction("lendText"), value->range, true));
    call->items = program.arena.copy(std::vector{text});
    return call;
}

Expr* Checker::passArgument(const Node* node, Expr* value, const Type* type, PassMode mode)
{
    const auto* changed = as<VarArgument>(node);
    if (mode != PassMode::Change)
    {
        if (changed != nullptr && type->is(TypeKind::Slice) && type->isMutable && !type->isOwned())
        {
            // 'shuffle(var cards)' for a list or an array lends its items.
            if (!isPlace(value) && !value->type->is(TypeKind::Slice))
            {
                errorWithHint(value->range, "a temporary value cannot be changed", "store it in a 'var' variable first, and pass that")
                    .explain("mutable-argument");
                return errorExpr(value->range);
            }
            return coerce(itemsOf(followPointer(value), true), type);
        }
        if (changed != nullptr)
        {
            errorWithHint(rangeOf(node), "'var' is not needed, because this parameter is only read", "remove 'var'")
                .explain("mutable-argument");
            return errorExpr(value->range);
        }
        Expr* text = mode == PassMode::Read ? lendText(value, type) : nullptr;
        return text != nullptr ? text : coerce(value, type);
    }
    if (value->type->isError())
    {
        return value;
    }
    if (changed == nullptr && node != nullptr)
    {
        errorWithHint(
            value->range, "this call can change the argument, so the argument needs 'var'", "write 'var' before the argument to allow that")
            .note("'var' at the call shows every reader that the variable can be different afterwards")
            .explain("mutable-argument");
        return errorExpr(value->range);
    }
    if (value->type != type && value->type->is(TypeKind::Pointer) && value->type->element == type)
    {
        value = followPointer(value);
    }
    if (value->type != type)
    {
        errorWithHint(
            value->range, std::format("expected {}, found {}", quoted(type), quoted(value->type)), "pass a variable of exactly this type")
            .note("the function writes into the variable, so no conversion is possible")
            .explain("mutable-argument");
        return errorExpr(value->range);
    }
    if (!isPlace(value))
    {
        errorWithHint(value->range, "a temporary value cannot be changed", "store it in a 'var' variable first, and pass that")
            .explain("mutable-argument");
        return errorExpr(value->range);
    }
    if (!requireMutable(value, "change") || !requireAligned(value))
    {
        return errorExpr(value->range);
    }
    return value;
}

bool Checker::checkArguments(
    const CallExpr& node, const Type* type, const Function* function, std::vector<Expr*>& arguments, const Arguments& given)
{
    bool good = true;
    const size_t wanted = type->parameters.size();
    const size_t count = std::max(node.arguments.size(), given.size());
    for (size_t i = 0; i < count; ++i)
    {
        const Node* argument = i < node.arguments.size() ? node.arguments[i] : nullptr;
        const Type* const parameter = i < wanted ? type->parameters[i] : nullptr;
        const PassMode mode = i < wanted ? type->modes[i] : PassMode::Read;
        if (as<OmittedArgument>(argument) != nullptr)
        {
            Expr* const usual = function->defaults[i];
            good &= usual->kind != ExprKind::Error;
            arguments.push_back(usual);
            continue;
        }
        const auto* changed = as<VarArgument>(argument);
        // A text with values is read again when it is known that one is wanted.
        const bool isText = as<LiteralExpr>(argument) != nullptr && parameter == coreType("Format");
        Expr* value = i < given.size() && given[i] != nullptr && !isText ? given[i]
            : changed != nullptr                                         ? checkPlace(changed->value)
                                                                         : checkValue(argument, parameter);
        if (i < wanted)
        {
            // A value in front of the name is changed without a mark, as with a method.
            value = passArgument(node.hasReceiver && i == 0 ? nullptr : argument, value, parameter, mode);
            good &= function == nullptr || i >= function->parameters.size() || checkThreads(*function->parameters[i], value);
        }
        else if (function != nullptr && function->isVariadic)
        {
            value = variadicArgument(value);
        }
        else if (i == wanted)
        {
            Report report = error(
                argument != nullptr ? rangeOf(argument) : value->range, "too many arguments: expected {}, but {} are given", wanted, count)
                                .help("{}",
                                    wanted == 0       ? "remove the arguments"
                                        : wanted == 1 ? "remove all but the first"
                                                      : std::format("remove all but the first {}", wanted))
                                .explain("wrong-arguments");
            if (function != nullptr)
            {
                pointTo(report, *function, std::format("'{}' is declared here", function->name));
            }
            good = false;
        }
        good &= value->kind != ExprKind::Error;
        arguments.push_back(value);
    }
    // The function runs after all arguments were read.
    for (size_t i = 0; i < std::min(arguments.size(), wanted); ++i)
    {
        if (type->modes[i] == PassMode::Change && isPlace(arguments[i]))
        {
            forget(arguments[i]);
        }
    }
    for (size_t i = arguments.size(); i < wanted; ++i)
    {
        Expr* defaultValue = function != nullptr ? function->defaults[i] : nullptr;
        if (defaultValue == nullptr)
        {
            const std::string which = function != nullptr && !function->parameters[i]->name.empty()
                ? std::format("'{}'", function->parameters[i]->name)
                : std::format("number {}", i + 1);
            Report report = error(rangeOf(&node), "the argument for the parameter {} is missing", which).explain("wrong-arguments");
            if (function != nullptr)
            {
                report.help("pass a value for {} as well", which).note("the function is '{}'", signatureOf(*function));
                pointTo(report, *function, std::format("'{}' is declared here", function->name));
            }
            return false;
        }
        good &= defaultValue->kind != ExprKind::Error;
        arguments.push_back(defaultValue);
    }
    return good;
}

Expr* Checker::variadicArgument(Expr* value)
{
    if (value->kind == ExprKind::String)
    {
        return coerce(value, types.pointer(types.char8, false, Ownership::Raw));
    }
    value = settle(value);
    const Type* type = value->type;
    if (type->isError())
    {
        return value;
    }
    if (type->is(TypeKind::Float) && type->bits < 64)
    {
        return coerce(value, types.float64);
    }
    if (type->is(TypeKind::Integer) && type->bits < 32)
    {
        return coerce(value, types.int32);
    }
    if ((type->is(TypeKind::Character) || type->is(TypeKind::Bool)) && type->bits < 32)
    {
        return convert(value, Conversion::Cast, types.int32);
    }
    if (type->isNullable() || type->is(TypeKind::Pointer) || type->is(TypeKind::Character) ||
        (!type->is(TypeKind::Array) && existsInC(type)))
    {
        return value;
    }
    errorWithHint(value->range, std::format("{} cannot be passed to C", quoted(type)),
        type->is(TypeKind::Slice) ? "pass the '.pointer' and the '.length' of the slice" : "pass a number or a pointer");
    return errorExpr(value->range);
}

Expr* Checker::checkBuiltinCall(const CallExpr& node, const NameExpr& callee)
{
    const SourceRange range = rangeOf(&node);
    const std::string_view name = callee.name.text;
    const bool isSize = name == "sizeOf" || name == "alignOf";
    const bool isCast = name == "cast" || name == "truncate";
    if (name == "offset" || name == "sliceFrom")
    {
        return checkPointerCall(node, name);
    }
    if (name == "moveOut" || name == "moveInto" || name == "destroy")
    {
        return checkMemoryCall(node, name);
    }
    if (name == "hashOf")
    {
        return checkHashCall(node);
    }
    if (name == "expect")
    {
        return checkExpect(node);
    }
    if (name == "panic")
    {
        if (node.arguments.size() != 1)
        {
            error(range, "'panic' takes one argument").help("write the reason why the program stops, as in 'panic(\"the list is empty\")'");
            return errorExpr(range);
        }
        Expr* text = coerce(checkValue(node.arguments[0], types.text), types.text);
        return text->kind == ExprKind::Error ? errorExpr(range) : make(ExprKind::Panic, types.never, range, text);
    }
    if (name == "volatileRead" || name == "volatileWrite")
    {
        return checkVolatile(node, name);
    }
    if (name == "uninitialized")
    {
        if (callee.arguments.size() != 1 || !node.arguments.empty())
        {
            error(range, "'uninitialized' needs a type").help("write it as in 'uninitialized<[1024]uint8>()'");
            return errorExpr(range);
        }
        requireUnsafe(range, name);
        const Type* type = resolveValueType(callee.arguments[0], "this gives");
        return type->isError() ? errorExpr(range) : make(ExprKind::Uninitialized, type, range);
    }
    if (name == "typeName" || name == "typeInfo" || name == "embed" || name == "compileError")
    {
        return checkComptimeCall(node, callee, name);
    }
    if (!isSize && !isCast && name != "bitCast")
    {
        error(rangeOf(&callee), "'{}' cannot be used here", name);
        return errorExpr(range);
    }
    if (callee.arguments.size() != 1)
    {
        error(rangeOf(&callee), "a type is missing here, as in '{}<int32>{}'", name, isSize ? "()" : "(x)");
        return errorExpr(range);
    }
    if (node.arguments.size() != (isSize ? 0u : 1u))
    {
        error(range, "'{}' takes {}", name, isSize ? "no arguments" : "one argument");
        return errorExpr(range);
    }
    const Type* type = resolveValueType(callee.arguments[0], isSize ? "a size belongs to" : "a cast gives");
    if (isSize)
    {
        if (type->isError())
        {
            return errorExpr(range);
        }
        if (isAbstract(type))
        {
            return make(ExprKind::Unknown, types.usize, range);
        }
        layouts.sawUnfinished = false;
        const Layout layout = layoutOf(type);
        if (layouts.sawUnfinished)
        {
            error(range, "the size of {} depends on itself", quoted(type)).explain("recursive-type");
            return errorExpr(range);
        }
        const uint64_t result = name == "sizeOf" ? layout.size : layout.alignment;
        return typedInteger(APSInt(APInt(64, result), true), types.usize, range);
    }
    // A call has a type of its own, and generic code must not guess this one.
    const bool isCall = as<CallExpr>(node.arguments[0]) != nullptr;
    Expr* value = checkValue(node.arguments[0], isCall ? nullptr : type);
    if (name == "cast" && value->isUntyped)
    {
        // A literal already has the right type, unless a character becomes
        // a number or the other way round.
        if (Expr* direct = tryCoerce(value, type))
        {
            return direct;
        }
    }
    value = settle(value);
    const Type* from = value->type;
    if (type->isError() || from->isError())
    {
        return errorExpr(range);
    }
    if (name == "bitCast")
    {
        // All bytes are a number.
        if (!laneOf(from)->isNumber() || !laneOf(type)->isNumber())
        {
            requireUnsafe(range, name);
        }
        if (isAbstract(from) || isAbstract(type))
        {
            return make(ExprKind::Unknown, type, range);
        }
        if (from->is(TypeKind::Void) || from->is(TypeKind::Never))
        {
            error(range, "{} has no bytes that could be reinterpreted", quoted(from))
                .help("'bitCast' works on numbers, characters, pointers, arrays and plain structs");
            return errorExpr(range);
        }
        for (const Type* one : {from, type})
        {
            if (!isCopyable(one))
            {
                error(range, "{} cannot be copied with 'bitCast'", quoted(one))
                    .note("two values with the same bytes would both release what they own");
                return errorExpr(range);
            }
        }
        // The elements of a vector can be followed by free space, which does not count.
        const auto sizeOf = [this](const Type* t)
        { return t->is(TypeKind::Vector) ? t->length * layoutOf(t->element).size : layoutOf(t).size; };
        if (sizeOf(from) != sizeOf(type) && layoutOf(from).size != layoutOf(type).size)
        {
            error(range, "{} and {} have different sizes: {} and {} bytes", quoted(from), quoted(type), sizeOf(from), sizeOf(type))
                .help("'bitCast' needs a type of the same size. Use 'cast' to convert the value");
            return errorExpr(range);
        }
        return place(convert(value, Conversion::Reinterpret, type), range);
    }
    if (name == "truncate")
    {
        const bool isKnown = !isAbstract(from) && !isAbstract(type);
        const bool sameShape =
            from->is(TypeKind::Vector) == type->is(TypeKind::Vector) && (!type->is(TypeKind::Vector) || from->length == type->length);
        if (!sameShape || !isIntegral(laneOf(from)) || !isIntegral(laneOf(type)) || (isKnown && laneOf(type)->bits > laneOf(from)->bits))
        {
            error(range, "'truncate' only makes integers shorter, and cannot turn {} into {}", quoted(from), quoted(type))
                .help("use 'cast' for other conversions");
            return errorExpr(range);
        }
        return place(convert(value, Conversion::Truncate, type), range);
    }
    if (!castable(from, type))
    {
        const std::string code = shown(value->range);
        const bool toText = type == types.text || type == coreType("string");
        const bool fromText = from == types.text || from == coreType("string");
        error(range, "there is no conversion from {} to {}", quoted(from), quoted(type))
            .helpText(fromText && isNumeric(type)
                    ? std::format("read the number with '{}.parse<{}>()', which can fail", code, toString(type))
                    : toText ? std::format("write the value in a text, as in '\"{{{}}}\"'", code.contains('"') ? "value" : code)
                    : type->is(TypeKind::Bool) ? std::format("write a comparison, as in '{} != 0'", code)
                                               : "")
            .explain("mixed-types");
        return errorExpr(range);
    }
    if (value->kind == ExprKind::Variant)
    {
        // The number of a known value is known too.
        value = integerExpr(*from->enumeration->variants[value->index].value, from->enumeration->tag, range);
    }
    if (value->kind == ExprKind::Integer && type->is(TypeKind::Enum))
    {
        const List<Variant> variants = type->enumeration->variants;
        for (size_t i = 0; i < variants.size(); ++i)
        {
            if (APSInt::isSameValue(*variants[i].value, *value->integer))
            {
                Expr* variant = make(ExprKind::Variant, type, range);
                variant->index = i;
                return variant;
            }
        }
        error(range, "no value of {} has this number", quoted(type)).help("'cast' to an enum needs the number of one of its values");
        return errorExpr(range);
    }
    if (value->kind == ExprKind::Integer && !type->is(TypeKind::Float) && !isAbstract(type))
    {
        const APSInt number = widened(*value->integer);
        if (!fits(number, type))
        {
            error(range, "this value does not fit in {}", quoted(type))
                .help("choose a wider type, or use 'truncate' to keep only the lowest bits")
                .explain("number-range");
            return errorExpr(range);
        }
        return typedInteger(number, type, range);
    }
    return place(convert(value, Conversion::Cast, type), range);
}

Expr* Checker::textExpr(std::string text, const Type* type, SourceRange range)
{
    Expr* expr = make(ExprKind::String, type, range);
    expr->text = program.texts.emplace_back(std::move(text));
    return expr;
}

Expr* Checker::checkComptimeCall(const CallExpr& node, const NameExpr& callee, std::string_view name)
{
    const SourceRange range = rangeOf(&node);
    const bool isTypeName = name == "typeName" || name == "typeInfo";
    if (callee.arguments.size() != (isTypeName ? 1u : 0u) || node.arguments.size() != (isTypeName ? 0u : 1u))
    {
        errorWithHint(range, std::format("'{}' takes {}", name, isTypeName ? "a type" : "one text"),
            std::format("write it as in '{}{}'", name, isTypeName ? "<int32>()" : "(\"text\")"));
        return errorExpr(range);
    }
    if (isTypeName)
    {
        const Type* type = resolveType(callee.arguments[0]);
        if (type->isError())
        {
            return errorExpr(range);
        }
        if (name == "typeInfo")
        {
            return isAbstract(type) ? make(ExprKind::Unknown, coreType("TypeInfo"), range) : describeType(type, range);
        }
        return isAbstract(type) ? make(ExprKind::Unknown, types.text, range) : textExpr(toString(type), types.text, range);
    }
    const Expr* text = nullptr;
    if (name == "compileError")
    {
        // This text can have values in it.
        const Body outer = enterComptime();
        Expr* value = coerce(checkValue(node.arguments[0], nullptr), coreType("Format"));
        if (value->kind != ExprKind::Error)
        {
            Expr* kept = make(ExprKind::Call, types.text, value->range, functionValue(*coreFunction("keepText"), value->range, true));
            kept->items = program.arena.copy(std::vector{value});
            value = kept;
        }
        body = outer;
        text = computeConstant(value, node.arguments[0], "this text");
    }
    else
    {
        text = checkConstant(node.arguments[0], types.text, "this text");
    }
    if (text->kind == ExprKind::Unknown)
    {
        return make(ExprKind::Unknown, name == "embed" ? types.slice(types.find("uint8"), false) : types.never, range);
    }
    if (text->kind != ExprKind::String)
    {
        return errorExpr(range);
    }
    if (name == "compileError")
    {
        const bool isGeneric =
            (currentType != nullptr && currentType->isAbstract) || (body.function != nullptr && body.function->isAbstract);
        const UsePlace* const use = module->isLibrary ? outerUse() : nullptr;
        if (!isGeneric && use != nullptr)
        {
            // The mistake is in the code that uses the library.
            Module* const inner = std::exchange(module, use->module);
            ++errorsFound;
            module->diagnostics.error(use->range, std::string(text->text)).ofUser();
            module = inner;
        }
        else if (!isGeneric)
        {
            error(range, "{}", text->text).ofUser();
        }
        body.isCutOff = true;
        return make(ExprKind::Unknown, types.never, range);
    }
    const llvm::StringRef wanted(text->text);
    if (wanted.empty() || wanted.starts_with("/") || wanted.contains('\\') || wanted.contains(':') ||
        llvm::is_contained(llvm::split(wanted, '/'), ".."))
    {
        errorWithHint(rangeOf(node.arguments[0]), "this is not a valid path of a file in the program",
            "write it relative to the folder of the first file or of the package, with '/' between the names");
        return errorExpr(range);
    }
    // The files of a package are next to its code, whatever program uses it.
    const bool isInPackage = module->package != nullptr && !module->package->name.empty();
    llvm::SmallString<256> path(
        isInPackage ? module->package->folder.generic_string() : llvm::sys::path::parent_path(set.modules[0].file->path()).str());
    llvm::sys::path::append(path, wanted);
    const auto file = llvm::MemoryBuffer::getFile(path, false, false);
    if (!file)
    {
        error(rangeOf(node.arguments[0]), "'{}' cannot be read: {}", std::string_view(path), file.getError().message());
        return errorExpr(range);
    }
    noteInput(std::string(path));
    return textExpr((*file)->getBuffer().str(), types.slice(types.find("uint8"), false), range);
}

void Checker::requireUnsafe(SourceRange range, std::string_view name)
{
    if (!body.inUnsafe)
    {
        errorWithHint(range, std::format("'{}' is unsafe", name), "write 'unsafe' before the call").explain("unsafe-code");
    }
}

Expr* Checker::checkPointerCall(const CallExpr& node, std::string_view name)
{
    const SourceRange range = rangeOf(&node);
    const bool isOffset = name == "offset";
    if (node.arguments.size() != 2)
    {
        error(range, "'{}' takes two arguments, a pointer and a {}", name, isOffset ? "distance" : "length");
        return errorExpr(range);
    }
    requireUnsafe(range, name);
    Expr* pointer = settle(checkValue(node.arguments[0], nullptr));
    const Type* wanted = isOffset ? types.isize : types.usize;
    Expr* count = checkValue(node.arguments[1], wanted);
    // The length of a slice is a natural distance too.
    if (!isOffset || count->type != types.usize)
    {
        count = coerce(count, wanted);
    }
    const Type* type = pointer->type;
    if (type->isError() || count->kind == ExprKind::Error)
    {
        return errorExpr(range);
    }
    if (!type->is(TypeKind::Pointer) || !type->isRaw() || type->element->is(TypeKind::Void) || isOpaque(type->element))
    {
        error(pointer->range, "'{}' needs a raw pointer to a value, found {}", name, quoted(type)).explain("unsafe-code");
        return errorExpr(range);
    }
    return isOffset ? make(ExprKind::Offset, type, range, pointer, count)
                    : make(ExprKind::MakeSlice, types.slice(type->element, type->isMutable), range, pointer, count);
}

Expr* Checker::checkHashCall(const CallExpr& node)
{
    const SourceRange range = rangeOf(&node);
    if (node.arguments.size() != 1)
    {
        error(range, "'hashOf' takes one argument").help("write 'hashOf(value)'");
        return errorExpr(range);
    }
    Expr* value = settle(checkValue(node.arguments[0], nullptr));
    if (value->type->isError())
    {
        return errorExpr(range);
    }
    if (!isHashable(value->type))
    {
        errorWithHint(value->range, std::format("{} cannot be hashed", quoted(value->type)),
            equalityOf(value->type) != nullptr ? "declare 'Hashable' on it too, because it has an '==' of its own"
                                               : "use a number, a text, an enum, or a struct that has only those");
        return errorExpr(range);
    }
    return make(ExprKind::Hash, types.find("uint64"), range, isPlace(value) ? value : temporary(value));
}

Expr* Checker::checkMemoryCall(const CallExpr& node, std::string_view name)
{
    const SourceRange range = rangeOf(&node);
    const bool isInto = name == "moveInto";
    if (node.arguments.size() != (isInto ? 2u : 1u))
    {
        error(range, "'{}' takes a raw pointer{}", name, isInto ? " and a value" : "");
        return errorExpr(range);
    }
    requireUnsafe(range, name);
    Expr* pointer = settle(checkValue(node.arguments[0], nullptr));
    if (pointer->type->is(TypeKind::Pointer) && !pointer->type->isOwned())
    {
        pointer = coerce(pointer, types.withOwnership(pointer->type, Ownership::Raw));
    }
    const Type* type = pointer->type->element;
    if (pointer->type->isError())
    {
        return errorExpr(range);
    }
    if (!pointer->type->is(TypeKind::Pointer) || !pointer->type->isRaw() || type->is(TypeKind::Void))
    {
        error(pointer->range, "'{}' needs a raw pointer to a value, found {}", name, quoted(pointer->type)).explain("unsafe-code");
        return errorExpr(range);
    }
    if (!isInto)
    {
        const bool isOut = name == "moveOut";
        return make(isOut ? ExprKind::MoveOut : ExprKind::Destroy, isOut ? type : types.voidType, range, pointer);
    }
    Expr* value = coerce(checkValue(node.arguments[1], type), type);
    return value->kind == ExprKind::Error ? errorExpr(range) : make(ExprKind::MoveInto, types.voidType, range, pointer, value);
}

Expr* Checker::checkVolatile(const CallExpr& node, std::string_view name)
{
    const SourceRange range = rangeOf(&node);
    const bool isRead = name == "volatileRead";
    if (node.arguments.size() != (isRead ? 1u : 2u))
    {
        error(range, "'{}' takes a pointer{}", name, isRead ? "" : " and a value");
        return errorExpr(range);
    }
    requireUnsafe(range, name);
    Expr* pointer = settle(checkValue(node.arguments[0], nullptr));
    const Type* type = pointer->type->is(TypeKind::Pointer) ? pointer->type->element : nullptr;
    Expr* value = isRead ? nullptr : checkValue(node.arguments[1], type);
    if (pointer->type->isError() || (value != nullptr && value->type->isError()))
    {
        return errorExpr(range);
    }
    if (type == nullptr || (!isRead && !pointer->type->isMutable))
    {
        error(pointer->range, "'{}' needs {}, found {}", name, isRead ? "a pointer" : "a pointer that can be written through",
            quoted(pointer->type));
        return errorExpr(range);
    }
    const bool isPlain = isNumeric(type) || type->is(TypeKind::Character) || type->is(TypeKind::Pointer) || type->isNullable();
    if (!isPlain || (!isAbstract(type) && type->bits > 64))
    {
        errorWithHint(pointer->range, std::format("{} cannot be read or written in one step", quoted(type)),
            "use an integer or a float of up to 64 bits, a character or a pointer");
        return errorExpr(range);
    }
    if (isRead)
    {
        return make(ExprKind::VolatileRead, type, range, pointer);
    }
    value = coerce(value, type);
    return value->kind == ExprKind::Error ? value : make(ExprKind::VolatileWrite, types.voidType, range, pointer, value);
}

} // namespace tempra
