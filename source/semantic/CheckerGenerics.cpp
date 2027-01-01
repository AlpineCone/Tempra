#include "semantic/Checker.h"

#include "Library.h"
#include "syntax/Walk.h"

#include <llvm/ADT/SmallString.h>

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

void Checker::loadCore()
{
    set.core.name = "core";
    set.core.isLibrary = true;
    const TargetNames& target = program.target;
    std::string text;
    for (const char* const* part = CoreSources; *part != nullptr; ++part)
    {
        text += *part;
    }
    set.core.file = std::make_unique<SourceFile>("core.tempra",
        std::format("{}public Target target = Target {{ system = .{}, architecture = .{}, optimization = .{}, checksOverflow = {}, "
                    "isAndroid = {}, isProgram = {} }};\n",
            text, target.operatingSystem, target.architecture, target.optimization, target.checksOverflow, target.isAndroid,
            target.isProgram));
    parse(*set.core.file, set.core.diagnostics, set.core.tree);
    module = &set.core;
    for (const Node* node : set.core.tree.items)
    {
        declareItem(node, false);
    }
}

size_t Checker::declarationCount() const
{
    return program.functions.size() + program.structs.size() + program.enums.size() + program.interfaces.size() + program.globals.size() +
        program.parameters.size();
}

bool Checker::isAbstractArgument(const GenericArgument& argument)
{
    return argument.isAbstract || (argument.type != nullptr && isAbstract(argument.type));
}

bool Checker::isAbstract(const Type* type)
{
    if (type == nullptr)
    {
        return false;
    }
    switch (type->kind)
    {
    case TypeKind::Parameter: return true;
    case TypeKind::Struct: return type->structure->isAbstract;
    case TypeKind::Enum: return type->enumeration->isAbstract;
    case TypeKind::Interface: return type->info->isAbstract;
    case TypeKind::Array:
    case TypeKind::Vector: return type->length >= UnknownLength || isAbstract(type->element);
    default:
        return isAbstract(type->element) || (type->failure != nullptr && isAbstract(type->failure)) ||
            std::ranges::any_of(type->parameters, isAbstract);
    }
}

const GenericArgument* Checker::findArgument(std::string_view name) const
{
    const GenericArguments* const ofType = currentType != nullptr ? &currentType->arguments : nullptr;
    for (const GenericArguments* arguments : {currentArguments, ofType})
    {
        if (arguments != nullptr)
        {
            const auto found = std::ranges::find(*arguments, name, &GenericArgument::name);
            if (found != arguments->end())
            {
                return &*found;
            }
        }
    }
    return nullptr;
}

std::string Checker::toText(const GenericArgument& argument)
{
    if (argument.type != nullptr)
    {
        return toString(argument.type);
    }
    if (argument.isAbstract)
    {
        return argument.name.empty() ? "?" : std::string(argument.name);
    }
    if (argument.value->kind != ExprKind::Integer)
    {
        return "?";
    }
    if (argument.value->type->is(TypeKind::Bool))
    {
        return argument.value->integer->isZero() ? "false" : "true";
    }
    llvm::SmallString<40> digits;
    argument.value->integer->toString(digits, 10);
    return std::string(digits);
}

std::string Checker::argumentList(const GenericArguments& arguments)
{
    std::string text;
    for (const GenericArgument& argument : arguments)
    {
        text += (text.empty() ? "<" : ", ") + toText(argument);
    }
    return text + ">";
}

std::string Checker::keyOf(const GenericArguments& arguments)
{
    std::string key;
    for (const GenericArgument& argument : arguments)
    {
        key += argument.type != nullptr ? std::format("{};", static_cast<const void*>(argument.type))
            : argument.isAbstract       ? std::format("?{};", argument.value->index)
                                        : "=" + toText(argument) + ";";
    }
    return key;
}

bool Checker::isLarge(const GenericArguments& arguments, int depth, int& parts)
{
    return std::ranges::any_of(
        arguments, [&](const GenericArgument& argument) { return argument.type != nullptr && isLarge(argument.type, depth, parts); });
}

bool Checker::isLarge(const Type* type, int depth, int& parts)
{
    for (; type != nullptr; type = type->element, --depth)
    {
        if (depth <= 0 || --parts <= 0)
        {
            return true;
        }
        const TypeInfo* info = type->is(TypeKind::Struct) ? static_cast<const TypeInfo*>(type->structure)
            : type->is(TypeKind::Enum)                    ? type->enumeration
                                                          : type->info;
        if (info != nullptr && isLarge(info->arguments, depth - 1, parts))
        {
            return true;
        }
        if (std::ranges::any_of(type->parameters, [&](const Type* parameter) { return isLarge(parameter, depth - 1, parts); }))
        {
            return true;
        }
    }
    return false;
}

