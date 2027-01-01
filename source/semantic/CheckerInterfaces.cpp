#include "semantic/Checker.h"

#include <llvm/Support/xxhash.h>

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

void Checker::resolveBases(TypeInfo& info)
{
    const Loud loud(*this);
    if (info.bases != State::New)
    {
        return;
    }
    info.bases = State::Busy;
    List<Node*> nodes;
    const Visit visit(*this, info.module, &info);
    if (const auto* structure = as<StructDecl>(info.origin))
    {
        nodes = structure->bases;
    }
    else if (const auto* enumeration = as<EnumDecl>(info.origin))
    {
        nodes = enumeration->bases;
    }
    else if (const auto* interface = as<InterfaceDecl>(info.origin))
    {
        nodes = interface->bases;
    }
    const GenericArguments* outer = nullptr;
    if (info.type->is(TypeKind::Parameter))
    {
        nodes = static_cast<ParameterInfo&>(info).declaration->bounds;
        outer = std::exchange(currentArguments, static_cast<ParameterInfo&>(info).scope);
    }
    for (const Node* node : nodes)
    {
        const Type* type = resolveType(node);
        if (type->isError())
        {
            continue;
        }
        if (!type->is(TypeKind::Interface))
        {
            if (type->is(TypeKind::Struct) && type->structure->isClass && info.type->is(TypeKind::Struct))
            {
                setBase(*info.type->structure, *type->structure, node);
            }
            else if (as<EnumDecl>(info.origin) == nullptr) // resolveEnum() reports those.
            {
                error(rangeOf(node), "{} is not an interface", quoted(type))
                    .help("remove it, or write 'interface' where it is declared")
                    .explain("missing-interface");
            }
            continue;
        }
        resolveBases(*type->info);
        noteVouched(info, *type->info, *as<NamedType>(node));
        if (type->info->bases == State::Busy)
        {
            error(rangeOf(node), "the interface '{}' includes itself", type->name).help("remove one of the interfaces behind ':'");
            continue;
        }
        for (TypeInfo* inherited : type->info->interfaces)
        {
            if (!std::ranges::contains(info.interfaces, inherited))
            {
                info.interfaces.push_back(inherited);
            }
        }
        if (!std::ranges::contains(info.interfaces, type->info))
        {
            info.interfaces.push_back(type->info);
        }
    }
    if (info.type->is(TypeKind::Parameter))
    {
        currentArguments = outer;
    }
    info.bases = State::Done;
}

void Checker::noteVouched(TypeInfo& info, TypeInfo& interface, const NamedType& node)
{
    const bool isForType = info.type->is(TypeKind::Struct) || info.type->is(TypeKind::Enum);
    const bool isSafe = isCore(interface, "ThreadSafe") || hasInterface(interface, "ThreadSafe");
    if (node.isVouched && (!isForType || (!isSafe && !isCore(interface, "Sendable") && !hasInterface(interface, "Sendable"))))
    {
        errorWithHint(rangeOf(&node), "'unsafe' has no meaning here", "remove it")
            .note("it belongs only to 'Sendable' and 'ThreadSafe', which the compiler cannot check")
            .explain("thread-safety");
        return;
    }
    info.isVouched |= node.isVouched;
    if (isForType && !node.isVouched && isSafe)
    {
        errorWithHint(rangeOf(&node),
            std::format("the compiler cannot check whether '{}' is safe when several threads change it", info.name),
            std::format("write 'unsafe {}' if you have made sure of that", interface.name))
            .explain("thread-safety");
    }
}

void Checker::setBase(StructInfo& info, StructInfo& base, const Node* node)
{
    if (!info.isClass)
    {
        errorWithHint(rangeOf(node), std::format("'{}' is a struct, and only a class can have a base class", info.name),
            "store the other struct in a field, or write 'class'")
            .explain("base-class");
        return;
    }
    if (info.base != nullptr)
    {
        error(rangeOf(node), "a class can have only one base class")
            .help("use interfaces for the others, or hold an object in a field")
            .explain("base-class");
        return;
    }
    resolveBases(base);
    if (base.bases == State::Busy)
    {
        error(rangeOf(node), "the class '{}' is its own base class", base.name)
            .help("remove it from the list behind ':'")
            .explain("base-class");
        return;
    }
    if (!base.isOpen)
    {
        errorWithHint(rangeOf(node), std::format("'{}' is not open, so it cannot be a base class", base.name),
            std::format("write 'open class {}' where it is declared, if other classes may derive from it", base.name))
            .explain("base-class");
        return;
    }
    info.base = &base;
    for (TypeInfo* inherited : base.interfaces)
    {
        if (!std::ranges::contains(info.interfaces, inherited))
        {
            info.interfaces.push_back(inherited);
        }
    }
}

