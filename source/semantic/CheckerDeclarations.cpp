#include "c/Calls.h"
#include "semantic/Checker.h"

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <utility>

namespace tempra
{

void Checker::declare(const Name& name, Symbol symbol)
{
    symbol.range = rangeOf(name);
    if (symbol.source == nullptr)
    {
        noteSymbol(name, symbol, module);
    }
    if (types.find(name.text) != nullptr || name.text == "Self" || name.text == "vector" || name.text == "Type")
    {
        error(symbol.range, "'{}' is the name of a built-in type", name.text).help("choose another name");
        return;
    }
    if (name.text == "_")
    {
        error(symbol.range, "'_' cannot be declared, because it stands for something that is not needed").help("choose another name");
        return;
    }
    if (isBuiltinFunction(name.text))
    {
        error(symbol.range, "'{}' is the name of a built-in function", name.text).help("choose another name");
        return;
    }
    const auto [found, isNew] = symbols().emplace(name.text, symbol);
    if (!isNew && !found->second.functions.empty() && !symbol.functions.empty())
    {
        // Whether the parameters are different enough is checked when their
        // types are known.
        found->second.functions.push_back(symbol.functions[0]);
    }
    else if (!isNew)
    {
        const uint32_t line = module->file->lineColumn(found->second.range.begin).line;
        pointTo(error(symbol.range, "'{}' is already declared on line {}", name.text, line)
                    .help("choose another name")
                    .explain("duplicate-name"),
            module, found->second.range, "it is declared here first");
    }
}

bool Checker::hasAttribute(const Modifiers& modifiers, std::string_view name)
{
    return std::ranges::any_of(modifiers.attributes, [&](const Attribute& each) { return each.name.text == name; });
}

void Checker::checkModifiers(const Modifiers& modifiers, std::initializer_list<std::string_view> known)
{
    for (const Attribute& attribute : modifiers.attributes)
    {
        if (std::ranges::contains(known, attribute.name.text))
        {
            constexpr std::array simple{"@naked", "@optionalResult", "@trapHandler"};
            if (std::ranges::contains(simple, attribute.name.text) && !attribute.arguments.empty())
            {
                error(rangeOf(attribute.name), "'{}' takes no arguments", attribute.name.text).help("remove the parentheses");
            }
            continue;
        }
        constexpr std::array elsewhere{"@stepLimit", "@align", "@section", "@name", "@naked", "@optionalResult", "@trapHandler"};
        if (std::ranges::contains(elsewhere, attribute.name.text))
        {
            error(rangeOf(attribute.name), "'{}' has no meaning here", attribute.name.text).help("remove it");
            continue;
        }
        error(rangeOf(attribute.name), "there is no attribute '{}'", attribute.name.text)
            .help("the reference lists the attributes. Check the spelling");
    }
}

void Checker::checkLanguage(uint32_t token)
{
    const SourceRange range = module->tree.source.tokens[token].range;
    if (const std::string_view text = module->file->text(range); text != "\"C\"")
    {
        error(range, "'extern' needs \"C\" here, found {}", text)
            .help("write 'extern \"C\"'")
            .note("functions with the rules of C are the only ones that other languages can share");
    }
}

void Checker::declareItem(const Node* item, bool isExtern)
{
    switch (item->kind)
    {
    case NodeKind::ErrorNode: break;
    case NodeKind::FunctionDecl:
    {
        const auto& declaration = *as<FunctionDecl>(item);
        if (declaration.externToken != 0)
        {
            checkLanguage(declaration.externToken);
        }
        Function* function = declareFunction(declaration, nullptr, isExtern);
        if (declaration.name)
        {
            declare(declaration.name, {.functions = {function}, .access = declaration.modifiers.access});
            if (function->isExtension)
            {
                extensions[function->name].push_back(function);
            }
        }
        break;
    }
    case NodeKind::StructDecl:
    {
        const auto& declaration = *as<StructDecl>(item);
        checkModifiers(declaration.modifiers, {"@align"});
        declareType(item, declaration);
        break;
    }
    case NodeKind::EnumDecl:
    {
        const auto& declaration = *as<EnumDecl>(item);
        checkModifiers(declaration.modifiers);
        declareType(item, declaration);
        break;
    }
    case NodeKind::GlobalDecl:
    {
        const auto& declaration = *as<GlobalDecl>(item);
        checkModifiers(declaration.modifiers, {"@section", "@name"});
        Global& global = program.globals.emplace_back();
        global.name = declaration.name.text;
        global.isExtern = isExtern && declaration.value == nullptr;
        global.isExported = isExtern && declaration.value != nullptr;
        global.access = declaration.modifiers.access;
        global.linkName = isExtern ? std::string(global.name) : "";
        global.isMutable = declaration.isMutable;
        global.declaration = &declaration;
        global.module = module;
        if (declaration.name)
        {
            declare(declaration.name, {.global = &global, .access = declaration.modifiers.access});
        }
        break;
    }
    case NodeKind::AliasDecl:
    {
        const auto& declaration = *as<AliasDecl>(item);
        checkModifiers(declaration.modifiers);
        if (!declaration.generics.empty())
        {
            declareTemplate(item, declaration);
            break;
        }
        if (declaration.name)
        {
            declare(declaration.name, {.alias = &declaration, .access = declaration.modifiers.access});
        }
        break;
    }
    case NodeKind::ExternBlock:
        checkLanguage(as<ExternBlock>(item)->language);
        for (const Node* member : as<ExternBlock>(item)->members)
        {
            declareItem(member, true);
        }
        break;
    case NodeKind::ImportDecl:
    {
        const auto& declaration = *as<ImportDecl>(item);
        if (!program.target.hasSystem() && !module->isLibrary && declaration.path.size() == 2 && declaration.path[0].text == "std" &&
            declaration.path[1].text != "atomics" && declaration.path[1].text != "vectors")
        {
            errorWithHint(rangeOf(declaration.path[1]), std::format("'std.{}' needs an operating system", declaration.path[1].text),
                "use 'std.atomics' or 'std.vectors', which work without one");
        }
        for (const Name& each : declaration.names)
        {
            if (each)
            {
                declare(each, {.access = declaration.modifiers.access, .source = &declaration});
            }
        }
        if (!declaration.names.empty())
        {
            break;
        }
        const Name& name = declaration.alias ? declaration.alias : declaration.path.back();
        if (name)
        {
            declare(name, {.import = &declaration, .access = declaration.modifiers.access});
        }
        break;
    }
    case NodeKind::HeaderImportDecl:
    {
        const auto& declaration = *as<HeaderImportDecl>(item);
        if (declaration.isUnsafe)
        {
            const bool isForAll = declaration.modifiers.access == Access::Public || declaration.modifiers.access == Access::Internal;
            vouchers.emplace(isForAll ? nullptr : module, module->imports.at(item));
        }
        if (declaration.alias)
        {
            declare(declaration.alias, {.import = item, .access = declaration.modifiers.access});
        }
        break;
    }
    case NodeKind::InterfaceDecl:
    {
        const auto& declaration = *as<InterfaceDecl>(item);
        checkModifiers(declaration.modifiers);
        declareType(item, declaration);
        break;
    }
    case NodeKind::TestDecl: declareTest(*as<TestDecl>(item)); break;
    default: blocks.emplace_back(module, as<ComptimeDecl>(item)->body); break;
    }
}

void Checker::declareTest(const TestDecl& test)
{
    const auto at = [&](auto* node)
    {
        node->firstToken = test.name;
        node->endToken = test.name + 1;
        return node;
    };
    auto* nothing = at(program.arena.create<NamedType>());
    nothing->path = program.arena.copy(std::vector<Name>{{"void", test.name}});
    auto* result = at(program.arena.create<ResultType>());
    result->value = nothing;
    std::string_view text = module->file->text(module->tree.source.tokens[test.name].range);
    text = text.size() < 2 ? text : text.substr(1, text.size() - 2);
    auto* declaration = program.arena.create<FunctionDecl>();
    declaration->firstToken = test.firstToken;
    declaration->endToken = test.endToken;
    declaration->name = {text, test.name};
    declaration->result = result;
    declaration->body = test.body;
    Function* function = declareFunction(*declaration, nullptr, false);
    function->isTest = true;
    // Those of other packages are the matter of their authors.
    if (module->package == nullptr || module->package->name.empty())
    {
        program.tests.push_back(function);
    }
}

Expr* Checker::checkExpect(const CallExpr& node)
{
    const SourceRange range = rangeOf(&node);
    if (module->testing == nullptr)
    {
        error(range, "'expect' can be used only in tests").help("write it in a block such as 'test \"adds numbers\" {{ ... }}'");
        return errorExpr(range);
    }
    if (node.arguments.size() != 1)
    {
        errorWithHint(range, "'expect' takes one condition", "write it as in 'expect(count == 3)'");
        return errorExpr(range);
    }
    Expr* condition = checkCondition(node.arguments[0]);
    if (condition->kind == ExprKind::Error)
    {
        return condition;
    }
    Expr* left = nullptr;
    Expr* right = nullptr;
    if (condition->kind == ExprKind::Binary && isWritable(condition->a->type) && isWritable(condition->b->type))
    {
        const auto keep = [&](Expr*& side)
        {
            side = temporary(side);
            Expr* again = make(ExprKind::Local, side->type, side->range);
            again->local = side->local;
            return again;
        };
        left = keep(condition->a);
        right = keep(condition->b);
    }
    const SourceRange code = rangeOf(node.arguments[0]);
    const auto [line, column] = module->file->lineColumn(range.begin);
    const auto text = [&](std::string value) { return textExpr(std::move(value), types.text, range); };
    Function* function = symbolsOf[module->testing].at("checkExpectation").functions[0];
    resolveSignature(*function);
    Expr* call = make(ExprKind::Call, types.voidType, range, functionValue(*function, range, true));
    call->items = program.arena.copy(std::vector<Expr*>{condition, text(std::format("{}:{}:{}", module->file->path(), line, column)),
        text(std::string(module->file->text(code))), booleanExpr(left != nullptr, range), formatOf(left, range), formatOf(right, range)});
    return call;
}

Expr* Checker::formatOf(Expr* value, SourceRange range)
{
    Expr* part = value != nullptr ? formatPart(value, optionsExpr({})) : partExpr("Text", {textExpr("", types.text, range)}, range);
    const Type* partType = coreType("FormatPart");
    Expr* array = make(ExprKind::Array, types.array(partType, 1), range);
    array->items = program.arena.copy(std::vector<Expr*>{part});
    Expr* format = structExpr(coreType("Format"), {make(ExprKind::ArraySlice, types.slice(partType, false), range, temporary(array))});
    format->range = range;
    return format;
}

void Checker::declareMethod(const FunctionDecl& declaration, TypeInfo& info)
{
    Function* function = declareFunction(declaration, &info, false);
    if (!declaration.name)
    {
        return;
    }
    noteMethod(declaration.name, *function);
    switch (declaration.function)
    {
    case FunctionKind::Constructor:
        info.constructors.push_back(function);
        if (info.type->is(TypeKind::Enum))
        {
            errorWithHint(rangeOf(declaration.name), "an enum has no constructor",
                "name one of its values, or write a static method that returns one")
                .explain("constructor");
        }
        break;
    case FunctionKind::Destructor:
        if (info.destructor != nullptr)
        {
            error(rangeOf(declaration.name), "'{}' already has a destructor", info.name)
                .help("put the code of both into one")
                .explain("destructor");
        }
        else if (info.type->is(TypeKind::Enum))
        {
            error(rangeOf(declaration.name), "an enum cannot have a destructor")
                .help("give one to the types of its data")
                .explain("destructor");
        }
        info.destructor = function;
        break;
    case FunctionKind::Plain:
    case FunctionKind::Computed:
    case FunctionKind::Operator:
        std::vector<Function*>& same = info.methods[declaration.name.text];
        if (!same.empty() && (declaration.function == FunctionKind::Computed || same[0]->kind == FunctionKind::Computed))
        {
            error(rangeOf(declaration.name), "'{}' already has a member named '{}'", info.name, declaration.name.text)
                .help("choose another name")
                .explain("duplicate-name");
        }
        same.push_back(function);
        break;
    }
}

TypeInfo* Checker::infoOf(const Type* type)
{
    if (type->is(TypeKind::Struct))
    {
        resolveStruct(*type->structure);
        return type->structure;
    }
    if (type->is(TypeKind::Enum))
    {
        resolveEnum(*type->enumeration);
        return type->enumeration;
    }
    if (type->is(TypeKind::Parameter))
    {
        resolveParameter(static_cast<ParameterInfo&>(*type->info));
        return type->info;
    }
    if (type->is(TypeKind::Interface))
    {
        resolveInterface(static_cast<InterfaceInfo&>(*type->info));
        return type->info;
    }
    return nullptr;
}

void Checker::resolveEnum(EnumInfo& info)
{
    const Loud loud(*this);
    if (info.state != State::New)
    {
        return;
    }
    info.state = State::Busy;
    const Visit visit(*this, info.module, &info);
    const EnumDecl& declaration = *info.declaration;
    const Type* named = nullptr;
    for (const Node* base : declaration.bases)
    {
        const Type* type = resolveType(base);
        if (type->isError())
        {
            named = types.int32; // Already reported.
        }
        else if (type->is(TypeKind::Interface))
        {
            continue;
        }
        else if (!type->is(TypeKind::Integer) || named != nullptr)
        {
            error(rangeOf(base), "an enum can be followed by one integer type and by interfaces").help("remove this type");
        }
        else
        {
            named = type;
        }
    }
    std::vector<Variant> variants;
    std::vector<APSInt> values;
    for (const Node* member : declaration.members)
    {
        if (const auto* method = as<FunctionDecl>(member))
        {
            declareMethod(*method, info);
        }
        else if (const auto* variant = as<VariantDecl>(member); variant != nullptr && variant->name)
        {
            declareVariant(*variant, info, named, variants, values);
        }
    }
    addDefaults(info);
    for (const Variant& variant : variants)
    {
        if (const auto method = info.methods.find(variant.name); method != info.methods.end())
        {
            error(rangeOf(method->second[0]->declaration->name), "'{}' already has a value with this name", info.name)
                .help("rename the method")
                .explain("duplicate-name");
        }
    }
    if (variants.empty())
    {
        error(rangeOf(declaration.name), "'{}' needs at least one value", info.name).help("add one, as in 'enum Color {{ Red }}'");
    }
    if (info.hasPayload && named != nullptr)
    {
        error(rangeOf(declaration.bases[0]), "an enum whose values have data cannot have an integer type")
            .help("remove the type, or the data of the values");
        named = nullptr;
    }
    finishEnum(info, variants, values, named);
}

void Checker::declareVariant(
    const VariantDecl& declaration, EnumInfo& info, const Type* named, std::vector<Variant>& variants, std::vector<APSInt>& values)
{
    Variant variant;
    variant.name = declaration.name.text;
    variant.declaration = &declaration;
    variant.origin = info.type;
    variant.originIndex = static_cast<uint32_t>(variants.size());
    noteVariant(declaration.name, variant);
    if (std::ranges::contains(variants, variant.name, &Variant::name))
    {
        error(rangeOf(declaration.name), "'{}' already has a value named '{}'", info.name, variant.name)
            .help("choose another name")
            .explain("duplicate-name");
        return;
    }
    std::vector<const Type*> payload;
    for (const Parameter& parameter : declaration.payload)
    {
        if (parameter.isVariadic || parameter.defaultValue != nullptr || parameter.mode != PassMode::Read)
        {
            error(rangeOf(declaration.name), "the data of '{}' can only have types and names", variant.name)
                .help("remove the default value, 'var' or attribute");
            continue;
        }
        const Type* type = resolveValueType(parameter.type, "data is");
        payload.push_back(isFinite(type, parameter.type) ? type : types.error);
    }
    info.hasPayload |= !declaration.payload.empty();
    variant.payload = program.arena.copy(payload);
    for (size_t i = 0; i < payload.size(); ++i)
    {
        noteData(rangeOf(declaration.payload[i].name), variant, i);
    }
    APSInt value = values.empty() ? APSInt(APInt(LiteralBits, 0), false) : values.back();
    if (!values.empty())
    {
        ++value;
    }
    if (declaration.value != nullptr)
    {
        Expr* given = checkConstant(declaration.value, named != nullptr ? named : types.int64, "the number of an enum value");
        if (given->kind == ExprKind::Integer)
        {
            value = widened(*given->integer);
        }
        if (!declaration.payload.empty())
        {
            error(given->range, "a value with data cannot have a number").help("remove '= ...'");
        }
    }
    if (named != nullptr && !fits(value, named))
    {
        error(rangeOf(declaration.name), "the number of '{}' does not fit in {}", variant.name, quoted(named))
            .help("choose a wider type after the name of the enum")
            .explain("number-range");
    }
    if (std::ranges::contains(values, value))
    {
        error(rangeOf(declaration.name), "another value of '{}' already has this number", info.name).help("choose another number");
    }
    variants.push_back(variant);
    values.push_back(value);
}

void Checker::finishEnum(EnumInfo& info, std::vector<Variant>& variants, std::vector<APSInt>& values, const Type* named)
{
    if (info.hasPayload || values.size() != variants.size())
    {
        values.clear();
        for (size_t i = 0; i < variants.size(); ++i)
        {
            values.emplace_back(APInt(LiteralBits, i), false);
        }
    }
    info.tag = named;
    if (named == nullptr)
    {
        for (const std::string_view name : {"uint8", "int8", "uint16", "int16", "uint32", "int32", "uint64", "int64"})
        {
            const Type* type = types.find(name);
            if (std::ranges::all_of(values, [&](const APSInt& value) { return fits(value, type); }))
            {
                info.tag = type;
                break;
            }
        }
    }
    if (info.tag == nullptr)
    {
        error(rangeOf(info.declaration->name), "no integer type can hold all numbers of '{}'", info.name).help("use smaller numbers");
        info.tag = types.int64;
    }
    for (size_t i = 0; i < variants.size(); ++i)
    {
        variants[i].value = &program.integers.emplace_back(APSInt(values[i].trunc(info.tag->bits), !info.tag->isSigned));
    }
    info.variants = program.arena.copy(variants);
    info.state = State::Done;
}

const Type* Checker::errorSet(std::vector<const Type*> members)
{
    if (members.size() == 1)
    {
        return members[0];
    }
    // In the order of declaration, so the same errors always give one type.
    std::ranges::sort(members, {}, [&](const Type* type)
        { return std::tuple(std::string_view(type->enumeration->module->name), type->enumeration->declaration->firstToken, type->name); });
    const Type*& type = errorSets[members];
    if (type != nullptr)
    {
        return type;
    }
    EnumInfo& info = program.enums.emplace_back();
    std::string name;
    std::vector<Variant> variants;
    for (const Type* member : members)
    {
        name += (name.empty() ? "(" : " or ") + std::string(member->name);
        for (const Variant& variant : member->enumeration->variants)
        {
            variants.push_back(variant);
        }
        info.hasPayload |= member->enumeration->hasPayload;
    }
    info.name = program.texts.emplace_back(name.empty() ? "(no errors)" : name + ")");
    info.members = program.arena.copy(members);
    std::vector<APSInt> values;
    finishEnum(info, variants, values, nullptr);
    info.type = types.enumeration(info.name, &info);
    return type = info.type;
}

std::vector<const Type*> Checker::membersOf(const Type* failure)
{
    const EnumInfo& info = *failure->enumeration;
    return info.declaration != nullptr ? std::vector<const Type*>{failure}
                                       : std::vector<const Type*>(info.members.begin(), info.members.end());
}

void Checker::resolveStruct(StructInfo& info)
{
    const Loud loud(*this);
    if (info.state != State::New)
    {
        return;
    }
    if (info.isCpp)
    {
        headers.complete(info);
        return;
    }
    info.state = State::Busy;
    const Visit visit(*this, info.module, &info);
    resolveBases(info);
    std::vector<Field> fields;
    if (info.base != nullptr)
    {
        resolveStruct(*info.base);
        fields.assign(info.base->fields.begin(), info.base->fields.end());
        info.inheritedFields = fields.size();
        info.slots = info.base->slots;
    }
    for (const Node* member : info.declaration->members)
    {
        if (const auto* method = as<FunctionDecl>(member))
        {
            declareMethod(*method, info);
            continue;
        }
        const auto* declaration = as<FieldDecl>(member);
        if (declaration == nullptr || !declaration->name)
        {
            continue;
        }
        checkModifiers(declaration->modifiers, {});
        Field field{declaration->name.text, resolveValueType(declaration->type, "a field is"), nullptr, declaration->modifiers.access};
        if (std::ranges::contains(fields, field.name, &Field::name))
        {
            error(rangeOf(declaration->name), "'{}' already has a field named '{}'", info.name, field.name)
                .help("choose another name")
                .explain("duplicate-name");
            continue;
        }
        if (!isFinite(field.type, declaration->type))
        {
            field.type = types.error;
        }
        checkField(info, *declaration, field);
        fields.push_back(field);
        noteField(declaration->name, field, info);
    }
    if (info.isUnion && info.declaration->members.empty())
    {
        error(rangeOf(info.declaration->name), "a union needs at least one field").help("add a field").explain("union");
    }
    info.alignment = wantedAlignment(info.declaration->modifiers);
    if (info.module->isLibrary && info.module->name == "std.atomics" && info.name == "Atomic")
    {
        // Processors need this, also where the same value may be elsewhere outside of an atomic one.
        info.alignment = std::min<uint64_t>(std::bit_ceil(layouts.of(info.arguments[0].type).size), 8);
    }
    addDefaults(info);
    for (const Field& field : fields)
    {
        if (const auto method = info.methods.find(field.name); method != info.methods.end())
        {
            error(rangeOf(method->second[0]->declaration->name), "'{}' already has a field with this name", info.name)
                .help("rename the method")
                .explain("duplicate-name");
        }
    }
    info.fields = program.arena.copy(fields);
    info.state = State::Done;
}

void Checker::checkField(const StructInfo& info, const FieldDecl& declaration, Field& field)
{
    field.isShared = info.isUnion;
    if (info.isUnion && !isCopyable(field.type) && !info.module->isLibrary)
    {
        // Nobody could tell whether there is something to release.
        errorWithHint(rangeOf(declaration.name),
            std::format("a union cannot hold {}, because it may need a destructor", quoted(field.type)),
            "use an enum with data, which knows what it holds")
            .explain("union");
    }
    if (info.isUnion && declaration.defaultValue != nullptr)
    {
        error(rangeOf(declaration.defaultValue), "a field of a union cannot have a default")
            .help("remove '= ...'")
            .note("only one field of a union has a value at a time")
            .explain("union");
    }
    if (info.isPacked && !isCopyable(field.type) && !isAbstract(field.type))
    {
        error(rangeOf(declaration.name), "a packed struct cannot hold {}", quoted(field.type))
            .help("move it into a struct that is not 'packed'")
            .note("it needs an address, and the fields of a packed struct may not have one");
    }
    if (!info.isRef && holdsBorrow(field.type))
    {
        const std::string owner = field.type == types.text ? "use 'string', which owns its text"
            : field.type->is(TypeKind::Slice)   ? std::format("use 'List<{}>', which owns its elements", toString(field.type->element))
            : field.type->is(TypeKind::Pointer) ? std::format("use 'own *{}', which owns what it leads to", toString(field.type->element))
                                                : "use a type that owns its value, such as 'string', 'List<int32>' or 'own *Node'";
        errorWithHint(rangeOf(declaration.name), std::format("'{}' would keep a pointer to something that it does not own", info.name),
            owner + (info.isClass || isOfLibrary(*module) ? "" : std::format(", or write 'ref struct {}'", info.declaration->name.text)))
            .note("what the pointer leads to could end before the {} does", info.isClass ? "object" : "struct")
            .explain("borrowed-field");
    }
}

void Checker::checkSlots(StructInfo& info)
{
    if (!info.isClass || info.slotsDone)
    {
        return;
    }
    info.slotsDone = true;
    if (info.base != nullptr)
    {
        checkSlots(*info.base);
        info.slots = info.base->slots;
    }
    const Visit visit(*this, info.module, &info);
    for (const auto& [name, methods] : info.methods)
    {
        for (Function* method : methods)
        {
            if (method->declaration->modifiers.method != MethodKind::Static)
            {
                giveSlot(info, *method);
            }
        }
    }
    if (!info.isUnfinished)
    {
        for (const Function* slot : info.slots)
        {
            if (slot->isPure)
            {
                errorWithHint(rangeOf(info.declaration->name),
                    std::format("'{}' does not implement the abstract method '{}' of '{}'", info.name, slot->name, slot->owner->name),
                    std::format("write 'override {}' in this class, or make it an 'abstract class'", signatureOf(*slot)))
                    .explain("abstract-class");
            }
        }
    }
}

void Checker::giveSlot(StructInfo& info, Function& method)
{
    const SourceRange place = rangeOf(method.declaration->name);
    const bool overrides = method.declaration->modifiers.method == MethodKind::Override;
    resolveSignature(method);
    Function** same = nullptr;
    for (Function*& slot : info.slots)
    {
        if (slot->name == method.name && slot->type == method.type)
        {
            same = &slot;
        }
    }
    if (same == nullptr)
    {
        const Function* const other = info.base != nullptr ? findImplementation(*info.base, method) : nullptr;
        const auto isBroken = [&](const Node* base) { return module->diagnostics.hasErrorAt(rangeOf(base)); };
        if (overrides && info.base == nullptr && info.declaration != nullptr && std::ranges::any_of(info.declaration->bases, isBroken))
        {
            return; // The error about the base class says enough.
        }
        if (overrides)
        {
            errorWithHint(place, std::format("'{}' has nothing to override", method.name),
                info.base == nullptr ? std::format("remove 'override', because '{}' has no base class{}", info.name,
                                           info.interfaces.empty() ? "" : ". Methods of an interface are written without it")
                    : other == nullptr
                    ? std::format("remove 'override', or check the name. '{}' has no method '{}'", info.base->name, method.name)
                    : other->isVirtual ? describe(*other)
                                       : std::format("write 'virtual' before '{}' of '{}'", method.name, other->owner->name))
                .explain("override");
        }
        else if (other != nullptr && other->type == method.type)
        {
            errorWithHint(place, std::format("'{}' of '{}' already has these parameters", method.name, other->owner->name),
                "write 'virtual' before that one and 'override' before this one, or choose another name")
                .explain("override");
        }
        if (method.isVirtual && !overrides)
        {
            method.slot = info.slots.size();
            info.slots.push_back(&method);
        }
        return;
    }
    if (!overrides)
    {
        errorWithHint(place, std::format("'{}' of '{}' is virtual and has the same parameters", method.name, (*same)->owner->name),
            "write 'override' before it")
            .explain("override");
    }
    else if (!keepsPromises(method, **same) || method.isUnsafe != (*same)->isUnsafe)
    {
        errorWithHint(place, std::format("'{}' does not match the method that it overrides", method.name), describe(**same))
            .explain("override");
    }
    method.slot = (*same)->slot;
    *same = &method;
}

uint64_t Checker::wantedAlignment(const Modifiers& modifiers)
{
    for (const Attribute& attribute : modifiers.attributes)
    {
        if (attribute.name.text != "@align")
        {
            continue;
        }
        if (attribute.arguments.size() != 1)
        {
            error(rangeOf(attribute.name), "'@align' needs the number of bytes").help("write it as in '@align(16)'");
            continue;
        }
        const Expr* value = checkConstant(attribute.arguments[0], types.usize, "an alignment");
        const uint64_t bytes = value->kind == ExprKind::Integer ? value->integer->getZExtValue() : 1;
        if (!std::has_single_bit(bytes) || bytes > 4096)
        {
            error(rangeOf(attribute.arguments[0]), "an alignment must be a power of two up to 4096").help("write 1, 2, 4, 8, 16 and so on");
            continue;
        }
        return bytes;
    }
    return 1;
}

const Type* Checker::calledByWindows(const Type* type)
{
    if (type->is(TypeKind::Optional))
    {
        return types.optional(calledByWindows(type->element));
    }
    return type->is(TypeKind::Function) && type->isRaw() ? types.function(type->element, {type->parameters.begin(), type->parameters.end()},
                                                               {type->modes.begin(), type->modes.end()}, type->ownership, true)
                                                         : type;
}

bool Checker::isFinite(const Type* type, const Node* node)
{
    while (type->is(TypeKind::Array) || type->is(TypeKind::Optional) || type->is(TypeKind::Result))
    {
        if (type->is(TypeKind::Result) && !isFinite(type->failure, node))
        {
            return false;
        }
        type = type->element;
    }
    const TypeInfo* info = type->is(TypeKind::Struct) ? static_cast<const TypeInfo*>(type->structure) : type->enumeration;
    if (info == nullptr)
    {
        return true;
    }
    if (info->state == State::Busy)
    {
        errorWithHint(rangeOf(node), std::format("'{}' would contain itself", type->name),
            std::format("hold a pointer instead, as in '?own *{}'", type->name))
            .note("a value that contains itself would be infinitely large")
            .explain("recursive-type");
        return false;
    }
    infoOf(type);
    return true;
}

void Checker::checkFieldDefaults(StructInfo& info)
{
    const Loud loud(*this);
    if (info.defaults != State::New || info.declaration == nullptr)
    {
        return;
    }
    info.defaults = State::Busy;
    const Visit visit(*this, info.module, &info);
    for (const Node* member : info.declaration->members)
    {
        const auto* field = as<FieldDecl>(member);
        if (field == nullptr || field->defaultValue == nullptr)
        {
            continue;
        }
        for (Field& target : info.fields)
        {
            if (target.name == field->name.text)
            {
                target.defaultValue = checkConstant(field->defaultValue, target.type, "the default of a field");
            }
        }
    }
    info.defaults = State::Done;
}

void Checker::resolveSignature(Function& function)
{
    const Loud loud(*this);
    if (function.signature != State::New || function.isTemplate)
    {
        return;
    }
    function.signature = State::Busy;
    const FunctionDecl& declaration = *function.declaration;
    const Visit visit(*this, function.module, typeAround(function), &function.arguments);
    enterLambdaContext(function);
    function.isUnsafe = declaration.isUnsafe;
    function.isNaked = hasAttribute(declaration.modifiers, "@naked");
    function.isResultOptional = hasAttribute(declaration.modifiers, "@optionalResult");
    applyPlaces(declaration.modifiers, function);
    for (const Attribute& attribute : declaration.modifiers.attributes)
    {
        if (attribute.name.text != "@stepLimit")
        {
            continue;
        }
        if (attribute.arguments.size() != 1)
        {
            error(rangeOf(attribute.name), "'@stepLimit' needs the number of steps").help("write it as in '@stepLimit(1000000000)'");
            continue;
        }
        const Expr* limit = checkConstant(attribute.arguments[0], types.usize, "a step limit");
        function.stepLimit = limit->kind == ExprKind::Integer ? limit->integer->getZExtValue() : 0;
    }
    resolveResult(function);
    declareThis(function);
    std::vector<const Type*> parameterTypes;
    std::vector<PassMode> modes;
    for (const Parameter& parameter : declaration.parameters)
    {
        if (parameter.isVariadic)
        {
            function.isVariadic = true;
            if (!function.isExtern)
            {
                error(rangeOf(declaration.name), "only an 'extern \"C\"' function can take '...'")
                    .help("take a slice such as '[]int32', or write overloads");
            }
            continue;
        }
        declareParameter(function, parameter);
        parameterTypes.push_back(function.parameters.back()->type);
        modes.push_back(function.parameters.back()->mode);
    }
    findSources(function);
    function.signature = State::Done;
    if (!function.infersErrors)
    {
        const bool isOfWindows = function.isExtern && !function.isVariadic && program.windowsNames.contains(function.linkName);
        if (isOfWindows)
        {
            // What it calls is called in the same way.
            for (size_t i = 0; i < parameterTypes.size(); ++i)
            {
                function.parameters[i]->type = parameterTypes[i] = calledByWindows(parameterTypes[i]);
            }
        }
        function.type = types.function(function.result, parameterTypes, modes, Ownership::Borrowed, isOfWindows);
    }
    if (function.isExtern || function.isExported)
    {
        if (!function.arguments.empty() || function.isAbstract)
        {
            error(rangeOf(declaration.name), "a function for C cannot be generic").help("remove 'extern \"C\"', or the generic parameters");
        }
        else if (function.linkName == "main")
        {
            error(rangeOf(declaration.name), "the name 'main' is used by the start of the program").help("choose another name");
        }
        else if (function.isExported && !exported.emplace(function.linkName, &function).second)
        {
            error(rangeOf(declaration.name), "another module already has an extern function named '{}'", function.name)
                .help("choose another name, or use the one that exists")
                .explain("duplicate-name");
        }
    }
    if (hasAttribute(declaration.modifiers, "@trapHandler"))
    {
        checkTrapHandler(function);
    }
    if (function.isExtern || function.isExported)
    {
        checkExternSignature(function);
    }
    else if (function.isPure)
    {
        if (declaration.body != nullptr)
        {
            errorWithHint(rangeOf(declaration.name), "an abstract method cannot have a body",
                "remove the body, or write 'virtual' instead of 'abstract'")
                .explain("abstract-class");
        }
        if (function.owner == nullptr || !function.owner->type->is(TypeKind::Struct) || !function.owner->type->structure->isUnfinished)
        {
            error(rangeOf(declaration.name), "only an 'abstract class' can have abstract methods")
                .help("write 'abstract class', or give the method a body")
                .explain("abstract-class");
        }
    }
    else if (declaration.body == nullptr && !function.isRequirement)
    {
        errorWithHint(rangeOf(declaration.name), std::format("'{}' has no body", function.name),
            "add one in braces, or write 'extern \"C\"' before it if it is defined in C")
            .explain("missing-body");
    }
}

void Checker::resolveResult(Function& function)
{
    const FunctionDecl& declaration = *function.declaration;
    const auto infer = [&]
    {
        if (declaration.body == nullptr)
        {
            error(rangeOf(declaration.name), "the error type must be written here")
                .help("name it, as in 'SystemError!void'")
                .note("there is no body in which the compiler could find the errors");
            function.result = types.error;
            return;
        }
        function.infersErrors = true;
    };
    if (declaration.function == FunctionKind::Constructor || declaration.function == FunctionKind::Destructor)
    {
        function.result = function.success = types.voidType;
        function.isFallible = declaration.isFallible;
        if (declaration.isFallible && declaration.result != nullptr)
        {
            function.result = types.result(function.success, resolveErrorType(declaration.result));
        }
        else if (declaration.isFallible)
        {
            infer();
        }
        return;
    }
    if (declaration.result == nullptr)
    {
        return; // A short function, whose result comes from its body.
    }
    if (const auto* result = as<ResultType>(declaration.result))
    {
        function.isFallible = true;
        function.success = resolveType(result->value);
        if (result->error != nullptr)
        {
            function.result = types.result(function.success, resolveErrorType(result->error));
        }
        else
        {
            infer();
        }
        return;
    }
    const auto* named = as<NamedType>(declaration.result);
    if (named != nullptr && named->path.size() == 1 && named->path[0].text == "Type" && declaration.body != nullptr && !function.isExtern)
    {
        function.result = function.success = types.typeType;
        return;
    }
    function.result = function.success = resolveType(declaration.result);
}

void Checker::declareThis(Function& function)
{
    const FunctionDecl& declaration = *function.declaration;
    if (function.owner == nullptr || function.isStatic)
    {
        if (declaration.receiver != PassMode::Read)
        {
            error(rangeOf(declaration.name), "'{}' has no 'this' that it could {}", function.name,
                declaration.receiver == PassMode::Change ? "change" : "take over")
                .help("remove the word after the parameters");
        }
        return;
    }
    const bool isMaking = function.kind == FunctionKind::Constructor || function.kind == FunctionKind::Destructor;
    Local* self = program.arena.create<Local>();
    self->name = "this";
    self->type = function.owner->type;
    self->range = rangeOf(declaration.name);
    self->mode = isMaking ? PassMode::Change : declaration.receiver;
    self->isMutable = self->mode != PassMode::Read;
    self->isParameter = true;
    self->isThis = true;
    function.self = self;
}

void Checker::declareParameter(Function& function, const Parameter& parameter)
{
    Local* local = program.arena.create<Local>();
    local->name = parameter.name.text;
    local->range = rangeOf(parameter.name);
    local->isParameter = true;
    local->mode = modeOf(parameter.mode, parameter.type);
    local->isMutable = local->mode == PassMode::Change;
    if (parameter.thisToken != 0 && (!function.isExtension || !function.parameters.empty()))
    {
        errorWithHint(module->tree.source.tokens[parameter.thisToken].range,
            "'this' is allowed only on the first parameter of a function outside of types", "remove 'this'")
            .note("there, it lets the function be called on a value, as if it were a method");
    }
    for (const Name& attribute : parameter.attributes)
    {
        if (attribute.text == "@sendable" || attribute.text == "@shared")
        {
            (attribute.text == "@shared" ? local->isShared : local->isSent) = true;
            continue;
        }
        error(rangeOf(attribute), "'{}' has no meaning for a parameter", attribute.text).help("remove it");
    }
    Expr* defaultValue = nullptr;
    local->type = resolveValueType(parameter.type, "a parameter is");
    if (parameter.defaultValue != nullptr)
    {
        defaultValue = checkConstant(parameter.defaultValue, local->type, "the default of a parameter");
        if (local->mode == PassMode::Change)
        {
            error(rangeOf(parameter.name), "a parameter with 'var' cannot have a default")
                .help("remove '= ...'")
                .note("the caller has to pass a variable that can be changed")
                .explain("mutable-argument");
        }
    }
    else if (!function.defaults.empty() && function.defaults.back() != nullptr)
    {
        error(rangeOf(parameter.name), "this parameter needs a default, because the one before it has one")
            .help("add '= ...', or move it in front of those with defaults");
    }
    for (const Local* other : function.parameters)
    {
        if (!other->name.empty() && other->name == local->name && local->name != "_")
        {
            error(rangeOf(parameter.name), "there are two parameters named '{}'", local->name)
                .help("rename one of them")
                .explain("duplicate-name");
        }
    }
    if (findArgument(local->name) != nullptr)
    {
        error(rangeOf(parameter.name), "'{}' is already the name of a generic parameter", local->name)
            .help("choose another name")
            .explain("duplicate-name");
    }
    function.parameters.push_back(local);
    if (noted != nullptr)
    {
        noteUse(local->range,
            {.kind = NameKind::Parameter, .name = std::string(local->name), .module = module, .range = local->range, .type = local->type});
    }
    function.defaults.push_back(defaultValue);
}

bool Checker::writesReference(const Node* node)
{
    if (const auto* pointer = as<PointerType>(node))
    {
        return pointer->ownership == Ownership::Borrowed || writesReference(pointer->target);
    }
    if (const auto* slice = as<SliceType>(node))
    {
        return slice->ownership == Ownership::Borrowed || writesReference(slice->element);
    }
    if (const auto* array = as<ArrayType>(node))
    {
        return writesReference(array->element);
    }
    if (const auto* optional = as<OptionalType>(node))
    {
        return writesReference(optional->value);
    }
    if (const auto* result = as<ResultType>(node))
    {
        return writesReference(result->value) || writesReference(result->error);
    }
    if (const auto* function = as<FunctionType>(node))
    {
        return function->ownership == Ownership::Borrowed;
    }
    const auto* named = as<NamedType>(node);
    if (named == nullptr || (named->path.size() == 1 && findArgument(named->path[0].text) != nullptr))
    {
        return false; // What stands for a parameter of generic code comes from elsewhere.
    }
    if (std::ranges::any_of(named->arguments, [&](const Node* argument) { return writesReference(argument); }))
    {
        return true;
    }
    const Quiet quiet(*this);
    const Type* type = resolveType(node);
    return type->is(TypeKind::Struct) ? type->structure->isRef : holdsBorrow(type);
}

void Checker::findSources(Function& function)
{
    const FunctionDecl& declaration = *function.declaration;
    const Type* success = function.success;
    if (!declaration.sources.empty())
    {
        for (const Name& name : declaration.sources)
        {
            const auto found = std::ranges::find(function.parameters, name.text, &Local::name);
            const bool isThis = name.text == "this" && function.self != nullptr;
            if (!isThis && found == function.parameters.end())
            {
                error(rangeOf(name), "'{}' has no parameter named '{}'", function.name, name.text)
                    .help("name one of its parameters after 'from'")
                    .explain("missing-from");
                continue;
            }
            function.sources.push_back({isThis ? -1 : static_cast<int>(found - function.parameters.begin()), true});
        }
        // Generic code says it for the types that do point somewhere.
        const bool isOfGeneric = !function.arguments.empty() || (function.owner != nullptr && !function.owner->arguments.empty());
        if (success != nullptr && !success->isError() && !holdsBorrow(success) && !isAbstract(success) && !isOfGeneric)
        {
            error(rangeOf(declaration.sources[0]), "'from' has no meaning here, because {} does not point to anything", quoted(success))
                .help("remove 'from' and what follows it")
                .explain("missing-from");
        }
        return;
    }
    // What a value points to outlives the value. So a method of a type that
    // exists to point somewhere gives that, and `from` says if it is different.
    const bool isWritten = writesReference(declaration.result);
    const auto isPlace = [&](const Local* parameter)
    {
        const Type* type = parameter->type;
        const bool isView = (type->is(TypeKind::Struct) && type->structure->isRef) || (type->is(TypeKind::Enum) && holdsBorrow(type));
        return isWritten && !isView && !(type->isReference() && !type->isOwned()) && !(type->isNullable() && !type->element->isOwned());
    };
    if (function.self != nullptr)
    {
        function.sources.push_back({-1, isPlace(function.self)});
        return;
    }
    if (function.isExtension && !function.parameters.empty())
    {
        function.sources.push_back({0, isPlace(function.parameters[0])});
        return;
    }
    const auto isSource = [&](const Local* parameter)
    {
        const Type* type = parameter->type;
        const bool isScalar = type->isNumber() || type->is(TypeKind::Character) || type->is(TypeKind::Bool);
        return holdsBorrow(type) || (parameter->mode != PassMode::Take && !isScalar && !type->isError());
    };
    for (size_t i = 0; i < function.parameters.size(); ++i)
    {
        if (isSource(function.parameters[i]))
        {
            function.sources.push_back({static_cast<int>(i), isPlace(function.parameters[i])});
        }
    }
    const bool isInstance = !function.arguments.empty() && !function.isIdentity;
    if (function.sources.size() > 1 && !isInstance && !function.isExtern && success != nullptr && holdsBorrow(success))
    {
        std::string names;
        for (const ResultSource& source : function.sources)
        {
            names += (names.empty() ? "" : ", ") + std::string(function.parameters[static_cast<size_t>(source.parameter)]->name);
        }
        errorWithHint(rangeOf(declaration.name), std::format("the result of '{}' can point into more than one parameter", function.name),
            std::format("say into which one it points after the parameters, as in 'from {}'", names))
            .note("the compiler has to know what must live as long as the result")
            .explain("missing-from");
    }
}

void Checker::checkTrapHandler(Function& function)
{
    const SourceRange name = rangeOf(function.declaration->name);
    const Type* wanted = coreType("TrapInfo");
    if (program.trapHandler != nullptr)
    {
        error(name, "'{}' already has '@trapHandler'", program.trapHandler->name).help("remove one of them. A program can have only one");
    }
    else if (function.parameters.size() != 1 || function.parameters[0]->type != wanted || !function.result->is(TypeKind::Never) ||
        function.isExtern || function.isExported || function.isTemplate || function.owner != nullptr ||
        function.parameters[0]->mode != PassMode::Read)
    {
        error(name, "this is not the signature of a trap handler").help("write 'never onTrap(TrapInfo info)'");
    }
    else
    {
        program.trapHandler = &function;
    }
}

void Checker::checkExternSignature(Function& function)
{
    if (function.isFallible)
    {
        error(rangeOf(function.declaration->result), "a function for C cannot return an error")
            .help("return a number or a null pointer that stands for a failure");
        return;
    }
    bool hasPointer = false;
    const auto examine = [&](const Type* type, const Node* node)
    {
        const Type* inner = type->is(TypeKind::Optional) ? type->element : type;
        const bool isPointer = inner->is(TypeKind::Pointer) || (inner->is(TypeKind::Function) && inner->isRaw());
        hasPointer |= isPointer;
        const Type* target = inner->is(TypeKind::Pointer) ? inner->element : nullptr;
        if (type->is(TypeKind::Float) && type->bits != 16 && type->bits != 32 && type->bits != 64 &&
            (type->bits != 128 || !program.target.hasFloat128InC))
        {
            errorWithHint(rangeOf(node),
                std::format("C has no type that corresponds to {}{}", quoted(type), type->bits == 128 ? " on this target" : ""),
                "pass a 'float64', or a pointer to it");
            return;
        }
        if (target != nullptr && target->is(TypeKind::Struct) && !target->structure->isClass)
        {
            resolveStruct(*target->structure);
            // C itself has declared a struct whose fields it hides.
            if (!isOpaque(target) && !existsInC(target))
            {
                errorWithHint(rangeOf(node), std::format("the fields of {} may be in another order than C expects", quoted(target)),
                    "write 'extern' before its 'struct', or pass a '*void' if C does not look into it");
                return;
            }
        }
        if (isPointer || type->isError() || type->is(TypeKind::Void) || type->is(TypeKind::Never) || type->is(TypeKind::Bool) ||
            type->is(TypeKind::Character) || type->isNumber() || isPlainEnum(type))
        {
            return;
        }
        if (type->is(TypeKind::Struct))
        {
            resolveStruct(*type->structure);
        }
        if (!type->is(TypeKind::Array) && existsInC(type))
        {
            hasPointer |= holdsPointer(type);
            return;
        }
        const bool never = type->is(TypeKind::Slice) || type->is(TypeKind::Optional);
        errorWithHint(rangeOf(node),
            never ? std::format("C has no type that corresponds to {}", quoted(type))
                  : std::format("C cannot have a value of type {}", quoted(type)),
            never && type->is(TypeKind::Slice) ? "pass the '.pointer' and the '.length' of the slice"
                : type->is(TypeKind::Function) ? "write 'raw' before it, for a function that C can call"
                                               : "pass a pointer to it");
    };
    const FunctionDecl& declaration = *function.declaration;
    examine(function.result, declaration.result);
    for (size_t i = 0; i < function.parameters.size(); ++i)
    {
        const Node* node = declaration.parameters[i].type;
        examine(function.parameters[i]->type, node != nullptr ? node : declaration.result);
    }
    // The compiler cannot see what C does with a pointer.
    function.isUnsafe |= function.isExtern && (hasPointer || function.isVariadic);
}

bool Checker::isPlainEnum(const Type* type)
{
    if (!type->is(TypeKind::Enum))
    {
        return false;
    }
    resolveEnum(*type->enumeration);
    return !type->enumeration->hasPayload && type->enumeration->declaration != nullptr;
}

void Checker::resolveGlobal(Global& global)
{
    const Loud loud(*this);
    if (global.state != State::New)
    {
        return;
    }
    global.state = State::Busy;
    const GlobalDecl& declaration = *global.declaration;
    const Visit visit(*this, global.module, nullptr);
    const Type* wanted = declaration.type != nullptr ? resolveValueType(declaration.type, "a global is") : nullptr;
    global.type = wanted;
    applyPlaces(declaration.modifiers, global);
    if ((global.isExtern || global.isExported) && wanted != nullptr && !wanted->isError())
    {
        if (wanted->is(TypeKind::Struct))
        {
            resolveStruct(*wanted->structure);
        }
        if (!existsInC(wanted))
        {
            error(rangeOf(declaration.type), "C cannot have a value of type {}", quoted(wanted)).help("pass a pointer to it");
        }
    }
    if (global.isExtern)
    {
        global.state = State::Done;
        return;
    }
    global.value = checkConstant(declaration.value, wanted, "the value of a global", !global.isMutable);
    if (wanted == nullptr)
    {
        global.type = global.value->type;
    }
    global.state = State::Done;
}

void Checker::checkOverloads()
{
    for (Module& item : set.modules)
    {
        for (const auto& [name, symbol] : symbolsOf[&item])
        {
            if (symbol.source == nullptr)
            {
                checkOverloads(symbol.functions);
            }
        }
    }
    const auto checkType = [&](const TypeInfo& info)
    {
        if (!info.arguments.empty() && !info.isIdentity)
        {
            return;
        }
        for (const auto& [name, methods] : info.methods)
        {
            checkOverloads(methods);
        }
        checkOverloads(info.constructors);
    };
    std::ranges::for_each(program.structs, checkType);
    std::ranges::for_each(program.enums, checkType);
    std::ranges::for_each(program.interfaces, checkType);
}

void Checker::checkOverloads(const std::vector<Function*>& functions)
{
    for (size_t i = 1; i < functions.size(); ++i)
    {
        const Function& later = *functions[i];
        module = later.module;
        const SourceRange range = later.declaration != nullptr ? rangeOf(later.declaration->name) : SourceRange();
        if (later.isExtern || later.isExported)
        {
            error(range, "C has no overloading, so there can be only one function with this name")
                .help("give each function a name of its own");
            continue;
        }
        if (later.isTemplate || later.type == nullptr)
        {
            continue; // Which one a call means is found out there.
        }
        for (size_t j = 0; j < i; ++j)
        {
            const Function& earlier = *functions[j];
            // Reading and changing versions of the index operator go together.
            const bool isPair = later.kind == FunctionKind::Operator && later.name == "[" && later.self != nullptr &&
                earlier.self != nullptr && later.self->mode != earlier.self->mode;
            if (!earlier.isTemplate && earlier.type != nullptr && !isPair &&
                std::ranges::equal(earlier.type->parameters, later.type->parameters))
            {
                const uint32_t line = earlier.file->lineColumn(rangeOf(earlier.declaration).begin).line;
                errorWithHint(range, std::format("this '{}' takes the same parameters as the one on line {}", later.name, line),
                    "change the types of the parameters, or choose another name")
                    .note("functions with the same name must differ in the types of their parameters")
                    .explain("duplicate-name");
                break;
            }
        }
    }
}

void Checker::describeProject()
{
    if (module->projects == nullptr || set.hasErrors())
    {
        return;
    }
    const auto found = symbols().find("project");
    Global* const project = found != symbols().end() ? found->second.global : nullptr;
    Function* const describe = symbolsOf[module->projects].at("describe").functions[0];
    if (project == nullptr || project->type != describe->parameters[0]->type || project->isMutable)
    {
        errorWithHint(project != nullptr ? found->second.range : SourceRange{}, "a project file must say what the project is",
            "write 'Project project = Project { name = \"...\" };'");
        return;
    }
    const SourceRange range = found->second.range;
    Expr* call = make(ExprKind::Call, coreType("string"), range, functionValue(*describe, range, true));
    call->items = program.arena.copy(std::vector<Expr*>{globalValue(*project, range)});
    const Expr* text = computeConstant(call, project->declaration->value, "the project", true);
    if (text->kind == ExprKind::Struct)
    {
        program.project = text->items[0]->text;
    }
}

void Checker::checkMain()
{
    for (const Module& each : set.modules)
    {
        if (each.testing != nullptr)
        {
            program.startTest = symbolsOf[each.testing].at("startTest").functions[0];
            program.endTest = symbolsOf[each.testing].at("endTest").functions[0];
        }
    }
    if (!program.target.hasSystem())
    {
        return; // It starts wherever it wants.
    }
    const auto found = symbols().find("main");
    if (found == symbols().end() || found->second.functions.empty())
    {
        return;
    }
    Function* main = found->second.functions[0];
    if (main->isTemplate || found->second.functions.size() > 1)
    {
        error(found->second.range, "{}", main->isTemplate ? "'main' cannot be generic" : "there can be only one 'main'");
        return;
    }
    const SourceRange range = rangeOf(main->declaration->name);
    if (main->isExtern || main->isExported)
    {
        // Reported with its signature.
    }
    else if (main->parameters.size() > 1 ||
        (!main->parameters.empty() &&
            (main->parameters[0]->type != types.slice(coreType("string"), false) || main->parameters[0]->mode != PassMode::Read)))
    {
        errorWithHint(range, "'main' takes no parameters, or the arguments of the program", "write 'main()' or 'main([]string arguments)'");
    }
    else if (main->isFallible && (main->success->is(TypeKind::Void) || main->success == types.int32))
    {
        // The start of the program prints the error.
    }
    else if (!main->result->is(TypeKind::Void) && main->result != types.int32 && !main->result->isError() &&
        !main->result->is(TypeKind::Never))
    {
        error(range, "'main' must return 'void', 'int32', '!void' or '!int32', found {}", quoted(main->result))
            .help("write 'void' if the program has no exit code, or '!void' if it can fail");
    }
    program.main = main;
}

} // namespace tempra