bool Checker::isDeep(const GenericArguments& arguments, SourceRange range, std::string_view name)
{
    int parts = 4096;
    if (!isLarge(arguments, 40, parts))
    {
        return false;
    }
    error(range, "'{}' needs itself with ever larger type arguments", name)
        .help("end the recursion, or use the same arguments again")
        .explain("generic-arguments");
    return true;
}

const Type* Checker::makeType(const Node* node, const GenericArguments& arguments, bool isIdentity)
{
    const auto prepare = [&](TypeInfo& info, std::string_view name)
    {
        info.name = arguments.empty() ? name : program.texts.emplace_back(std::string(name) + argumentList(arguments));
        info.module = module;
        info.origin = node;
        info.arguments = arguments;
        info.isAbstract = std::ranges::any_of(arguments, isAbstractArgument);
        info.isIdentity = isIdentity;
    };
    if (const auto* structure = as<StructDecl>(node))
    {
        StructInfo& info = program.structs.emplace_back();
        prepare(info, structure->name.text);
        info.declaration = structure;
        info.isUnion = structure->structure == StructKind::Union;
        info.isPacked = structure->structure == StructKind::Packed;
        info.isRef = structure->structure == StructKind::Ref;
        info.isExtern = structure->structure == StructKind::Extern || info.isUnion;
        info.isClass = structure->isClass();
        info.isUnfinished = structure->structure == StructKind::AbstractClass;
        info.isOpen = structure->structure == StructKind::OpenClass || info.isUnfinished;
        return info.type = types.structure(info.name, &info);
    }
    if (const auto* enumeration = as<EnumDecl>(node))
    {
        EnumInfo& info = program.enums.emplace_back();
        prepare(info, enumeration->name.text);
        info.declaration = enumeration;
        return info.type = types.enumeration(info.name, &info);
    }
    InterfaceInfo& info = program.interfaces.emplace_back();
    prepare(info, as<InterfaceDecl>(node)->name.text);
    info.declaration = as<InterfaceDecl>(node);
    return info.type = types.interface(info.name, &info);
}

const Type* Checker::instantiate(Template& generic, List<Node*> nodes, SourceRange range)
{
    GenericArguments arguments;
    const std::string_view name = nameOf(generic.node);
    const bool isNeeded =
        std::ranges::any_of(generic.parameters, [](const GenericParameter& parameter) { return parameter.defaultValue == nullptr; });
    if (nodes.empty() && isNeeded)
    {
        errorWithHint(range, std::format("'{}' needs type arguments", name),
            std::format("write them, as in '{}<{}>'", name, parameterNames(generic.parameters)))
            .explain("generic-arguments");
        return types.error;
    }
    if (!resolveArguments(generic.parameters, nodes, generic.module, nullptr, name, range, arguments) || isDeep(arguments, range, name))
    {
        return types.error;
    }
    const Type* const made = instantiate(generic, arguments, false);
    if (!made->isError())
    {
        noteUse(made, range);
    }
    return made;
}

const Type* Checker::instantiate(Template& generic, const GenericArguments& arguments, bool isIdentity)
{
    const auto [found, isNew] = generic.instances.try_emplace(keyOf(arguments), types.error);
    if (!isNew)
    {
        return found->second;
    }
    const Visit visit(*this, generic.module, nullptr, &arguments);
    const auto* alias = as<AliasDecl>(generic.node);
    return found->second = alias != nullptr ? targetOf(*alias) : makeType(generic.node, arguments, isIdentity);
}

std::string_view Checker::nameOf(const Node* node)
{
    if (const auto* structure = as<StructDecl>(node))
    {
        return structure->name.text;
    }
    if (const auto* enumeration = as<EnumDecl>(node))
    {
        return enumeration->name.text;
    }
    const auto* alias = as<AliasDecl>(node);
    return alias != nullptr ? alias->name.text : as<InterfaceDecl>(node)->name.text;
}

std::string Checker::parameterNames(List<GenericParameter> parameters)
{
    std::string text;
    for (const GenericParameter& parameter : parameters)
    {
        text += (text.empty() ? "" : ", ") + std::string(parameter.name.text);
    }
    return text;
}