bool Checker::isCore(const TypeInfo& interface, std::string_view name) const
{
    const auto* declaration = as<InterfaceDecl>(interface.origin);
    return interface.module == &set.core && declaration != nullptr && declaration->name.text == name;
}

bool Checker::isMap(const Type* type) const
{
    const auto* declaration = type->is(TypeKind::Struct) ? as<StructDecl>(type->structure->origin) : nullptr;
    return declaration != nullptr && type->structure->module == &set.core && declaration->name.text == "Map";
}

bool Checker::hasInterface(TypeInfo& info, std::string_view name)
{
    resolveBases(info);
    return std::ranges::any_of(info.interfaces, [&](const TypeInfo* one) { return isCore(*one, name); });
}

bool Checker::isNumeric(const Type* type)
{
    return type->isNumber() || (type->is(TypeKind::Parameter) && hasInterface(*type->info, "Number"));
}

bool Checker::isIntegral(const Type* type)
{
    return type->is(TypeKind::Integer) || (type->is(TypeKind::Parameter) && hasInterface(*type->info, "Integer"));
}

bool Checker::isReal(const Type* type)
{
    return type->is(TypeKind::Float) || (type->is(TypeKind::Parameter) && hasInterface(*type->info, "Real"));
}

bool Checker::implements(const Type* type, const TypeInfo& interface)
{
    if (type->isError())
    {
        return true;
    }
    if (isCore(interface, "Copyable"))
    {
        return isCopyable(type);
    }
    if (isCore(interface, "Equatable"))
    {
        return isComparable(type);
    }
    if (isCore(interface, "Sendable"))
    {
        return isSendable(type);
    }
    if (isCore(interface, "Owned"))
    {
        return isIndependent(type, interface);
    }
    if (isCore(interface, "Hashable") && isHashable(type))
    {
        return true;
    }
    if ((isCore(interface, "Number") && type->isNumber()) || (isCore(interface, "Integer") && type->is(TypeKind::Integer)) ||
        (isCore(interface, "Real") && type->is(TypeKind::Float)))
    {
        return true;
    }
    if ((isCore(interface, "Ordered") && isOrdered(type)) || (isCore(interface, "Formattable") && isWritable(type)))
    {
        return true;
    }
    return declares(type, interface);
}

bool Checker::isIndependent(const Type* type, const TypeInfo& interface)
{
    const auto isGood = [&](const Type* part) { return isIndependent(part, interface); };
    switch (type->kind)
    {
    case TypeKind::Parameter: return declares(type, interface);
    case TypeKind::Array:
    case TypeKind::Optional: return isGood(type->element);
    case TypeKind::Result: return isGood(type->element) && isGood(type->failure);
    case TypeKind::Struct:
        return !holdsBorrow(type) &&
            std::ranges::all_of(type->structure->arguments, [&](const GenericArgument& each) { return each.type == nullptr || isGood(each.type); });
    default: return !holdsBorrow(type);
    }
}

bool Checker::hasMethodsOf(const Type* type, const TypeInfo& interface)
{
    return isCore(interface, "Copyable") || isCore(interface, "Equatable") ? infoOf(type) != nullptr && implements(type, interface)
                                                                           : declares(type, interface);
}

bool Checker::declares(const Type* type, const TypeInfo& interface)
{
    TypeInfo* info = type->is(TypeKind::Struct) ? static_cast<TypeInfo*>(type->structure)
        : type->is(TypeKind::Enum)              ? type->enumeration
                                                : type->info;
    if (info == nullptr || type->is(TypeKind::Interface))
    {
        return false;
    }
    resolveBases(*info);
    return std::ranges::contains(info->interfaces, &interface);
}

bool Checker::isCopyable(const Type* type)
{
    if (const auto known = copyable.find(type); known != copyable.end())
    {
        return known->second;
    }
    std::set<const Type*> visited;
    const bool result = isCopyable(type, visited);
    if (structsDone)
    {
        copyable.emplace(type, result);
    }
    return result;
}

