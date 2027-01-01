#include "semantic/Checker.h"
#include "semantic/LibraryFiles.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

const Type* Checker::resolveType(const Node* node)
{
    switch (node->kind)
    {
    case NodeKind::NamedType: return resolveNamed(*as<NamedType>(node));
    case NodeKind::PointerType:
    {
        const auto& pointer = *as<PointerType>(node);
        const Type* target = resolveType(pointer.target);
        if (target->is(TypeKind::Never) || (target->is(TypeKind::Void) && pointer.ownership != Ownership::Raw))
        {
            errorWithHint(rangeOf(node), std::format("a pointer cannot point to {}, which has no values", quoted(target)),
                target->is(TypeKind::Void) ? "write 'raw *void' for a pointer of C whose type is not known" : "use another type");
            return types.error;
        }
        return target->is(TypeKind::Interface) ? types.interfacePointer(target, pointer.isMutable, pointer.ownership)
                                               : types.pointer(target, pointer.isMutable, pointer.ownership);
    }
    case NodeKind::SliceType:
    {
        const auto& slice = *as<SliceType>(node);
        return types.slice(resolveValueType(slice.element, "a slice holds"), slice.isMutable, slice.ownership);
    }
    case NodeKind::ArrayType:
    {
        const auto& array = *as<ArrayType>(node);
        const Type* element = resolveValueType(array.element, "an array holds");
        const std::optional<uint64_t> length = arrayLength(array.length);
        if (!length)
        {
            return types.error;
        }
        const Type* type = types.array(element, *length);
        if (!structsDone)
        {
            pendingArrays.push_back({type, rangeOf(node), module});
            return type;
        }
        return checkArraySize(type, rangeOf(node)) ? type : types.error;
    }
    case NodeKind::OptionalType: return types.optional(resolveValueType(as<OptionalType>(node)->value, "an optional holds"));
    case NodeKind::FunctionType:
    {
        const auto& function = *as<FunctionType>(node);
        const Type* result = resolveType(function.result);
        std::vector<const Type*> parameters;
        std::vector<PassMode> modes;
        for (const ParameterType& parameter : function.parameters)
        {
            parameters.push_back(resolveValueType(parameter.type, "a parameter is"));
            modes.push_back(modeOf(parameter.mode, parameter.type));
        }
        return types.function(result, parameters, modes, function.ownership);
    }
    case NodeKind::ResultType:
    {
        const auto& result = *as<ResultType>(node);
        const Type* value = resolveType(result.value);
        if (result.error == nullptr)
        {
            errorWithHint(rangeOf(node), "the error type must be named here", "write it before '!', as in 'SystemError!int32'")
                .note("only a function with a body can leave it out");
            return types.error;
        }
        const Type* failure = resolveErrorType(result.error);
        return types.result(value, failure);
    }
    case NodeKind::ErrorNode: ++errorsFound; return types.error;
    default: error(rangeOf(node), "expected a type").help("write the name of a type, such as 'int32' or 'string'"); return types.error;
    }
}

PassMode Checker::modeOf(PassMode written, const Node* type)
{
    if (const auto* optional = as<OptionalType>(type))
    {
        return modeOf(written, optional->value);
    }
    const auto* pointer = as<PointerType>(type);
    const auto* slice = as<SliceType>(type);
    const auto* function = as<FunctionType>(type);
    const bool isOwned = (pointer != nullptr && pointer->ownership == Ownership::Owned) ||
        (slice != nullptr && slice->ownership == Ownership::Owned) || (function != nullptr && function->ownership == Ownership::Owned);
    return written == PassMode::Read && isOwned ? PassMode::Take : written;
}

const Type* Checker::resolveErrorType(const Node* node)
{
    const Type* type = resolveType(node);
    if (!type->isError() && !type->is(TypeKind::Enum))
    {
        error(rangeOf(node), "an error must be an enum, found {}", quoted(type))
            .help("declare one, as in 'enum LoadError {{ NotFound }}'")
            .explain("unhandled-error");
        return types.error;
    }
    return type;
}