bool Checker::resolveArguments(List<GenericParameter> parameters, List<Node*> nodes, Module* home, TypeInfo* owner, std::string_view name,
    SourceRange range, GenericArguments& arguments)
{
    const auto least = static_cast<size_t>(
        std::ranges::count_if(parameters, [](const GenericParameter& parameter) { return parameter.defaultValue == nullptr; }));
    if (nodes.size() < least || nodes.size() > parameters.size())
    {
        error(range, "'{}' takes {}{} type argument{}, but {} {} given", name, least < parameters.size() ? std::format("{} to ", least) : "",
            parameters.size(), parameters.size() == 1 ? "" : "s", nodes.size(), nodes.size() == 1 ? "is" : "are")
            .explain("generic-arguments");
        return false;
    }
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        if (i < nodes.size() ? !resolveArgument(parameters[i], nodes[i], home, owner, arguments)
                             : !addDefault(parameters[i], home, owner, arguments))
        {
            return false;
        }
    }
    return checkBounds(parameters, arguments, home, owner, range);
}

bool Checker::resolveArgument(
    const GenericParameter& parameter, const Node* node, Module* home, TypeInfo* owner, GenericArguments& arguments)
{
    GenericArgument argument{.name = parameter.name.text};
    if (parameter.type == nullptr)
    {
        argument.type = resolveValueType(node, "a type argument is");
        if (argument.type->isError())
        {
            return false;
        }
    }
    else
    {
        const Type* type = valueParameterType(parameter, home, owner, arguments);
        if (type->isError())
        {
            return false;
        }
        const Node* value = node;
        if (const auto* named = as<NamedType>(node))
        {
            value = asExpression(*named); // Written like a type, but this is the name of a value.
        }
        argument.value = checkConstant(value, type, "a generic argument");
        if (argument.value->kind == ExprKind::Error)
        {
            return false;
        }
        argument.isAbstract = argument.value->kind == ExprKind::Unknown;
    }
    arguments.push_back(argument);
    return true;
}

bool Checker::addDefault(const GenericParameter& parameter, Module* home, TypeInfo* owner, GenericArguments& arguments)
{
    const GenericArguments before = arguments;
    const Visit visit(*this, home, owner, &before);
    if (!busyDefaults.insert(&parameter).second)
    {
        error(rangeOf(parameter.name), "the default of '{}' needs itself", parameter.name.text)
            .help("write the type arguments in the default")
            .explain("generic-arguments");
        return false;
    }
    const bool isGood = resolveArgument(parameter, parameter.defaultValue, home, owner, arguments);
    busyDefaults.erase(&parameter);
    return isGood;
}

void Checker::checkDefaults(const PendingDefaults& pending)
{
    GenericArguments arguments = pending.arguments;
    const Visit visit(*this, pending.module, pending.owner);
    for (size_t i = 0; i < pending.parameters.size(); ++i)
    {
        const GenericParameter& parameter = pending.parameters[i];
        if (parameter.defaultValue == nullptr)
        {
            continue;
        }
        arguments.resize(i);
        if (!addDefault(parameter, pending.module, pending.owner, arguments))
        {
            return;
        }
        arguments.insert(arguments.end(), pending.arguments.begin() + static_cast<ptrdiff_t>(i) + 1, pending.arguments.end());
        if (!checkBounds(pending.parameters, arguments, pending.module, pending.owner, rangeOf(parameter.defaultValue)))
        {
            return;
        }
    }
}

void Checker::noteDefaults(List<GenericParameter> parameters, TypeInfo* owner, const GenericArguments& arguments)
{
    if (std::ranges::none_of(parameters, [](const GenericParameter& parameter) { return parameter.defaultValue != nullptr; }))
    {
        return;
    }
    const PendingDefaults pending{parameters, module, owner, arguments};
    structsDone ? checkDefaults(pending) : pendingDefaults.push_back(pending);
}

const Type* Checker::valueParameterType(const GenericParameter& parameter, Module* home, TypeInfo* owner, const GenericArguments& arguments)
{
    const Visit visit(*this, home, owner, &arguments);
    const Type* type = resolveValueType(parameter.type, "a generic parameter is");
    if (type->isError() || type->is(TypeKind::Integer) || type->is(TypeKind::Bool) || type->is(TypeKind::Character))
    {
        return type;
    }
    error(rangeOf(parameter.type), "a generic parameter must be a type, an integer, a bool or a character, found {}", quoted(type))
        .explain("generic-arguments");
    return types.error;
}