bool Checker::isCopyable(const Type* type, std::set<const Type*>& visited)
{
    switch (type->kind)
    {
    case TypeKind::Parameter: return hasInterface(*type->info, "Copyable");
    case TypeKind::Array:
    case TypeKind::Optional: return isCopyable(type->element, visited);
    case TypeKind::Result: return isCopyable(type->element, visited) && isCopyable(type->failure, visited);
    // There can be only one that changes something at a time.
    case TypeKind::Pointer:
    case TypeKind::Slice:
    case TypeKind::InterfacePointer: return type->isRaw() || (!type->isOwned() && !type->isMutable);
    // A call can change the variables that the function uses.
    case TypeKind::Function: return type->isRaw();
    case TypeKind::Struct:
        if (type->structure->isClass)
        {
            return false;
        }
        if (type->structure->isForeign || !visited.insert(type).second)
        {
            return true;
        }
        resolveStruct(*type->structure);
        return type->structure->destructor == nullptr &&
            std::ranges::all_of(type->structure->fields, [&](const Field& field) { return isCopyable(field.type, visited); });
    case TypeKind::Enum:
        if (!visited.insert(type).second)
        {
            return true;
        }
        resolveEnum(*type->enumeration);
        return std::ranges::all_of(type->enumeration->variants, [&](const Variant& variant)
            { return std::ranges::all_of(variant.payload, [&](const Type* one) { return isCopyable(one, visited); }); });
    default: return true;
    }
}

bool Checker::holdsBorrow(const Type* type)
{
    std::set<const Type*> visited;
    return holdsBorrow(type, visited);
}

bool Checker::holdsBorrow(const Type* type, std::set<const Type*>& visited)
{
    switch (type->kind)
    {
    case TypeKind::Array:
    case TypeKind::Optional: return holdsBorrow(type->element, visited);
    case TypeKind::Result: return holdsBorrow(type->element, visited) || holdsBorrow(type->failure, visited);
    case TypeKind::Pointer:
    case TypeKind::Slice:
    case TypeKind::InterfacePointer:
    case TypeKind::Function:
        return type->ownership == Ownership::Borrowed ||
            (type->isOwned() && !type->is(TypeKind::Function) && holdsBorrow(type->element, visited));
    case TypeKind::Struct:
        if (type->structure->isRef)
        {
            return true;
        }
        return std::ranges::any_of(type->structure->arguments,
            [&](const GenericArgument& argument) { return argument.type != nullptr && holdsBorrow(argument.type, visited); });
    case TypeKind::Enum:
        if (!visited.insert(type).second)
        {
            return false;
        }
        resolveEnum(*type->enumeration);
        return std::ranges::any_of(type->enumeration->variants, [&](const Variant& variant)
            { return std::ranges::any_of(variant.payload, [&](const Type* one) { return holdsBorrow(one, visited); }); });
    default: return false;
    }
}

std::vector<Function*> Checker::requirementsOf(InterfaceInfo& interface, TypeInfo& owner)
{
    std::vector<Function*> result;
    const Visit visit(*this, interface.module, &owner);
    for (const Node* member : interface.declaration->members)
    {
        const auto* declaration = as<FunctionDecl>(member);
        if (declaration == nullptr || !declaration->name)
        {
            continue;
        }
        Function* function = declareFunction(*declaration, &owner, false);
        function->isRequirement = true;
        function->access = Access::Public;
        function->isAbstract = true;
        function->arguments = interface.arguments;
        noteMethod(declaration->name, *function);
        result.push_back(function);
    }
    return result;
}

void Checker::resolveInterface(InterfaceInfo& info)
{
    const Loud loud(*this);
    if (info.state != State::New)
    {
        return;
    }
    info.state = State::Busy;
    resolveBases(info);
    const Visit visit(*this, info.module, &info);
    for (TypeInfo* base : info.interfaces)
    {
        addRequirements(static_cast<InterfaceInfo&>(*base), info, &info.slots);
    }
    addRequirements(info, info, &info.slots);
    for (const Function* function : info.slots)
    {
        if (!function->declaration->generics.empty())
        {
            error(rangeOf(function->declaration->name), "a method of an interface cannot be generic")
                .help("make the interface generic instead");
        }
    }
    info.state = State::Done;
}

void Checker::resolveParameter(ParameterInfo& info)
{
    if (info.state != State::New)
    {
        return;
    }
    info.state = State::Busy;
    resolveBases(info);
    for (TypeInfo* base : info.interfaces)
    {
        addRequirements(static_cast<InterfaceInfo&>(*base), info, nullptr);
    }
    info.state = State::Done;
}