const Type* Checker::resolveValueType(const Node* node, std::string_view use)
{
    const Type* type = resolveType(node);
    if (type->is(TypeKind::Void) || type->is(TypeKind::Never))
    {
        error(rangeOf(node), "{} a value, but {} has none", use, quoted(type));
        return types.error;
    }
    if (type->is(TypeKind::Interface))
    {
        if (currentType != nullptr && type == currentType->type && mentionsSelf(node))
        {
            return type; // Stands for the type that has the interface.
        }
        errorWithHint(rangeOf(node), std::format("{} a value, but {} is an interface", use, quoted(type)),
            std::format("use a pointer, as in '*{}', or a generic parameter", type->name))
            .explain("interface-value");
        return types.error;
    }
    if (type->is(TypeKind::Struct) && type->structure->isClass)
    {
        errorWithHint(rangeOf(node),
            std::format("{} a value, but objects of the class {} are used only through a pointer", use, quoted(type)),
            std::format("write 'own *{}' to own one, or '*{}' to borrow it", type->name, type->name))
            .explain("class-objects");
        return types.error;
    }
    if (isOpaque(type))
    {
        errorWithHint(rangeOf(node), std::format("{} a value, but C hides what is in {}", use, quoted(type)),
            std::format("use a pointer, as in '?raw *{}'", type->name));
        return types.error;
    }
    return type;
}

const Type* Checker::targetOf(const AliasDecl& alias)
{
    if (!alias.isComputed)
    {
        return resolveType(alias.target);
    }
    const Body outer = enterComptime();
    body.buildsType = true;
    Expr* value = checkValue(alias.target, types.typeType);
    body = outer;
    if (value->kind == ExprKind::Error)
    {
        return types.error;
    }
    if (!value->type->is(TypeKind::Type))
    {
        errorWithHint(
            rangeOf(alias.target), std::format("expected a type, found {}", quoted(value->type)), "call a function that returns 'Type'")
            .explain("compile-time");
        return types.error;
    }
    value = computeConstant(value, alias.target, "this type");
    if (value->kind == ExprKind::Type)
    {
        return value->made;
    }
    // If it depends on what stands for the parameters, code that uses it is
    // checked only when that is known.
    return types.error;
}

Expr* Checker::typeExpr(const Type* type, SourceRange range)
{
    if (type->isError())
    {
        return errorExpr(range);
    }
    if (type->is(TypeKind::Void) || type->is(TypeKind::Never) || type->is(TypeKind::Interface) || isOpaque(type))
    {
        error(range, "{} has no values, so a function cannot return it as a type", quoted(type));
        return errorExpr(range);
    }
    Expr* expr = make(ExprKind::Type, types.typeType, range);
    expr->made = type;
    return expr;
}

Expr* Checker::checkStructType(const StructExpr& node)
{
    const SourceRange range = rangeOf(&node);
    if (!body.buildsType || body.function == nullptr)
    {
        errorWithHint(range, "a struct without a name is allowed only as the result of a function that returns 'Type'",
            "declare it outside of the function, with a name")
            .explain("compile-time");
        return errorExpr(range);
    }
    // It can name what the function around it was made for.
    GenericArguments arguments = body.function->arguments;
    if (const TypeInfo* owner = typeAround(*body.function))
    {
        arguments.insert(arguments.end(), owner->arguments.begin(), owner->arguments.end());
    }
    auto* declaration = program.arena.create<StructDecl>();
    declaration->firstToken = node.firstToken;
    declaration->endToken = node.endToken;
    declaration->name = {body.function->declaration->name.text, node.firstToken};
    declaration->members = node.members;
    return typeExpr(makeType(declaration, arguments, body.function->isIdentity), range);
}