const Node* Checker::asExpression(const NamedType& named)
{
    const Node* result = nullptr;
    for (const Name& name : named.path)
    {
        if (result == nullptr)
        {
            auto* first = program.arena.create<NameExpr>();
            first->name = name;
            first->firstToken = name.token;
            first->endToken = name.token + 1;
            result = first;
        }
        else
        {
            auto* member = program.arena.create<MemberExpr>();
            member->base = const_cast<Node*>(result);
            member->name = name;
            member->firstToken = named.firstToken;
            member->endToken = name.token + 1;
            result = member;
        }
    }
    return result;
}

bool Checker::checkBounds(
    List<GenericParameter> parameters, const GenericArguments& arguments, Module* home, TypeInfo* owner, SourceRange range)
{
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        for (const Node* bound : parameters[i].bounds)
        {
            const Type* interface = nullptr;
            {
                const Visit visit(*this, home, owner, &arguments);
                interface = resolveBound(bound);
            }
            if (interface != nullptr && !implements(arguments[i].type, *interface->info))
            {
                const Type* const given = arguments[i].type;
                const std::string name = toString(given);
                const bool isOwn = infoOf(given) != nullptr && infoOf(given)->module != nullptr && !isOfLibrary(*infoOf(given)->module);
                errorWithHint(range, std::format("'{}' does not implement '{}'", name, interface->name),
                    given->is(TypeKind::Optional) ? "check first that it is not null, or give a value for null with '\?\?'"
                        : given->is(TypeKind::Result)
                        ? "write 'try' before it to pass the error on, or 'catch (e) ...' after it to handle the error"
                        : given->is(TypeKind::Parameter)
                        ? std::format("write '{} : {}' where the parameter is declared", name, interface->name)
                        : isCore(*interface->info, "Owned") ? "use a type that owns its value, such as 'string' instead of 'str'; this one "
                                                              "points to something that can change or end"
                        : isOwn ? std::format("declare it, as in 'struct {} : {}', and add its methods", name, interface->name)
                                : "")
                    .note("the type parameter '{}' stands only for types with '{}'", parameters[i].name.text, interface->name)
                    .explain("missing-interface");
                return false;
            }
        }
    }
    return true;
}

const Type* Checker::resolveBound(const Node* node)
{
    const Type* type = resolveType(node);
    if (type->is(TypeKind::Interface))
    {
        return type;
    }
    if (!type->isError())
    {
        error(rangeOf(node), "{} is not an interface", quoted(type))
            .help("write the name of an interface behind ':'")
            .explain("missing-interface");
    }
    return nullptr;
}

GenericArguments Checker::abstractArguments(List<GenericParameter> parameters, TypeInfo* owner)
{
    GenericArguments arguments;
    for (const GenericParameter& parameter : parameters)
    {
        std::string_view name = parameter.name.text;
        if (types.find(name) != nullptr || isBuiltinFunction(name) || name == "Self" || name == "_")
        {
            error(rangeOf(parameter.name), "'{}' is a built-in name", name).help("choose another name, such as 'T'");
            name = {}; // The name keeps its other meaning.
        }
        else if (symbols().contains(name))
        {
            error(rangeOf(parameter.name), "'{}' is already declared in this module", name)
                .help("choose another name, such as 'T'")
                .explain("duplicate-name");
        }
        else if (std::ranges::contains(arguments, name, &GenericArgument::name) ||
            (owner != nullptr && std::ranges::contains(owner->arguments, name, &GenericArgument::name)))
        {
            error(rangeOf(parameter.name), "there are two generic parameters named '{}'", name)
                .help("rename one of them")
                .explain("duplicate-name");
        }
        GenericArgument argument{.name = name, .isAbstract = true};
        if (parameter.type == nullptr)
        {
            ParameterInfo& info = program.parameters.emplace_back();
            info.name = name;
            info.module = module;
            info.declaration = &parameter;
            info.isAbstract = true;
            info.type = argument.type = types.parameter(name, &info);
        }
        else
        {
            const Type* type = valueParameterType(parameter, module, owner, arguments);
            argument.value = make(ExprKind::Unknown, type, rangeOf(parameter.name));
            argument.value->index = ++unknownValues;
        }
        arguments.push_back(argument);
        noteArgument(parameter.name, argument);
    }
    return arguments;
}