void Checker::addRequirements(InterfaceInfo& interface, TypeInfo& owner, std::vector<Function*>* slots)
{
    for (Function* function : requirementsOf(interface, owner))
    {
        std::vector<Function*>& same = owner.methods[function->name];
        if (!same.empty() && slots != nullptr)
        {
            const Visit visit(*this, interface.module, &interface);
            error(rangeOf(function->declaration->name), "'{}' already has a method named '{}'", owner.name, function->name)
                .help("choose another name")
                .explain("duplicate-name");
        }
        same.push_back(function);
        if (slots != nullptr)
        {
            slots->push_back(function);
        }
    }
}

void Checker::addDefaults(TypeInfo& info)
{
    resolveBases(info);
    std::vector<const TypeInfo*> baseClasses;
    if (info.type->is(TypeKind::Struct))
    {
        for (StructInfo* base = info.type->structure->base; base != nullptr; base = base->base)
        {
            resolveBases(*base);
            baseClasses.push_back(base);
        }
    }
    for (TypeInfo* interface : info.interfaces)
    {
        if (std::ranges::any_of(baseClasses, [&](const TypeInfo* base) { return std::ranges::contains(base->interfaces, interface); }))
        {
            continue; // Inherited, with the defaults.
        }
        const Visit visit(*this, interface->module, &info);
        for (const Node* member : static_cast<InterfaceInfo&>(*interface).declaration->members)
        {
            const auto* declaration = as<FunctionDecl>(member);
            if (declaration == nullptr || !declaration->name || declaration->body == nullptr ||
                info.methods.contains(declaration->name.text) ||
                std::ranges::any_of(baseClasses, [&](const TypeInfo* base) { return base->methods.contains(declaration->name.text); }))
            {
                continue;
            }
            Function* function = declareFunction(*declaration, &info, false);
            function->access = Access::Public;
            function->arguments = interface->arguments;
            function->isGenerated = (isCore(*interface, "Cloneable") && function->name == "clone") ||
                (isCore(*interface, "Formattable") && function->name == "format");
            info.methods[function->name].push_back(function);
            if (interface->module->isLibrary && !info.module->isLibrary)
            {
                // Nothing in the program calls it by name, so what is wrong with it is reported at the type.
                usePlaces[function] = {info.module, placeOfType(info), nullptr};
            }
        }
    }
}

SourceRange Checker::placeOfType(const TypeInfo& info)
{
    const auto* structure = as<StructDecl>(info.origin);
    const auto* enumeration = as<EnumDecl>(info.origin);
    const Name name = structure != nullptr ? structure->name : enumeration != nullptr ? enumeration->name : Name{};
    return name ? info.module->tree.source.tokens[name.token].range : SourceRange{};
}

Function* Checker::findImplementation(const TypeInfo& info, const Function& wanted)
{
    const TypeInfo* where = &info;
    while (where != nullptr)
    {
        if (const auto found = where->methods.find(wanted.name); found != where->methods.end())
        {
            for (Function* method : found->second)
            {
                resolveSignature(*method);
                if (method->type == wanted.type)
                {
                    return method;
                }
            }
            return found->second[0]; // The closest one, for the error.
        }
        where = where->type->is(TypeKind::Struct) ? where->type->structure->base : nullptr;
    }
    return nullptr;
}