void Checker::linkNames()
{
    for (Module& item : set.modules)
    {
        for (auto& [name, symbol] : symbolsOf[&item])
        {
            linkName(item, name, symbol);
        }
    }
}

void Checker::linkName(Module& user, std::string_view name, Symbol& symbol)
{
    if (symbol.source == nullptr || symbol.original != nullptr || symbol.type != nullptr)
    {
        return;
    }
    const Visit visit(*this, &user, nullptr);
    Symbol* found = nullptr;
    Module* home = user.imports.at(symbol.source);
    if (symbol.isBusy)
    {
        error(symbol.range, "the import of '{}' leads back to itself", name).help("import it from the module that declares it");
    }
    else if (home != nullptr)
    {
        symbol.isBusy = true;
        if (const auto other = symbolsOf[home].find(name); other != symbolsOf[home].end())
        {
            linkName(*home, name, other->second);
        }
        found = findIn(*home, *std::ranges::find(symbol.source->names, name, &Name::text));
        symbol.isBusy = false;
    }
    if (symbol.type != nullptr)
    {
        return; // It led back to this one, which is reported.
    }
    if (found == nullptr)
    {
        symbol.type = types.error; // This is reported, and what uses the name stays quiet.
        return;
    }
    const Symbol own = symbol;
    symbol = *found;
    symbol.original = found->original != nullptr ? found->original : found;
    symbol.home = found->original != nullptr ? found->home : home;
    symbol.source = own.source;
    symbol.access = own.access;
    symbol.range = own.range;
    symbol.isUsed = false;
    std::erase_if(symbol.functions, [&](const Function* each) { return !isVisible(each->access, *home); });
    if (found->import != nullptr)
    {
        // A module that is imported there, and is known here as well now.
        user.imports.emplace(found->import, home->imports.at(found->import));
    }
}

void Checker::resolveAlias(std::string_view name, Symbol& symbol)
{
    if (symbol.original != nullptr)
    {
        const Visit visit(*this, symbol.home, nullptr);
        resolveAlias(name, *symbol.original);
        symbol.type = symbol.original->type;
        symbol.scope = symbol.original->scope;
        return;
    }
    if (symbol.alias == nullptr || symbol.type != nullptr)
    {
        return;
    }
    if (symbol.isBusy)
    {
        error(symbol.range, "the alias '{}' refers to itself", name).help("name another type behind '='");
        symbol.type = types.error;
        return;
    }
    symbol.isBusy = true;
    const Visit visit(*this, module, nullptr);
    const Type* target = targetOf(*symbol.alias);
    if (symbol.type == nullptr)
    {
        symbol.type = target;
    }
    if (target->is(TypeKind::Struct) && target->structure->isCpp && !isOpaque(target))
    {
        symbol.scope = target->structure->module; // The names in a class of C++ belong to the alias too.
    }
}

Module* Checker::follow(Symbol& symbol)
{
    symbol.isUsed = true;
    const auto found = module->imports.find(symbol.import);
    return found != module->imports.end() ? found->second : nullptr;
}

Checker::Symbol* Checker::findIn(Module& other, const Name& name)
{
    Symbol* const found = lookIn(other, name.text);
    if (found == nullptr)
    {
        Report report = error(rangeOf(name), "{}'{}' has no '{}'",
            other.isCpp          ? ""
                : other.isHeader ? "the C header "
                                 : "the module ",
            other.name, name.text);
        if (!other.isHeader)
        {
            std::set<std::string_view> names;
            for (const auto& [each, symbol] : symbolsOf[&other])
            {
                if (symbol.access != Access::File)
                {
                    names.insert(each);
                }
            }
            report.helpText(meantOf(name.text, names));
        }
        report.explain("unknown-member");
        return nullptr;
    }
    if (found->functions.size() < 2)
    {
        noteSymbol(name, *found, &other); // A call finds out which one of several is meant.
    }
    if (other.isHeader && (vouchers.contains({module, &other}) || vouchers.contains({nullptr, &other})))
    {
        vouchedFor.emplace(module,
            !found->functions.empty() ? found->functions[0]
                : found->isChangeable ? static_cast<const void*>(found->value->a->a->function)
                                      : found->global);
    }
    if (!isVisible(found->access, other))
    {
        reportHidden(found->access, name, std::format("the module '{}'", other.name));
        return nullptr;
    }
    return found;
}