void Checker::makeIdentity(Template& generic)
{
    if (std::exchange(generic.hasIdentity, true))
    {
        return;
    }
    const Visit visit(*this, generic.module, nullptr);
    const GenericArguments arguments = abstractArguments(generic.parameters, nullptr);
    giveScope(arguments, nullptr);
    noteDefaults(generic.parameters, nullptr, arguments);
    instantiate(generic, arguments, true);
}

void Checker::giveScope(const GenericArguments& arguments, const TypeInfo* owner)
{
    GenericArguments& scope = program.scopes.emplace_back(arguments);
    if (owner != nullptr)
    {
        scope.insert(scope.end(), owner->arguments.begin(), owner->arguments.end());
    }
    for (const GenericArgument& argument : arguments)
    {
        if (argument.type != nullptr)
        {
            static_cast<ParameterInfo&>(*argument.type->info).scope = &scope;
        }
    }
}

void Checker::makeIdentity(Function& generic)
{
    const TypeInfo* owner = generic.owner;
    const bool isOther = owner != nullptr && !owner->arguments.empty() && !owner->isIdentity;
    if (!generic.isTemplate || generic.isRequirement || isOther || !withIdentity.insert(&generic).second)
    {
        return;
    }
    const Visit visit(*this, generic.module, generic.owner);
    const GenericArguments arguments = abstractArguments(generic.declaration->generics, generic.owner);
    giveScope(arguments, generic.owner);
    noteDefaults(generic.declaration->generics, generic.owner, arguments);
    instantiate(generic, arguments)->isIdentity = true;
}

Function* Checker::instantiate(Function& generic, const GenericArguments& arguments)
{
    Function*& made = functionInstances[&generic][keyOf(arguments)];
    if (made == nullptr)
    {
        const Visit visit(*this, generic.module, generic.owner);
        made = declareFunction(*generic.declaration, generic.owner, false);
        made->isExtern = false;
        made->isExported = generic.isExtern || generic.isExported;
        made->isTemplate = false;
        made->isAbstract |= std::ranges::any_of(arguments, isAbstractArgument);
        made->arguments = arguments;
        made->linkName += argumentList(arguments);
    }
    return made;
}

Function* Checker::withArguments(Function& function, List<Node*> nodes, SourceRange range)
{
    if (nodes.empty() && !function.isTemplate)
    {
        return &function;
    }
    const List<GenericParameter> parameters = function.isTemplate ? function.declaration->generics : List<GenericParameter>();
    if (nodes.empty() &&
        std::ranges::any_of(parameters, [](const GenericParameter& parameter) { return parameter.defaultValue == nullptr; }))
    {
        errorWithHint(range, std::format("'{}' needs type arguments here", function.name),
            std::format("write them, as in '{}<{}>'", function.name, parameterNames(parameters)))
            .explain("generic-arguments");
        return nullptr;
    }
    if (parameters.empty())
    {
        error(range, "'{}' is not generic, so it takes no type arguments", function.name)
            .help("remove the types between '<' and '>'")
            .explain("generic-arguments");
        return nullptr;
    }
    GenericArguments arguments;
    if (!resolveArguments(parameters, nodes, function.module, function.owner, function.name, range, arguments) ||
        isDeep(arguments, range, function.name))
    {
        return nullptr;
    }
    Function* const made = instantiate(function, arguments);
    noteUse(made, range);
    return made;
}

