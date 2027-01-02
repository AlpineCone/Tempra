#include "semantic/Checker.h"

#include <llvm/ADT/StringExtras.h>

#include <algorithm>
#include <charconv>
#include <format>
#include <utility>

namespace tempra
{

Expr* Checker::checkLiteral(const LiteralExpr& node)
{
    const SourceRange range = rangeOf(&node);
    const std::string_view text = module->file->text(range);
    switch (node.literal)
    {
    case TokenKind::True: return booleanExpr(true, range);
    case TokenKind::False: return booleanExpr(false, range);
    case TokenKind::Null: return make(ExprKind::Null, types.optional(types.voidType), range);
    case TokenKind::Integer:
    {
        std::string digits(text);
        std::erase(digits, '_');
        uint8_t base = 10;
        if (digits.size() > 1 && digits[0] == '0')
        {
            base = digits[1] == 'x' ? 16 : digits[1] == 'b' ? 2 : digits[1] == 'o' ? 8 : 10;
            digits.erase(0, base == 10 ? 0 : 2);
        }
        APInt value;
        if (digits.empty() || llvm::StringRef(digits).getAsInteger(base, value) || value.getActiveBits() > LiteralBits / 2)
        {
            error(range, "this number is too long: a literal can have at most {} bits", LiteralBits / 2)
                .help("split it, or calculate the value");
            return errorExpr(range);
        }
        Expr* expr = integerExpr(APSInt(value.zextOrTrunc(LiteralBits), false), types.int32, range);
        expr->isUntyped = true;
        return expr;
    }
    case TokenKind::Float:
    {
        std::string digits(text);
        std::erase(digits, '_');
        const APFloat value = parseReal(digits, APFloat::IEEEquad());
        Expr* expr = realExpr(value, types.float64, range);
        expr->text = text;
        expr->isUntyped = true;
        return expr;
    }
    case TokenKind::Character:
    {
        if (module->tree.source.tokens[node.firstToken].isBroken)
        {
            return errorExpr(range); // The editor asks about programs that are not finished.
        }
        const std::string bytes = unescape(text.substr(1, text.size() - 2));
        uint32_t code = static_cast<unsigned char>(bytes[0]);
        if (!text.starts_with("'\\x") && code >= 0x80)
        {
            const int extra = code >= 0xF0 ? 3 : code >= 0xE0 ? 2 : 1;
            code &= 0x3Fu >> extra;
            for (int i = 1; i <= extra; ++i)
            {
                code = code << 6 | (static_cast<unsigned char>(bytes[static_cast<size_t>(i)]) & 0x3Fu);
            }
        }
        Expr* expr = integerExpr(APSInt(APInt(LiteralBits, code), false), types.char32, range);
        expr->text = text;
        expr->isUntyped = true;
        return expr;
    }
    default: return errorExpr(range);
    }
}

std::string Checker::unescape(std::string_view text)
{
    // An escape can be unfinished while somebody writes it.
    const auto codeAt = [&](size_t from, size_t to)
    {
        uint32_t code = 0;
        if (from < to && to <= text.size())
        {
            std::from_chars(text.data() + from, text.data() + to, code, 16);
        }
        return code;
    };
    std::string out;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '\\')
        {
            out += text[i];
            continue;
        }
        if (++i == text.size())
        {
            break;
        }
        const char kind = text[i];
        switch (kind)
        {
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case '0': out += '\0'; break;
        case 'x':
            out += static_cast<char>(codeAt(i + 1, i + 3));
            i += 2;
            break;
        case 'u':
        {
            const size_t end = std::min(text.find('}', i), text.size());
            appendUtf8(out, codeAt(i + 2, end));
            i = end;
            break;
        }
        default: out += kind; break;
        }
    }
    return out;
}