Checker::Symbol* Checker::lookIn(Module& other, std::string_view name)
{
    Symbols& names = symbolsOf[&other];
    if (const auto found = names.find(name); found != names.end())
    {
        return &found->second;
    }
    // Headers have many names, so each is looked up when it is needed.
    std::optional<CSymbol> found = other.isHeader ? headers.find(other, name) : std::nullopt;
    return found ? &names.emplace(program.texts.emplace_back(name), symbolFor(std::move(*found))).first->second : nullptr;
}

Checker::Symbol Checker::symbolFor(CSymbol found)
{
    return {.functions = std::move(found.functions),
        .global = found.global,
        .type = found.type,
        .value = found.value,
        .isChangeable = found.isChangeable,
        .genericInCpp = found.generic,
        .scope = found.scope,
        .problem = std::move(found.problem),
        .access = Access::Public};
}

Checker::Symbol* Checker::instantiateCpp(Symbol& generic, const Name& name, Module* where, List<Node*> nodes)
{
    if (nodes.empty())
    {
        errorWithHint(rangeOf(name), std::format("'{}' is a template and needs type arguments", name.text),
            std::format("write them, as in '{}<int32>'", name.text))
            .explain("generic-arguments");
        return nullptr;
    }
    GenericArguments arguments;
    for (size_t i = 0; i < nodes.size(); ++i)
    {
        GenericArgument argument;
        if (headers.takesType(*generic.genericInCpp, i))
        {
            argument.type = resolveType(nodes[i]);
            if (argument.type->isError())
            {
                return nullptr;
            }
        }
        else
        {
            const auto* named = as<NamedType>(nodes[i]);
            argument.value = checkConstant(named != nullptr ? asExpression(*named) : nodes[i], types.int64, "a template argument");
            if (argument.value->kind == ExprKind::Error)
            {
                return nullptr;
            }
        }
        arguments.push_back(argument);
    }
    // Each set of arguments gives a symbol of its own.
    const std::string key = std::format("{}<{}", name.text, keyOf(arguments));
    Symbols& names = symbolsOf[where];
    auto found = names.find(key);
    if (found == names.end())
    {
        found =
            names.emplace(program.texts.emplace_back(key), symbolFor(headers.instantiate(*where, *generic.genericInCpp, arguments))).first;
    }
    if (!found->second.problem.empty())
    {
        error(rangeOf(name), "'{}' cannot be used: {}", name.text, found->second.problem);
        return nullptr;
    }
    return &found->second;
}

bool Checker::isOpaque(const Type* type)
{
    if (!type->is(TypeKind::Struct))
    {
        return false;
    }
    if (type->structure->isCpp)
    {
        resolveStruct(*type->structure);
    }
    return type->structure->isOpaque;
}

bool Checker::isVouchedFor(const Function& function)
{
    if (isVouchedFor(&function))
    {
        return true;
    }
    if (function.module == nullptr || !function.module->isCpp)
    {
        return false;
    }
    const bool isKnown = std::ranges::any_of(vouchers,
        [&](const auto& each) { return (each.first == nullptr || each.first == module) && headers.declares(*each.second, function); });
    if (isKnown)
    {
        vouchedFor.emplace(module, &function);
    }
    return isKnown;
}

bool Checker::isVisible(Access access, const Module& where) const
{
    switch (access)
    {
    case Access::Public: return true;
    case Access::Internal: return &where == module || (where.package == module->package && where.isLibrary == module->isLibrary);
    default: return &where == module;
    }
}