Function* Checker::inferArguments(Function& generic, const CallExpr& node, List<Node*> written, const Type* wanted, Arguments& given)
{
    const SourceRange range = rangeOf(&node);
    const FunctionDecl& declaration = *generic.declaration;
    const List<GenericParameter> parameters = declaration.generics;
    if (written.size() > parameters.size())
    {
        withArguments(generic, written, range); // Reports it.
        return nullptr;
    }
    GenericArguments arguments;
    for (size_t i = 0; i < written.size(); ++i)
    {
        if (!resolveArgument(parameters[i], written[i], generic.module, generic.owner, arguments))
        {
            return nullptr;
        }
    }
    for (size_t i = written.size(); i < parameters.size(); ++i)
    {
        arguments.push_back({.name = parameters[i].name.text});
    }
    const auto isKnown = [&]
    {
        return std::ranges::none_of(
            arguments, [](const GenericArgument& argument) { return argument.type == nullptr && argument.value == nullptr; });
    };
    if (!isKnown())
    {
        learnFromArguments(generic, node, wanted, given, arguments);
    }
    for (size_t i = 0; i < arguments.size(); ++i)
    {
        if (arguments[i].type == nullptr && arguments[i].value == nullptr)
        {
            if (parameters[i].defaultValue != nullptr)
            {
                GenericArguments before(arguments.begin(), arguments.begin() + static_cast<ptrdiff_t>(i));
                if (!addDefault(parameters[i], generic.module, generic.owner, before))
                {
                    return nullptr;
                }
                arguments[i] = before.back();
                continue;
            }
            if (std::ranges::any_of(given, [](const Expr* value) { return value != nullptr && value->kind == ExprKind::Error; }))
            {
                return nullptr; // Reported already.
            }
            errorWithHint(range,
                std::format("the type argument '{}' of '{}' cannot be inferred from the call", arguments[i].name, generic.name),
                std::format("write it, as in '{}<{}>(...)'", generic.name, parameterNames(parameters)))
                .explain("generic-arguments");
            return nullptr;
        }
    }
    if (!checkBounds(parameters, arguments, generic.module, generic.owner, range) || isDeep(arguments, range, generic.name))
    {
        return nullptr;
    }
    Function* const made = instantiate(generic, arguments);
    noteUse(made, range);
    return made;
}

void Checker::learnFromArguments(
    const Function& generic, const CallExpr& node, const Type* wanted, Arguments& given, GenericArguments& arguments)
{
    const FunctionDecl& declaration = *generic.declaration;
    const auto patternOf = [&](size_t i) -> const Node*
    { return i < declaration.parameters.size() ? declaration.parameters[i].type : nullptr; };
    const auto learn = [&](const Node* pattern, const Type* actual)
    {
        const Visit visit(*this, generic.module, generic.owner);
        unify(pattern, actual, arguments);
    };
    const auto learnFrom = [&](size_t i, const Expr* value)
    {
        const auto* slice = as<SliceType>(patternOf(i));
        const Type* item = value->type->is(TypeKind::Array) ? value->type->element : itemOf(value->type);
        if (slice != nullptr && item != nullptr)
        {
            learn(slice->element, item);
        }
        else
        {
            learn(patternOf(i), value->type);
        }
    };
    for (size_t i = 0; i < given.size(); ++i)
    {
        if (given[i] != nullptr && !given[i]->isUntyped && given[i]->kind != ExprKind::Null && patternOf(i) != nullptr)
        {
            learnFrom(i, given[i]);
        }
    }
    learnFromBounds(generic, arguments);
    const GenericArguments sure = arguments;
    if (wanted != nullptr && !wanted->isError())
    {
        const auto* named = as<NamedType>(declaration.result);
        const bool isWhole = named != nullptr && named->path.size() == 1 && named->arguments.empty();
        const Type* target = wanted;
        while (isWhole && (target->is(TypeKind::Optional) || target->is(TypeKind::Result)))
        {
            target = target->element;
        }
        const GenericArguments before = arguments;
        learn(declaration.result, target);
        // The wanted type is a guess, which literals can prove wrong.
        for (size_t i = 0; i < given.size(); ++i)
        {
            const auto* pattern = as<NamedType>(patternOf(i));
            if (given[i] == nullptr || !given[i]->isUntyped || pattern == nullptr || pattern->path.size() != 1)
            {
                continue;
            }
            const auto found = std::ranges::find(arguments, pattern->path[0].text, &GenericArgument::name);
            if (found != arguments.end() && found->type != nullptr &&
                tryCoerce(program.arena.create<Expr>(*given[i]), found->type) == nullptr)
            {
                arguments = before;
            }
        }
    }
    // A whole number can stand for one with a fraction, but not the other way round.
    const auto learnFromNumbers = [&](bool isWhole)
    {
        for (size_t i = 0; i < given.size(); ++i)
        {
            if (given[i] != nullptr && given[i]->isUntyped && patternOf(i) != nullptr)
            {
                const Expr* settled = settle(program.arena.create<Expr>(*given[i]));
                if (settled->kind != ExprKind::Error && settled->type->is(TypeKind::Integer) == isWhole)
                {
                    learnFrom(i, settled);
                }
            }
        }
    };
    learnFromNumbers(false);
    // The items of a list say what it is, if nothing else does.
    for (size_t i = 0; i < given.size(); ++i)
    {
        const auto* list = given[i] == nullptr ? as<ArrayLiteral>(node.arguments[i]) : nullptr;
        const auto* slice = as<SliceType>(patternOf(i));
        const auto isPlain = [&](const Node* item) { return !needsType(item) && as<LambdaExpr>(item) == nullptr; };
        if (list != nullptr && !list->elements.empty() && slice != nullptr && !isSettled(slice, arguments) &&
            std::ranges::all_of(list->elements, isPlain))
        {
            given[i] = checkValue(list, nullptr);
            learnFrom(i, given[i]);
        }
    }
    learnFromNumbers(true);
    // A short function gets the types of its parameters from what is known by
    // now, and its result can tell the rest.
    for (size_t i = 0; i < given.size(); ++i)
    {
        const auto* lambda = as<LambdaExpr>(node.arguments[i]);
        const auto* pattern = as<FunctionType>(patternOf(i));
        if (given[i] != nullptr || lambda == nullptr || pattern == nullptr || pattern->parameters.size() != lambda->parameters.size())
        {
            continue;
        }
        std::vector<const Type*> wantedTypes;
        std::vector<PassMode> modes;
        {
            const Visit visit(*this, generic.module, generic.owner, &arguments);
            for (const ParameterType& parameter : pattern->parameters)
            {
                wantedTypes.push_back(isSettled(parameter.type, arguments) ? resolveType(parameter.type) : nullptr);
                modes.push_back(modeOf(parameter.mode, parameter.type));
            }
        }
        given[i] = checkLambda(*lambda, wantedTypes, nullptr, program.arena.copy(modes));
        if (given[i]->type->is(TypeKind::Function))
        {
            // What it gives back counts more than the guess from the wanted type.
            const auto* result = as<NamedType>(pattern->result);
            const auto guess = result == nullptr || result->path.size() != 1
                ? arguments.end()
                : std::ranges::find(arguments, result->path[0].text, &GenericArgument::name);
            if (guess != arguments.end() && sure[static_cast<size_t>(guess - arguments.begin())].type == nullptr)
            {
                const Type* const guessed = std::exchange(guess->type, nullptr);
                learn(pattern, given[i]->type);
                guess->type = guess->type == nullptr ? guessed : guess->type;
                continue;
            }
            learn(pattern, given[i]->type);
        }
    }
}