void Checker::checkConformance(TypeInfo& info)
{
    const bool isOther = !info.arguments.empty() && !info.isIdentity;
    if (info.conformance != State::New || info.origin == nullptr || isOther)
    {
        return;
    }
    info.conformance = State::Busy;
    resolveBases(info);
    const Visit visit(*this, info.module, &info);
    const Name& name = as<StructDecl>(info.origin) != nullptr ? as<StructDecl>(info.origin)->name : as<EnumDecl>(info.origin)->name;
    for (TypeInfo* interface : info.interfaces)
    {
        for (Function* wanted : requirementsOf(static_cast<InterfaceInfo&>(*interface), info))
        {
            resolveSignature(*wanted);
            Function* const found = findImplementation(info, *wanted);
            if (found == nullptr)
            {
                errorWithHint(rangeOf(name),
                    std::format("'{}' does not implement the method '{}' of '{}'", info.name, wanted->name, interface->name),
                    std::format("add the method '{}'", signatureOf(*wanted)))
                    .explain("missing-method");
                continue;
            }
            Function& method = *found;
            resolveSignature(method);
            if (noted != nullptr)
            {
                noted->related.emplace_back(noted->define(definitionOf(method)), noted->define(definitionOf(*wanted)));
            }
            if (method.module != module)
            {
                continue; // Inherited, and checked there.
            }
            const SourceRange place = rangeOf(method.declaration->name);
            if (method.isTemplate)
            {
                error(place, "'{}' of '{}' is not generic", method.name, interface->name)
                    .help("remove the generic parameters")
                    .explain("missing-method");
            }
            else if (method.infersErrors)
            {
                errorWithHint(
                    place, std::format("'{}' must name its error type, because '{}' does", method.name, interface->name), describe(*wanted))
                    .explain("missing-method");
            }
            else if (method.type != nullptr && wanted->type != nullptr && !method.type->isError() && !wanted->type->isError() &&
                (method.type != wanted->type || method.isUnsafe != wanted->isUnsafe || !keepsPromises(method, *wanted)))
            {
                errorWithHint(place, std::format("'{}' does not match the method that '{}' asks for", method.name, interface->name),
                    describe(*wanted))
                    .explain("missing-method");
            }
        }
    }
    checkSendable(info, name);
    info.conformance = State::Done;
}

bool Checker::keepsPromises(const Function& method, const Function& wanted)
{
    if (method.isStatic != wanted.isStatic || method.kind != wanted.kind)
    {
        return false;
    }
    if (method.self != nullptr && method.self->mode != wanted.self->mode)
    {
        return false;
    }
    for (size_t i = 0; i < std::min(method.parameters.size(), wanted.parameters.size()); ++i)
    {
        const Local& own = *method.parameters[i];
        const Local& other = *wanted.parameters[i];
        if ((own.isSent && !other.isSent && !other.isShared) || (own.isShared && !other.isShared))
        {
            return false;
        }
    }
    return std::ranges::all_of(method.sources,
        [&](const ResultSource& source) {
            return std::ranges::contains(wanted.sources, source) ||
                std::ranges::contains(wanted.sources, ResultSource{source.parameter, true});
        });
}

std::string Checker::describe(const Function& function)
{
    if (function.type == nullptr || function.type->isError())
    {
        return {};
    }
    return std::format("write it as '{}'", signatureOf(function));
}

std::string Checker::signatureOf(const Function& function)
{
    if (function.isTemplate)
    { // Its types are only names yet, so it is shown as it was written.
        const FunctionDecl& declaration = *function.declaration;
        const std::vector<Token>& tokens = function.module->tree.source.tokens;
        const uint32_t end = declaration.body != nullptr ? declaration.body->firstToken : declaration.endToken - 1;
        const Node* const result = declaration.result;
        std::string text(function.file->text(
            {tokens[result != nullptr ? result->firstToken : declaration.name.token].range.begin, tokens[end - 1].range.end}));
        for (size_t line = text.find('\n'); line != std::string::npos; line = text.find('\n'))
        {
            text.replace(line, std::min(text.find_first_not_of(" \r\n", line), text.size()) - line, " ");
        }
        return text;
    }
    std::string text = resultOf(function) + std::string(function.name) + "(";
    for (const std::string& parameter : parametersOf(function))
    {
        text += (text.ends_with('(') ? "" : ", ") + parameter;
    }
    text += ")";
    const PassMode receiver = function.self != nullptr ? function.self->mode : PassMode::Read;
    text += receiver == PassMode::Change ? " var" : receiver == PassMode::Take ? " own" : "";
    if (function.declaration == nullptr)
    { // It comes from C++.
        return text;
    }
    for (const Name& source : function.declaration->sources)
    {
        text += (&source == function.declaration->sources.data() ? " from " : ", ") + std::string(source.text);
    }
    return text;
}

std::string_view Checker::whyStatic(const Function& function)
{
    const FunctionDecl& declaration = *function.declaration;
    if (function.isStatic)
    {
        return "it is static";
    }
    if (declaration.receiver == PassMode::Take)
    {
        return "it takes the value over, whose size is not known here";
    }
    bool usesSelf = mentionsSelf(declaration.result);
    for (const Parameter& parameter : declaration.parameters)
    {
        usesSelf |= mentionsSelf(parameter.type);
    }
    return usesSelf ? "its signature has 'Self', and the type is not known here" : "";
}