void Checker::reportHidden(Access access, const Name& name, const std::string& where)
{
    const std::string_view who = access == Access::Internal ? "the project"
        : access == Access::Protected                       ? "its class and those that derive from it"
                                                            : "its file";
    errorWithHint(rangeOf(name), std::format("'{}' of {} can be used only in {}", name.text, where, who),
        "write 'public' or 'internal' before its declaration, or use something that is public")
        .explain("private-name");
}

bool Checker::meansModule(std::string_view name, std::string_view member)
{
    const auto found = symbols().find(name);
    if (found == symbols().end() || found->second.import == nullptr || extensions.contains(member))
    {
        return false;
    }
    const auto imported = module->imports.find(found->second.import);
    if (imported == module->imports.end() || imported->second == nullptr)
    {
        return false;
    }
    const Symbol* symbol = lookIn(*imported->second, member);
    const bool isType = symbol != nullptr && (symbol->type != nullptr || symbol->generic != nullptr || symbol->alias != nullptr);
    if (!isType || !isVisible(symbol->access, *imported->second))
    {
        return false;
    }
    const Type* type = nullptr;
    if (const Local* local = findLocal(name))
    {
        type = local->type;
    }
    else if (currentType->type->is(TypeKind::Struct))
    {
        const auto fields = std::span(currentType->type->structure->fields.begin(), currentType->type->structure->fields.end());
        const auto field = std::ranges::find(fields, name, &Field::name);
        type = field != fields.end() ? field->type : nullptr;
    }
    while (type != nullptr && type->is(TypeKind::Pointer))
    {
        type = type->element;
    }
    return type != nullptr && !type->isError() && !hasField(type, member) && methodsOf(type, member).empty();
}

Checker::ModulePath Checker::asModule(const Node* node, std::string_view wanted)
{
    if (const auto* name = as<NameExpr>(node))
    {
        const auto found = symbols().find(name->name.text);
        const bool isHidden = findLocal(name->name.text) != nullptr || isMember(name->name.text);
        if (found == symbols().end() || (isHidden && (wanted.empty() || !meansModule(name->name.text, wanted))))
        {
            return {};
        }
        Symbol& symbol = found->second;
        resolveAlias(name->name.text, symbol);
        if (symbol.import == nullptr && symbol.scope == nullptr)
        {
            return {};
        }
        noteSymbol(name->name, symbol, module);
        return {true, symbol.scope != nullptr ? const_cast<Module*>(symbol.scope) : follow(symbol)};
    }
    const auto* member = as<MemberExpr>(node);
    if (member == nullptr)
    {
        return {};
    }
    const ModulePath base = asModule(member->base);
    if (base.module == nullptr || !member->name)
    {
        return base;
    }
    if (base.module->isCpp)
    {
        const auto isInHeader = [&](const Symbol* symbol) { return symbol != nullptr && symbol->scope != nullptr; };
        Symbol* symbol = lookIn(*base.module, member->name.text);
        if (symbol != nullptr && symbol->genericInCpp != nullptr && !member->arguments.empty() && symbol->functions.empty())
        {
            symbol = instantiateCpp(*symbol, member->name, base.module, member->arguments);
        }
        return isInHeader(symbol) ? ModulePath{true, const_cast<Module*>(symbol->scope)} : ModulePath{};
    }
    // Not every member of a module is a module, so nothing is reported.
    const auto found = symbolsOf[base.module].find(member->name.text);
    if (found == symbolsOf[base.module].end() || found->second.import == nullptr || !isVisible(found->second.access, *base.module))
    {
        return {};
    }
    noteSymbol(member->name, found->second, base.module);
    const Visit visit(*this, base.module, nullptr);
    return {true, follow(found->second)};
}