bool Checker::isSettled(const Node* pattern, const GenericArguments& arguments)
{
    const auto isMissing = [&](std::string_view name)
    {
        const auto found = std::ranges::find(arguments, name, &GenericArgument::name);
        return found != arguments.end() && found->type == nullptr && found->value == nullptr;
    };
    const auto* named = as<NamedType>(pattern);
    const auto* name = as<NameExpr>(pattern);
    if ((named != nullptr && named->path.size() == 1 && isMissing(named->path[0].text)) || (name != nullptr && isMissing(name->name.text)))
    {
        return false;
    }
    bool isGood = true;
    forEachChild(pattern, [&](const Node* child) { isGood = isGood && isSettled(child, arguments); });
    return isGood;
}

void Checker::learnFromBounds(const Function& generic, GenericArguments& arguments)
{
    const List<GenericParameter> parameters = generic.declaration->generics;
    const Visit visit(*this, generic.module, generic.owner);
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        const Type* type = arguments[i].type;
        TypeInfo* info = type == nullptr ? nullptr
            : type->is(TypeKind::Struct) ? static_cast<TypeInfo*>(type->structure)
            : type->is(TypeKind::Enum)   ? type->enumeration
                                         : type->info;
        if (info == nullptr)
        {
            continue;
        }
        resolveBases(*info);
        for (const Node* bound : parameters[i].bounds)
        {
            for (const TypeInfo* interface : info->interfaces)
            {
                unify(bound, interface->type, arguments);
            }
        }
    }
}