bool Checker::mentionsSelf(const Node* node)
{
    if (node == nullptr)
    {
        return false;
    }
    const auto anyOf = [](List<Node*> nodes) { return std::ranges::any_of(nodes, mentionsSelf); };
    switch (node->kind)
    {
    case NodeKind::NamedType: return as<NamedType>(node)->path[0].text == "Self" || anyOf(as<NamedType>(node)->arguments);
    case NodeKind::PointerType: return mentionsSelf(as<PointerType>(node)->target);
    case NodeKind::SliceType: return mentionsSelf(as<SliceType>(node)->element);
    case NodeKind::ArrayType: return mentionsSelf(as<ArrayType>(node)->element);
    case NodeKind::OptionalType: return mentionsSelf(as<OptionalType>(node)->value);
    case NodeKind::ResultType: return mentionsSelf(as<ResultType>(node)->value) || mentionsSelf(as<ResultType>(node)->error);
    case NodeKind::FunctionType:
        return mentionsSelf(as<FunctionType>(node)->result) ||
            std::ranges::any_of(as<FunctionType>(node)->parameters, mentionsSelf, &ParameterType::type);
    default: return false;
    }
}

Function* Checker::findForTable(const Type* type, const Function& slot)
{
    // The slot may speak of 'Self', which is another type here.
    TypeInfo& info = *infoOf(type);
    for (Function* wanted : requirementsOf(static_cast<InterfaceInfo&>(*slot.owner), info))
    {
        if (wanted->declaration == slot.declaration)
        {
            resolveSignature(*wanted);
            return findImplementation(info, *wanted);
        }
    }
    return nullptr;
}

const MethodTable* Checker::tableOf(const Type* type, const Type* interface)
{
    TypeInfo* info = infoOf(type);
    auto& wanted = static_cast<InterfaceInfo&>(*interface->info);
    resolveInterface(wanted);
    MethodTable*& table = methodTables[{info, &wanted}];
    if (table == nullptr)
    {
        table = &program.tables.emplace_back();
        table->type = type;
        table->interface = &wanted;
        table->name = std::format("{}.{} as {}", info->module->name, info->name, wanted.name);
        for (const Function* slot : wanted.slots)
        {
            Function* const found = whyStatic(*slot).empty() ? findForTable(type, *slot) : nullptr;
            table->methods.push_back(found);
            if (found != nullptr)
            {
                markUsed(*found, {});
            }
        }
    }
    return table;
}

Function* Checker::declareFunction(const FunctionDecl& declaration, TypeInfo* owner, bool isExtern)
{
    checkModifiers(declaration.modifiers, {"@stepLimit", "@section", "@name", "@naked", "@optionalResult", "@trapHandler"});
    Function& function = program.functions.emplace_back();
    function.name = declaration.name.text;
    function.declaration = &declaration;
    function.owner = owner;
    function.module = module;
    function.file = module->file.get();
    function.access = declaration.modifiers.access;
    function.kind = declaration.function;
    function.isStatic = declaration.modifiers.method == MethodKind::Static;
    function.isVirtual = declaration.modifiers.method >= MethodKind::Virtual;
    function.isPure = declaration.modifiers.method == MethodKind::Abstract;
    function.isTemplate = !declaration.generics.empty();
    function.isExtension = owner == nullptr && !declaration.parameters.empty() && declaration.parameters[0].thisToken != 0;
    function.isAbstract = owner != nullptr && owner->isAbstract;
    isExtern |= declaration.externToken != 0;
    function.isExtern = isExtern && declaration.body == nullptr;
    function.isExported = isExtern && declaration.body != nullptr;
    if (isExtern)
    {
        function.linkName = function.name;
        return &function;
    }
    // Overloads differ in what stands before the body. Where they are would change more often,
    // and then code that uses them could not be kept for the next time.
    const std::vector<Token>& tokens = module->tree.source.tokens;
    const uint32_t end = declaration.body != nullptr ? declaration.body->firstToken : declaration.endToken;
    const llvm::StringRef header = module->file->text({tokens[declaration.firstToken].range.begin, tokens[end - 1].range.end});
    const std::string around = owner == nullptr ? "" : owner->type == nullptr ? std::string(owner->name) + "." : toString(owner->type) + ".";
    function.linkName = std::format("{}.{}{}#{:x}", module->name, around, function.name,
        llvm::xxh3_64bits(header) & 0xFFFFFF);
    return &function;
}

} // namespace tempra