Checker::Outside Checker::asOutside(const Node* node)
{
    const auto* member = as<MemberExpr>(node);
    const ModulePath path = member != nullptr ? asModule(member->base, member->name.text) : ModulePath{};
    if (!path.isModule)
    {
        return {};
    }
    if (path.module == nullptr || !member->name)
    {
        return {true, nullptr, nullptr};
    }
    return {true, findIn(*path.module, member->name), path.module};
}

const Type* Checker::typeOf(Symbol& symbol, const Name& name, Module* where, List<Node*> arguments)
{
    {
        const Visit visit(*this, where, nullptr);
        resolveAlias(name.text, symbol);
    }
    if (!symbol.problem.empty())
    {
        error(rangeOf(name), "'{}' cannot be used: {}", name.text, symbol.problem);
        return types.error;
    }
    if (symbol.genericInCpp != nullptr && symbol.type == nullptr)
    {
        const Symbol* made = instantiateCpp(symbol, name, where, arguments);
        if (made != nullptr && made->type == nullptr)
        {
            error(rangeOf(name), "'{}' is not a type", name.text).help("write the name of a type here, such as 'int32' or 'string'");
        }
        return made != nullptr && made->type != nullptr ? made->type : types.error;
    }
    if (symbol.generic != nullptr)
    {
        return instantiate(*symbol.generic, arguments, rangeOf(name));
    }
    if (!arguments.empty())
    {
        error(rangeOf(name), "'{}' is not generic, so it takes no type arguments", name.text)
            .help("remove '<...>'")
            .explain("generic-arguments");
        return types.error;
    }
    if (symbol.type == nullptr)
    {
        error(rangeOf(name), "'{}' is not a type", name.text).help("write the name of a type here, such as 'int32' or 'string'");
        return types.error;
    }
    return symbol.type;
}

const Type* Checker::resolvePath(const NamedType& named)
{
    Module* where = module;
    for (size_t i = 0; i + 1 < named.path.size(); ++i)
    {
        const Name& name = named.path[i];
        if (i == 0 && isSuggested(name))
        {
            suggestNames(Suggestions::Place::Type, nullptr);
        }
        Symbol* symbol = nullptr;
        if (i > 0)
        {
            symbol = findIn(*where, name);
        }
        else if (const auto found = symbols().find(name.text); found != symbols().end())
        {
            symbol = &found->second;
            resolveAlias(name.text, *symbol);
            noteSymbol(name, *symbol, module);
        }
        else
        {
            error(rangeOf(name), "there is no module named '{}' here", name.text)
                .help("write 'import {};' at the start of the file",
                    libraryModuleNamed(name.text).empty() ? name.text : libraryModuleNamed(name.text))
                .explain("unknown-module");
        }
        if (symbol == nullptr)
        {
            return types.error;
        }
        if (symbol->import == nullptr && symbol->scope == nullptr)
        {
            if (symbol->type == nullptr || !symbol->type->isError())
            {
                error(rangeOf(name), "'{}' is not a module", name.text)
                    .help("only a module can be followed by '.' and a type")
                    .explain("unknown-module");
            }
            return types.error;
        }
        if (symbol->scope != nullptr)
        {
            where = const_cast<Module*>(symbol->scope);
        }
        else
        {
            const Visit visit(*this, where, nullptr);
            where = follow(*symbol);
        }
        if (where == nullptr)
        {
            return types.error;
        }
        if (isSuggested(named.path[i + 1]))
        {
            noted->suggestions.place = Suggestions::Place::Type;
            if (where->isHeader)
            {
                noted->suggestions.header = where;
            }
            else
            {
                suggestSymbols(*where, true);
            }
        }
    }
    const Name& name = named.path.back();
    if (!name)
    {
        return types.error;
    }
    Symbol* symbol = findIn(*where, name);
    return symbol != nullptr ? typeOf(*symbol, name, where, named.arguments) : types.error;
}