void Checker::unify(const Node* pattern, const Type* actual, GenericArguments& arguments)
{
    if (pattern == nullptr || actual->isError())
    {
        return;
    }
    if (const auto* named = as<NamedType>(pattern))
    {
        if (named->path.size() == 1 && named->arguments.empty())
        {
            const auto found = std::ranges::find(arguments, named->path[0].text, &GenericArgument::name);
            const bool isValue = actual->is(TypeKind::Void) || actual->is(TypeKind::Never);
            if (found != arguments.end() && found->type == nullptr && found->value == nullptr && !isValue)
            {
                found->type = actual;
            }
            return;
        }
        const TypeInfo* info = actual->is(TypeKind::Struct) ? static_cast<const TypeInfo*>(actual->structure)
            : actual->is(TypeKind::Enum)                    ? actual->enumeration
                                                            : actual->info;
        if (actual->is(TypeKind::Vector) && named->path.size() == 1 && named->path[0].text == "vector" && named->arguments.size() == 2)
        {
            unify(named->arguments[0], actual->element, arguments);
            unifyLength(named->arguments[1], actual, arguments);
            return;
        }
        const Template* generic = findTemplate(*named);
        if (generic == nullptr || info == nullptr || info->origin != generic->node || info->arguments.size() < named->arguments.size())
        {
            return;
        }
        for (size_t i = 0; i < named->arguments.size(); ++i)
        {
            const GenericArgument& known = info->arguments[i];
            if (known.type != nullptr)
            {
                unify(named->arguments[i], known.type, arguments);
            }
            else
            {
                unifyValue(named->arguments[i], known, arguments);
            }
        }
        return;
    }
    if (const auto* pointer = as<PointerType>(pattern))
    {
        if (actual->is(TypeKind::Pointer) || actual->is(TypeKind::InterfacePointer))
        {
            unify(pointer->target, actual->element, arguments);
        }
    }
    else if (const auto* slice = as<SliceType>(pattern))
    {
        if (actual->is(TypeKind::Slice))
        {
            unify(slice->element, actual->element, arguments);
        }
        else if (actual->is(TypeKind::Pointer) && actual->element->is(TypeKind::Array))
        {
            // Not the right type, but then the error can say what to write.
            unify(slice->element, actual->element->element, arguments);
        }
    }
    else if (const auto* array = as<ArrayType>(pattern))
    {
        if (actual->is(TypeKind::Array))
        {
            unify(array->element, actual->element, arguments);
            unifyLength(array->length, actual, arguments);
        }
    }
    else if (const auto* optional = as<OptionalType>(pattern))
    {
        unify(optional->value, actual->is(TypeKind::Optional) ? actual->element : actual, arguments);
    }
    else if (const auto* result = as<ResultType>(pattern))
    {
        const bool isResult = actual->is(TypeKind::Result);
        unify(result->value, isResult ? actual->element : actual, arguments);
        if (isResult)
        {
            unify(result->error, actual->failure, arguments);
        }
    }
    else if (const auto* function = as<FunctionType>(pattern))
    {
        if (actual->is(TypeKind::Function) && actual->parameters.size() == function->parameters.size())
        {
            unify(function->result, actual->element, arguments);
            for (size_t i = 0; i < function->parameters.size(); ++i)
            {
                unify(function->parameters[i].type, actual->parameters[i], arguments);
            }
        }
    }
}

void Checker::unifyLength(const Node* pattern, const Type* actual, GenericArguments& arguments)
{
    Expr* length = lengthOf(actual, {});
    unifyValue(pattern, {.name = {}, .value = length, .isAbstract = length->kind == ExprKind::Unknown}, arguments);
}

void Checker::unifyValue(const Node* pattern, const GenericArgument& known, GenericArguments& arguments)
{
    std::string_view name;
    if (const auto* named = as<NamedType>(pattern); named != nullptr && named->path.size() == 1)
    {
        name = named->path[0].text;
    }
    else if (const auto* expression = as<NameExpr>(pattern))
    {
        name = expression->name.text;
    }
    const auto found = std::ranges::find(arguments, name, &GenericArgument::name);
    if (!name.empty() && found != arguments.end() && found->type == nullptr && found->value == nullptr)
    {
        found->value = known.value;
        found->isAbstract = known.isAbstract;
    }
}

const Checker::Template* Checker::findTemplate(const NamedType& named)
{
    Module* where = module;
    for (size_t i = 0; i < named.path.size(); ++i)
    {
        Symbols& names = symbolsOf[where];
        const auto found = names.find(named.path[i].text);
        if (found == names.end())
        {
            const Symbol* everywhere = named.path.size() == 1 ? coreSymbol(named.path[0].text) : nullptr;
            return everywhere != nullptr ? everywhere->generic : nullptr;
        }
        if (i + 1 == named.path.size())
        {
            return found->second.generic;
        }
        const auto next = where->imports.find(found->second.import);
        if (next == where->imports.end() || next->second == nullptr)
        {
            return nullptr;
        }
        where = next->second;
    }
    return nullptr;
}

} // namespace tempra