void Checker::appendUtf8(std::string& out, uint32_t code)
{
    if (code < 0x80)
    {
        out += static_cast<char>(code);
    }
    else if (code < 0x800)
    {
        out += static_cast<char>(0xC0 | code >> 6);
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
    else if (code < 0x10000)
    {
        out += static_cast<char>(0xE0 | code >> 12);
        out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xF0 | code >> 18);
        out += static_cast<char>(0x80 | (code >> 12 & 0x3F));
        out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

Expr* Checker::checkCollection(const ArrayLiteral& node, const Type* wanted)
{
    const StructDecl* declaration =
        wanted != nullptr && wanted->is(TypeKind::Struct) && wanted->info == nullptr ? as<StructDecl>(wanted->structure->origin) : nullptr;
    if (declaration == nullptr || wanted->structure->module != &set.core)
    {
        return nullptr;
    }
    const std::string_view name = declaration->name.text;
    if (name == "Map")
    {
        return checkMap(node, wanted);
    }
    const std::string_view maker = name == "List" ? "listOf" : name == "Set" ? "setOf" : "";
    if (maker.empty() || !node.keys.empty())
    {
        return nullptr;
    }
    const SourceRange range = rangeOf(&node);
    const Type* item = wanted->structure->arguments[0].type;
    Expr* array = checkArray(node, types.array(item, 0));
    if (array->kind == ExprKind::Error)
    {
        return array;
    }
    Function* function = instantiate(*coreFunction(maker), {{.name = "T", .type = item}});
    Expr* call = make(ExprKind::Call, wanted, range, functionValue(*function, range, true));
    Expr* items = make(ExprKind::New, types.slice(item, true, Ownership::Owned), range, array);
    call->items = program.arena.copy(std::vector{items});
    return call;
}

Expr* Checker::checkMap(const ArrayLiteral& node, const Type* type)
{
    const SourceRange range = rangeOf(&node);
    if (node.keys.empty() && !node.elements.empty())
    {
        errorWithHint(
            rangeOf(node.elements[0]), "a map needs a value for each key", "write a ':' and the value after the key, as in '[\"Ada\": 36]'")
            .explain("type-mismatch");
        return errorExpr(range);
    }
    const Type* const keyType = type->structure->arguments[0].type;
    const Type* const valueType = type->structure->arguments[1].type;
    if (keyType->isError() || valueType->isError() || holdsBorrow(keyType) || holdsBorrow(valueType))
    {
        return errorExpr(range); // There is no such map, and that is reported where its type is written.
    }
    Function* function = instantiate(*coreFunction("mapOf"), {{.name = "K", .type = keyType}, {.name = "V", .type = valueType}});
    resolveSignature(*function);
    const Type* const item = function->parameters[0]->type->element;
    resolveStruct(*item->structure);
    std::vector<const Expr*> keys; // As they are written.
    std::vector<Expr*> items;
    bool isGood = true;
    for (size_t i = 0; i < node.elements.size(); ++i)
    {
        Expr* key = checkValue(node.keys[i], keyType);
        keys.push_back(program.arena.create<Expr>(*key));
        key = coerce(key, keyType);
        Expr* value = coerce(checkValue(node.elements[i], valueType), valueType);
        isGood &= key->kind != ExprKind::Error && value->kind != ExprKind::Error;
        items.push_back(structExpr(item, {key, value}));
    }
    if (!isGood || !checkKeys(keys))
    {
        return errorExpr(range);
    }
    Expr* array = make(ExprKind::Array, types.array(item, items.size()), range);
    array->items = program.arena.copy(items);
    Expr* call = make(ExprKind::Call, type, range, functionValue(*function, range, true));
    Expr* list = make(ExprKind::New, types.slice(item, true, Ownership::Owned), range, array);
    call->items = program.arena.copy(std::vector{list});
    return call;
}

bool Checker::checkKeys(const std::vector<const Expr*>& keys)
{
    std::map<std::string, const Expr*> known;
    bool isGood = true;
    for (const Expr* key : keys)
    {
        std::string text;
        if (key->kind == ExprKind::Integer)
        {
            text = llvm::toString(*key->integer, 10);
        }
        else if (key->kind == ExprKind::String)
        {
            text = key->text;
        }
        else
        {
            continue; // It is known only when the program runs, and then the last value counts.
        }
        if (const auto [first, isNew] = known.try_emplace(std::move(text), key); !isNew)
        {
            Report report = error(key->range, "this key is in the map twice").help("remove one of them");
            pointTo(report.explain("duplicate-name"), module, first->second->range, "it is here first");
            isGood = false;
        }
    }
    return isGood;
}

Expr* Checker::refuseKeys(const ArrayLiteral& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    if (wanted == nullptr)
    {
        errorWithHint(range, "the type of this map cannot be inferred", "write the type of the variable, as in 'Map<string, int32> ages = ...'")
            .explain("cannot-infer");
    }
    else if (!wanted->isError())
    {
        error(range, "expected {}, found a map", quoted(wanted)).help("remove the keys and the ':' after each").explain("type-mismatch");
    }
    return errorExpr(range);
}

Expr* Checker::checkArray(const ArrayLiteral& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    if (Expr* collection = checkCollection(node, wanted))
    {
        return collection;
    }
    if (!node.keys.empty())
    {
        return refuseKeys(node, wanted);
    }
    const Type* element = wanted != nullptr && (wanted->isRow() || wanted->is(TypeKind::Slice)) ? wanted->element : nullptr;
    if (wanted != nullptr && wanted->isError() && node.elements.empty())
    {
        return errorExpr(range);
    }
    if (node.elements.empty() && wanted != nullptr && wanted->is(TypeKind::Slice))
    {
        Expr* slice = listExpr(element, {});
        slice->type = wanted;
        return place(slice, range);
    }
    if (node.elements.empty() && element == nullptr)
    {
        errorWithHint(range, "the type of this empty array cannot be inferred",
            "write the type of the variable, as in '[4]int32 numbers', or 'List<int32> numbers = [];' for a list")
            .explain("cannot-infer");
        return errorExpr(range);
    }
    std::vector<Expr*> items;
    bool good = true;
    for (const Node* item : node.elements)
    {
        Expr* value = checkValue(item, element);
        if (element == nullptr)
        {
            value = settle(value);
            if (value->kind == ExprKind::Null)
            {
                error(value->range, "the type of 'null' cannot be inferred here")
                    .help("write the type of the variable, as in '?int32 number'")
                    .explain("cannot-infer");
                return errorExpr(range);
            }
            element = value->type;
        }
        value = coerce(value, element);
        good &= value->kind != ExprKind::Error;
        items.push_back(value);
    }
    if (!good || element->isError())
    {
        return errorExpr(range);
    }
    if (element->is(TypeKind::Void) || element->is(TypeKind::Never))
    {
        error(range, "an element of an array must be a value").help("use the result of a function that returns one");
        return errorExpr(range);
    }
    const bool isVector = wanted != nullptr && wanted->is(TypeKind::Vector) && wanted->length == items.size();
    Expr* array = make(ExprKind::Array, isVector ? wanted : types.array(element, items.size()), range);
    array->items = program.arena.copy(items);
    return array;
}

Expr* Checker::checkFill(const ArrayFill& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    const Type* element = wanted != nullptr && (wanted->isRow() || wanted->is(TypeKind::Slice)) ? wanted->element : nullptr;
    Expr* value = checkValue(node.value, element);
    value = element != nullptr ? coerce(value, element) : settle(value);
    const std::optional<uint64_t> length = arrayLength(node.count);
    if (value->kind == ExprKind::Error || !length)
    {
        return errorExpr(range);
    }
    if (value->kind == ExprKind::Null && value->type->element->is(TypeKind::Void))
    {
        error(value->range, "the type of 'null' cannot be inferred here")
            .help("write the type of the variable, as in '[]?int32'")
            .explain("cannot-infer");
        return errorExpr(range);
    }
    if (value->type->is(TypeKind::Void) || value->type->is(TypeKind::Never))
    {
        error(value->range, "an element of an array must be a value").help("use the result of a function that returns one");
        return errorExpr(range);
    }
    const bool isVector = wanted != nullptr && wanted->is(TypeKind::Vector) && wanted->length == *length;
    const Type* type = isVector ? wanted : types.array(value->type, *length);
    if (!checkArraySize(type, range))
    {
        return errorExpr(range);
    }
    return make(ExprKind::Fill, type, range, value);
}

bool Checker::allowsZero(const Type* type)
{
    while (type->is(TypeKind::Array))
    {
        type = type->element;
    }
    if (type->is(TypeKind::Struct))
    {
        return std::ranges::all_of(type->structure->fields, [](const Field& field) { return field.isShared || allowsZero(field.type); });
    }
    return !type->isReference();
}

bool Checker::takeRest(const StructLiteral& node, const Type* type, std::vector<Expr*>& given)
{
    const StructInfo& info = *type->structure;
    Expr* value = settle(checkValue(node.rest, type));
    if (value->type->isError())
    {
        return false;
    }
    const SourceRange range = value->range;
    const std::string code = shown(range);
    if (value->type != type)
    {
        const bool isPointer = value->type->is(TypeKind::Pointer) && value->type->element == type;
        errorWithHint(range, std::format("the other fields can only come from another '{}', found {}", type->name, quoted(value->type)),
            isPointer ? std::format("write '..*{}' for the value that it points to", code) : "")
            .explain("missing-field");
        return false;
    }
    if (info.isUnion || info.isCpp || info.destructor != nullptr)
    {
        errorWithHint(range,
            std::format("'{}' {}, so its fields cannot come from another value", type->name,
                info.destructor != nullptr ? "has a destructor"
                    : info.isUnion         ? "is a union"
                                           : "is from C++"),
            "create the value with a constructor or a function of its module")
            .explain(info.destructor != nullptr ? "destructor" : "missing-field");
        return false;
    }
    if (!info.hidden.empty() || info.isOpaque)
    {
        errorWithHint(range, std::format("'{}' has fields that cannot be used here, and they would get lost", type->name),
            "copy the whole value, and change its fields after that")
            .explain("missing-field");
        return false;
    }
    if (std::ranges::none_of(given, [](const Expr* each) { return each == nullptr; }))
    {
        error(range, "every field is given already, so nothing comes from this value").help("remove '..{}'", code).explain("missing-field");
        return false;
    }
    // What a call has made has to be somewhere while its fields go to the new value.
    Expr* const place = isPlace(value) && pathOf(value) ? value : temporary(value, "a value whose fields are used here");
    for (size_t i = 0; i < given.size(); ++i)
    {
        const Field& field = info.fields[i];
        if (given[i] != nullptr)
        {
            continue;
        }
        if (field.isShared)
        {
            errorWithHint(range, std::format("the field '{}' shares its memory with others, so it cannot come from another value", field.name),
                "copy the whole value, and change its fields after that")
                .explain("union");
            return false;
        }
        if (!isVisible(field.access, *info.module))
        {
            errorWithHint(range, std::format("the field '{}' of '{}' can be used only in its file, so it cannot come from another value",
                                     field.name, type->name),
                "use a function of its module")
                .explain("private-name");
            return false;
        }
        given[i] = make(ExprKind::Field, field.type, range, place);
        given[i]->index = i;
    }
    return true;
}

Expr* Checker::checkStruct(const StructLiteral& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    const auto* dot = as<ImpliedType>(node.type);
    const Type* type = dot != nullptr ? impliedType(*dot, wanted) : resolveType(node.type);
    if (!type->is(TypeKind::Struct) || type->structure->isClass)
    {
        if (type->is(TypeKind::Struct))
        {
            errorWithHint(range, std::format("'{}' is a class, and only its constructors create objects", type->name),
                std::format("write 'new {}(...)'", dot != nullptr ? "." : type->name))
                .explain("class-objects");
        }
        else if (!type->isError())
        {
            error(rangeOf(node.type), "{} is not a struct", quoted(type)).help("braces with fields are only for structs");
        }
        for (const FieldValue& field : node.fields)
        {
            checkValue(field.value, nullptr);
        }
        if (node.rest != nullptr)
        {
            checkValue(node.rest, nullptr);
        }
        return errorExpr(range);
    }
    resolveStruct(*type->structure);
    if (type->structure->state != State::Done)
    {
        error(range, "the fields of '{}' depend on this value", type->name);
        return errorExpr(range);
    }
    if (type->structure->needsConstructor)
    {
        errorWithHint(
            range, std::format("only a constructor of C++ can create a '{}'", type->name), std::format("write '{}(...)'", type->name));
        return errorExpr(range);
    }
    checkFieldDefaults(*type->structure);
    const List<Field> fields = type->structure->fields;
    std::vector<Expr*> given(fields.size(), nullptr);
    bool good = true;
    for (const FieldValue& item : node.fields)
    {
        if (isSuggested(item.name))
        {
            suggestFields(*type->structure, Suggestions::Place::Field);
        }
        const auto found = std::ranges::find(fields, item.name.text, &Field::name);
        if (found == fields.end())
        {
            if (const auto hidden = type->structure->hidden.find(item.name.text); hidden != type->structure->hidden.end())
            {
                error(rangeOf(item.name), "'{}' cannot be used: {}", item.name.text, hidden->second);
            }
            else if (item.name)
            {
                error(rangeOf(item.name), "'{}' has no field named '{}'", type->name, item.name.text)
                    .helpText(meantField(type, item.name.text))
                    .explain("unknown-member");
            }
            if (!item.isShort)
            {
                checkValue(item.value, nullptr);
            }
            good = false;
            continue;
        }
        const auto index = static_cast<size_t>(found - fields.begin());
        noteField(item.name, *found, *type->structure, item.isShort);
        checkAccess(found->access, *type->structure, item.name);
        if (item.isShort && !isKnownName(item.name.text))
        {
            errorWithHint(rangeOf(item.name), std::format("there is no variable named '{}' for this field", item.name.text),
                std::format("write '{} = ...' with its value", item.name.text))
                .note("a field without '=' takes the value of the variable with the same name")
                .explain("missing-field");
            given[index] = errorExpr(rangeOf(item.name));
            good = false;
            continue;
        }
        Expr* value = coerce(checkValue(item.value, found->type), found->type);
        if (given[index] != nullptr)
        {
            error(rangeOf(item.name), "the field '{}' is given twice", item.name.text).help("remove one of them");
            good = false;
        }
        if (!checkBits(*found, value))
        {
            good = false;
        }
        const auto firstBit = [](const Field& field) { return field.offset * 8 + field.firstBit; };
        const auto endBit = [&](const Field& field)
        { return firstBit(field) + (field.bitCount != 0 ? field.bitCount : layoutOf(field.type).size * 8); };
        for (size_t i = 0; found->isShared && i < fields.size(); ++i)
        {
            if (given[i] != nullptr && i != index && firstBit(fields[i]) < endBit(*found) && firstBit(*found) < endBit(fields[i]))
            {
                error(rangeOf(item.name), "'{}' and '{}' share the same memory, so only one can be given", fields[i].name, found->name)
                    .help("remove one of them")
                    .explain("union");
                good = false;
                break;
            }
        }
        given[index] = value;
        good &= value->kind != ExprKind::Error;
    }
    if (node.rest != nullptr)
    {
        good &= takeRest(node, type, given);
    }
    for (size_t i = 0; i < fields.size(); ++i)
    {
        if (given[i] == nullptr)
        {
            if (type->structure->isUnion && !type->structure->isForeign)
            {
                if (good && std::ranges::none_of(given, [](const Expr* each) { return each != nullptr; }))
                {
                    error(range, "one field of the union '{}' needs a value", type->name)
                        .help("write the one that you want to use, as in '{} {{ ... }}'", type->name)
                        .explain("union");
                    good = false;
                }
                continue;
            }
            if (type->structure->isForeign && (fields[i].isShared || allowsZero(fields[i].type)))
            {
                continue;
            }
            given[i] = fields[i].defaultValue;
            if (given[i] == nullptr && noted != nullptr && isVisible(fields[i].access, *type->structure->module))
            {
                std::vector<std::string>& missing = noted->missing[{module, range.begin}];
                if (std::string text = std::format("{} = {},", fields[i].name, emptyValue(fields[i].type));
                    std::ranges::find(missing, text) == missing.end())
                {
                    missing.push_back(std::move(text));
                }
            }
            if (given[i] == nullptr && good)
            {
                const bool isBusy = type->structure->defaults == State::Busy;
                const bool isHidden = !isVisible(fields[i].access, *type->structure->module);
                errorWithHint(range, std::format("the field '{}' needs a value", fields[i].name),
                    isHidden     ? "create the value with a constructor or a function of its module, because this field is not visible here"
                        : isBusy ? "give it here, because the defaults of this struct are not known yet"
                                 : std::format("write '{} = ...' between the braces, or give the field a default value in '{}'",
                                       fields[i].name, type->name))
                    .explain("missing-field");
                good = false;
            }
        }
    }
    if (!good)
    {
        return errorExpr(range);
    }
    Expr* value = make(ExprKind::Struct, type, range);
    value->items = program.arena.copy(given);
    return value;
}

} // namespace tempra