bool Checker::isPromised(const TypeInfo& info, std::string_view name)
{
    auto& type = const_cast<TypeInfo&>(info);
    if (!type.methods.contains(name))
    {
        return false;
    }
    resolveBases(type);
    return std::ranges::any_of(type.interfaces,
        [&](TypeInfo* interface)
        {
            return std::ranges::any_of(requirementsOf(static_cast<InterfaceInfo&>(*interface), type),
                [&](const Function* wanted) { return wanted->name == name; });
        });
}

void Checker::checkAccess(Access access, const TypeInfo& info, const Name& name)
{
    if (info.type->is(TypeKind::Interface) || info.type->is(TypeKind::Parameter) || info.module == nullptr)
    {
        return; // An interface is a promise, so all of it is public.
    }
    if (body.function != nullptr && body.function->isGenerated && body.function->owner == &info)
    {
        return; // The compiler knows every field.
    }
    if (isVisible(access, *info.module) || isPromised(info, name.text))
    {
        return;
    }
    if (access == Access::Protected && currentType != nullptr && derivesFrom(currentType->type, info.type))
    {
        return;
    }
    reportHidden(access, name, std::format("'{}'", info.name));
}

bool Checker::derivesFrom(const Type* type, const Type* base)
{
    if (!type->is(TypeKind::Struct))
    {
        return false;
    }
    if (type->structure->isCpp)
    {
        return type == base ||
            std::ranges::any_of(type->structure->basesInCpp, [&](const StructInfo* one) { return derivesFrom(one->type, base); });
    }
    for (StructInfo* info = type->structure; info != nullptr; info = info->base)
    {
        if (info->type == base)
        {
            return true;
        }
        resolveBases(*info);
    }
    return false;
}

const Type* Checker::resolveVector(const NamedType& named)
{
    if (named.arguments.size() != 2)
    {
        errorWithHint(rangeOf(&named), "a vector needs a type and a length", "write both, as in 'vector<float32, 4>'");
        return types.error;
    }
    const Type* element = resolveValueType(named.arguments[0], "an element is");
    const auto* name = as<NamedType>(named.arguments[1]);
    const std::optional<uint64_t> length = arrayLength(name != nullptr ? asExpression(*name) : named.arguments[1]);
    if (element->isError() || !length)
    {
        return types.error;
    }
    if (!isNumeric(element) && !element->is(TypeKind::Bool))
    {
        errorWithHint(rangeOf(named.arguments[0]), std::format("a vector holds numbers or bools, found {}", quoted(element)),
            element->is(TypeKind::Parameter) ? std::format("write '{} : Number' where the parameter is declared", element->name)
                                             : std::string("use an array"));
        return types.error;
    }
    if (*length == 0 || (*length > 256 && *length < UnknownLength))
    {
        error(rangeOf(named.arguments[1]), "a vector can have 1 to 256 elements").help("use an array or a list for more");
        return types.error;
    }
    return types.vector(element, *length);
}

const Type* Checker::resolveNamed(const NamedType& named)
{
    const Name& name = named.path[0];
    if (!name)
    {
        return types.error;
    }
    if (named.path.size() == 1 && isSuggested(name))
    {
        suggestNames(Suggestions::Place::Type, nullptr);
    }
    if (const Local* field = named.path.size() == 2 ? findFieldInfo(name.text) : nullptr)
    {
        if (named.path[1].text != "Type")
        {
            error(rangeOf(named.path[1]), "a field has no type named '{}'", named.path[1].text)
                .help("write 'Type', which is the type of the field");
            return types.error;
        }
        const auto [type, index] = describedField(field, rangeOf(&named));
        return type != nullptr ? type->structure->fields[index].type : types.error;
    }
    if (named.path.size() > 1)
    {
        return resolvePath(named);
    }
    if (name.text == "vector")
    {
        return resolveVector(named);
    }
    if (name.text == "Type")
    {
        errorWithHint(rangeOf(&named), "'Type' can only be the result of a function that builds a type",
            "a type becomes known with 'type Name = comptime function();'")
            .explain("compile-time");
        return types.error;
    }
    const bool hasArguments = !named.arguments.empty();
    const auto takesNone = [&]
    {
        error(rangeOf(&named), "'{}' is not generic, so it takes no type arguments", name.text)
            .help("remove '<...>'")
            .explain("generic-arguments");
        return types.error;
    };
    if (name.text == "Self")
    {
        if (currentType == nullptr)
        {
            error(rangeOf(&named), "'Self' has a meaning only inside a type").help("write the name of the type");
            return types.error;
        }
        noteBuiltin(name, NameKind::Type, currentType->type);
        return hasArguments ? takesNone() : currentType->type;
    }
    if (const GenericArgument* argument = findArgument(name.text))
    {
        noteArgument(name, *argument);
        if (argument->type == nullptr)
        {
            error(rangeOf(&named), "expected a type, found the value '{}'", name.text);
            return types.error;
        }
        return hasArguments ? takesNone() : argument->type;
    }
    if (const Type* builtin = types.find(name.text))
    {
        if (hasArguments)
        {
            return takesNone();
        }
        if (builtin->is(TypeKind::Float) && builtin->bits == 128 && !program.hasFloat128)
        {
            error(rangeOf(&named), "'float128' is not supported on this system yet").help("use 'float64'");
            return types.error;
        }
        noteBuiltin(name, NameKind::Type, builtin);
        return builtin;
    }
    auto found = symbols().find(name.text);
    if (found == symbols().end())
    {
        if (Symbol* common = coreSymbol(name.text))
        {
            noteSymbol(name, *common, coreModuleOf(name.text));
            return typeOf(*common, name, &set.core, named.arguments);
        }
        std::string hint = suggestType(name.text);
        errorWithHint(rangeOf(&named), std::format("there is no type named '{}'", name.text), hint).explain("unknown-name");
        return types.error;
    }
    Symbol& symbol = found->second;
    resolveAlias(name.text, symbol);
    noteSymbol(name, symbol, module);
    if (symbol.generic != nullptr)
    {
        return instantiate(*symbol.generic, named.arguments, rangeOf(&named));
    }
    if (symbol.type == nullptr)
    {
        error(rangeOf(&named), "'{}' is not a type", name.text).help("write the name of a type here, such as 'int32' or 'string'");
        return types.error;
    }
    if (hasArguments)
    {
        return takesNone();
    }
    return symbol.type;
}

bool Checker::checkArraySize(const Type* type, SourceRange range)
{
    if (type->isError() || isAbstract(type) || layoutOf(type).size < LargestArray)
    {
        return true;
    }
    error(range, "this array is too large").help("use a 'List', whose elements are on the heap");
    return false;
}

Expr* Checker::lengthOf(const Type* array, SourceRange range)
{
    if (array->length < UnknownLength)
    {
        return typedInteger(APSInt(APInt(64, array->length), true), types.usize, range);
    }
    Expr* length = make(ExprKind::Unknown, types.usize, range);
    length->index = array->length - UnknownLength;
    return length;
}

std::optional<uint64_t> Checker::arrayLength(const Node* node)
{
    // Any whole number will do, as for an index.
    Expr* value = checkConstant(node, nullptr, "the length of an array");
    if (!value->type->isError() && !isIntegral(value->type))
    {
        error(value->range, "the length of an array must be a whole number, found {}", quoted(value->type));
        return std::nullopt;
    }
    if (value->kind == ExprKind::Unknown)
    {
        return UnknownLength + value->index;
    }
    if (value->kind != ExprKind::Integer)
    {
        return std::nullopt;
    }
    if (value->integer->isNegative())
    {
        error(value->range, "the length of an array cannot be negative");
        return std::nullopt;
    }
    if (value->integer->getActiveBits() > 47)
    {
        error(value->range, "this array is too large").help("use a 'List', whose elements are on the heap");
        return std::nullopt;
    }
    return value->integer->getZExtValue();
}

} // namespace tempra
