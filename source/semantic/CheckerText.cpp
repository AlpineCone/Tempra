#include "semantic/Checker.h"
#include "semantic/Floats.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

bool Checker::isText(const LiteralExpr& node)
{
    return node.literal == TokenKind::String || node.literal == TokenKind::RawString;
}

const Checker::TextPieces& Checker::piecesOf(const LiteralExpr& node)
{
    const auto [known, isNew] = textPieces.try_emplace(&node);
    TextPieces& pieces = known->second;
    if (!isNew)
    {
        return pieces;
    }
    const SourceRange whole = rangeOf(&node);
    const std::string_view source = module->file->text();
    const bool isRaw = node.literal == TokenKind::RawString;
    uint32_t at = whole.begin + (isRaw ? 3 : 1);
    uint32_t end = whole.end - (isRaw ? 3 : 1);
    std::string text;
    // A text over several lines starts after the first line break, and ends in
    // front of the last one. What is before the closing quotes is no part of the
    // other lines either.
    std::string_view indentation;
    if (isRaw)
    {
        const size_t first = source.find_first_not_of(" \t\r", at);
        const size_t last = source.rfind('\n', end - 1);
        if (source[first] == '\n' && last >= first && source.find_first_not_of(" \t", last + 1) == end)
        {
            indentation = source.substr(last, end - last); // With the line break in front.
            at = static_cast<uint32_t>(first);
            end = static_cast<uint32_t>(last);
        }
    }
    const uint32_t start = at;
    const auto finishText = [&]
    {
        if (!text.empty())
        {
            pieces.all.push_back({.text = isRaw ? text : unescape(text)});
            text.clear();
        }
    };
    const auto fail = [&](SourceRange range, std::string message, std::string hint)
    {
        errorWithHint(range, std::move(message), std::move(hint));
        pieces.isBroken = true;
    };
    while (at < end && !pieces.isBroken)
    {
        const char c = source[at];
        if (c == '\r' && source[at + 1] == '\n')
        {
            ++at; // The same text on every system.
            continue;
        }
        if (c == '\n' && !indentation.empty())
        {
            text += at == start ? "" : "\n";
            const size_t next = source.find_first_not_of(" \t", at + 1);
            if (source.substr(at).starts_with(indentation))
            {
                at += static_cast<uint32_t>(indentation.size());
            }
            else if (source[next] == '\n' || source[next] == '\r')
            {
                at = static_cast<uint32_t>(next); // An empty line
            }
            else
            {
                fail({at + 1, static_cast<uint32_t>(next)}, "this line starts further left than the closing quotes",
                    "indent the line, or move the closing '\"\"\"' to the left; what stands in front of it is not part of the text");
            }
            continue;
        }
        if (c == '\\' && !isRaw)
        {
            // The braces of '\u{...}' are not for a value.
            const size_t close = source[at + 1] == 'u' ? source.find('}', at) : at + 1;
            const uint32_t next = close < end ? static_cast<uint32_t>(close) + 1 : end;
            text += source.substr(at, next - at);
            at = next;
            continue;
        }
        if ((c == '{' || c == '}') && at + 1 < end && source[at + 1] == c)
        {
            text += c;
            at += 2;
            continue;
        }
        if (c == '}')
        {
            fail({at, at + 1}, "this '}' has no matching '{'", "write '}}' for a brace in the text");
        }
        else if (c == '{')
        {
            finishText();
            at = readValue(at, end, pieces, fail);
        }
        else
        {
            text += c;
            ++at;
        }
    }
    finishText();
    return pieces;
}

Expr* Checker::checkText(const LiteralExpr& node, const Type* wanted)
{
    const SourceRange range = rangeOf(&node);
    if (wanted == coreType("Format"))
    {
        return checkFormat(node);
    }
    const TextPieces& pieces = piecesOf(node);
    if (pieces.isBroken)
    {
        return errorExpr(range);
    }
    if (pieces.all.empty() || (pieces.all.size() == 1 && pieces.all[0].value == nullptr))
    {
        return textExpr(pieces.all.empty() ? "" : pieces.all[0].text, types.text, range);
    }
    // A text with values is put together in memory of its own.
    Expr* format = checkFormat(node);
    if (format->kind == ExprKind::Error)
    {
        return format;
    }
    Expr* call = make(ExprKind::Call, coreType("string"), range, functionValue(*coreFunction("formatText"), range, true));
    call->items = program.arena.copy(std::vector<Expr*>{format});
    return call;
}

Expr* Checker::checkFormat(const LiteralExpr& node)
{
    const SourceRange range = rangeOf(&node);
    // A copy, because checking the values can lead to more texts.
    const TextPieces pieces = piecesOf(node);
    if (pieces.isBroken)
    {
        return errorExpr(range);
    }
    const Type* partType = coreType("FormatPart");
    resolveEnum(*partType->enumeration);
    std::vector<Expr*> parts;
    bool isGood = true;
    bool isConstant = true;
    for (const TextPiece& piece : pieces.all)
    {
        if (piece.value == nullptr)
        {
            parts.push_back(partExpr("Text", {textExpr(piece.text, types.text, range)}, range));
            continue;
        }
        isConstant = false;
        if (!piece.label.empty())
        {
            parts.push_back(partExpr("Text", {textExpr(piece.label, types.text, range)}, range));
        }
        Expr* value = settle(checkValue(piece.value, nullptr));
        Expr* part = value->type->isError() || !allowsOptions(value, piece) ? nullptr : formatPart(value, optionsExpr(piece));
        isGood &= part != nullptr;
        parts.push_back(part);
    }
    if (!isGood)
    {
        return errorExpr(range);
    }
    if (isConstant)
    {
        return globalValue(*makeGlobal("text", structExpr(coreType("Format"), {listExpr(partType, parts)})), range);
    }
    Expr* array = make(ExprKind::Array, types.array(partType, parts.size()), range);
    array->items = program.arena.copy(parts);
    Expr* format = structExpr(coreType("Format"), {make(ExprKind::ArraySlice, types.slice(partType, false), range, temporary(array))});
    format->range = range;
    return format;
}

Expr* Checker::temporary(Expr* value, std::string_view name)
{
    Local* local = program.arena.create<Local>();
    local->name = name;
    local->type = value->type;
    local->range = value->range;
    Expr* expr = make(ExprKind::Temporary, value->type, value->range, value);
    expr->local = local;
    return expr;
}

Expr* Checker::variantExpr(const Type* type, std::string_view name, const std::vector<Expr*>& items, SourceRange range)
{
    const List<Variant> variants = type->enumeration->variants;
    Expr* expr = make(ExprKind::Variant, type, range);
    expr->index = static_cast<uint64_t>(std::ranges::find(variants, name, &Variant::name) - variants.begin());
    expr->items = program.arena.copy(items);
    return expr;
}

Expr* Checker::partExpr(std::string_view name, const std::vector<Expr*>& items, SourceRange range)
{
    const Type* type = coreType("FormatPart");
    resolveEnum(*type->enumeration);
    return variantExpr(type, name, items, range);
}

Expr* Checker::coreCall(Function& function, const std::vector<Expr*>& arguments, SourceRange range)
{
    Expr* callee = functionValue(function, range, true);
    Expr* call = make(ExprKind::Call, function.result, range, callee);
    call->items = program.arena.copy(arguments);
    return call;
}

Expr* Checker::optionsExpr(const TextPiece& piece)
{
    const auto choice = [&](std::string_view type, uint64_t index)
    {
        resolveEnum(*coreType(type)->enumeration);
        Expr* expr = make(ExprKind::Variant, coreType(type), piece.range);
        expr->index = index;
        return expr;
    };
    return structExpr(coreType("FormatOptions"),
        {choice("Alignment", piece.alignment), choice("Notation", piece.notation), numberExpr(piece.width, types.find("uint32")),
            typedInteger(APSInt(APInt(64, static_cast<uint64_t>(int64_t{piece.precision}), true), false), types.int32, {})});
}

bool Checker::allowsOptions(const Expr* value, const TextPiece& piece)
{
    // Generic code is written for all types.
    const bool isGeneric = body.function != nullptr &&
        (!body.function->arguments.empty() || (body.function->owner != nullptr && !body.function->owner->arguments.empty()));
    const Type* type = value->type;
    while (type->is(TypeKind::Optional))
    {
        type = type->element;
    }
    if (isGeneric || !isWritable(type))
    {
        return true;
    }
    const char* problem = nullptr;
    if (type == coreType("Format"))
    {
        problem = piece.alignment != 0 || piece.width != 0 || piece.precision >= 0 || piece.notation != 0
            ? "a text with values takes no options"
            : nullptr;
    }
    else if (piece.alignment == 4 && !type->is(TypeKind::Integer) && !type->is(TypeKind::Float))
    {
        problem = "only numbers can be filled up with zeros";
    }
    else if (piece.precision >= 0 && !type->is(TypeKind::Float))
    {
        problem = "only numbers with a fraction can have a precision";
    }
    else if (piece.notation == 3 && !type->is(TypeKind::Float))
    {
        problem = "'e' is only for numbers with a fraction";
    }
    else if ((piece.notation == 1 || piece.notation == 2) && !type->is(TypeKind::Integer))
    {
        problem = "'x' and 'b' are only for whole numbers";
    }
    if (problem != nullptr)
    {
        errorWithHint(piece.range, problem, "remove this option")
            .note("the value has the type '{}'", toString(value->type))
            .explain("text-format");
    }
    return problem == nullptr;
}

bool Checker::isWritable(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Bool:
    case TypeKind::Character:
    case TypeKind::Integer:
    case TypeKind::Float: return true;
    case TypeKind::Struct: return type == coreType("Format") || type == coreType("string");
    case TypeKind::Slice: return type->element == types.char8;
    case TypeKind::Optional: return isWritable(type->element) || declaresFormattable(type->element);
    case TypeKind::Enum: resolveEnum(*type->enumeration); return !type->enumeration->hasPayload && !declaresFormattable(type);
    default: return false;
    }
}

Expr* Checker::formatPart(Expr* value, Expr* options)
{
    value = isCppText(value) ? coerce(value, types.text) : value;
    const SourceRange range = value->range;
    // Numbers that the processor does not have are written by code that others do not need.
    const Type* const number = value->type->is(TypeKind::Optional) ? value->type->element : value->type;
    const bool isReal = number->is(TypeKind::Float);
    if (number->bits > (isReal ? 64 : 128) && (isReal || number->is(TypeKind::Integer)))
    {
        Function& large = *instantiate(*coreFunction(isReal ? "largeReal" : "largeWhole"), {{.name = isReal ? "R" : "I", .type = number}});
        value = coreCall(large, {coerce(value, types.optional(number))}, range);
    }
    const Type* type = value->type;
    const Type* pointer = types.interfacePointer(coreType("Formattable"), false);
    if (type->is(TypeKind::InterfacePointer) && type->element == pointer->element)
    {
        return partExpr("Value", {coerce(value, pointer), options}, range);
    }
    if (declaresFormattable(type))
    {
        Expr* place = isPlace(value) && isAlignedPlace(value) ? value : temporary(value);
        Expr* address = make(ExprKind::Address, types.pointer(type, false), range, place);
        return partExpr("Value", {coerce(address, pointer), options}, range);
    }
    if (!isWritable(type))
    {
        std::string hint = std::format(
            "declare the interface 'Formattable' on '{}', or write its parts one by one", toString(type));
        if (type->is(TypeKind::Pointer))
        {
            hint = std::format("write '*{}' for the value that it points to", shown(range));
        }
        else if (type->is(TypeKind::Parameter))
        {
            hint = std::format("write '{} : Formattable' where the parameter is declared", toString(type));
        }
        else if (type->is(TypeKind::Result))
        {
            hint = "write 'try' before it to pass the error on, or 'catch (e) ...' after it to handle the error";
        }
        else if (type->is(TypeKind::Void) || type->is(TypeKind::Never))
        {
            hint = "use a function that returns something";
        }
        else if (infoOf(type) == nullptr)
        {
            hint = "";
        }
        else if (type->is(TypeKind::Struct) && as<StructDecl>(type->structure->origin) != nullptr && !type->structure->isUnion &&
            type->structure->module->package == module->package && !type->structure->module->isLibrary)
        {
            const Module& where = *type->structure->module;
            hint = std::format("write 'struct {} : Formattable' where it is declared, and it is written with all its fields",
                where.file->text(placeOfType(*type->structure)));
            if (type->structure->isClass)
            {
                hint.replace(hint.find("struct"), 6, "class");
            }
        }
        errorWithHint(range, std::format("{} cannot be written as text", quoted(type)), hint).explain("text-format");
        return nullptr;
    }
    switch (type->kind)
    {
    case TypeKind::Bool:
    {
        Expr* word = make(ExprKind::If, types.text, range, value, textExpr("true", types.text, range));
        word->c = textExpr("false", types.text, range);
        return partExpr("Word", {word, options}, range);
    }
    case TypeKind::Integer:
        return partExpr(type->isSigned ? "Signed" : "Unsigned",
            {coerceNumber(value, types.find(type->isSigned ? "int128" : "uint128")), options}, range);
    case TypeKind::Float:
        return partExpr("Real",
            {coerce(value, types.float64), numberExpr(fractionBitsOf(type) + 1, types.int32),
                typedInteger(APSInt::get(lowestPowerOf(type)), types.int32, range), options},
            range);
    case TypeKind::Character:
        return type == types.char8 ? partExpr("Byte", {value, options}, range)
                                   : partExpr("Character", {coerceNumber(value, types.find("uint32")), options}, range);
    case TypeKind::Slice: return partExpr("Word", {coerce(value, types.text), options}, range);
    case TypeKind::Struct:
        return type == coreType("Format")
            ? partExpr("Nested", {value}, range)
            : partExpr("Word", {coerce(isPlace(value) ? value : temporary(value), types.text), options}, range);
    case TypeKind::Enum:
    {
        Function* name = instantiate(*coreFunction("enumValueName"), {{.name = "E", .type = type}});
        return partExpr("Word", {coreCall(*name, {value}, range), options}, range);
    }
    default: break; // An optional.
    }
    Expr* kept = value;
    Expr* again = value;
    if (value->kind != ExprKind::Local)
    {
        // What has a place stays there, because it may not be possible to copy it.
        const bool isBehind = isPlace(value) && isAlignedPlace(value);
        const Type* const address = types.pointer(type, false);
        Expr* once = temporary(isBehind ? make(ExprKind::Address, address, range, value) : value);
        Expr* local = make(ExprKind::Local, once->type, range);
        local->local = once->local;
        kept = isBehind ? make(ExprKind::Dereference, type, range, once) : once;
        again = isBehind ? make(ExprKind::Dereference, type, range, local) : local;
    }
    Expr* part = formatPart(convert(again, Conversion::Unwrap, type->element), options);
    if (part == nullptr)
    {
        return nullptr;
    }
    Expr* isNull = binaryOperation(BinaryOperator::Equal, kept, make(ExprKind::Null, type, range), range);
    Expr* choice = make(ExprKind::If, part->type, range, isNull, partExpr("Word", {textExpr("null", types.text, range), options}, range));
    choice->c = part;
    return choice;
}

Expr* Checker::coerceNumber(Expr* value, const Type* type)
{
    return value->type == type ? value
        : value->kind == ExprKind::Integer
        ? typedInteger(widened(*value->integer), type, value->range)
        : convert(value, value->type->is(TypeKind::Integer) ? Conversion::Widen : Conversion::Cast, type);
}

Expr* Checker::checkFormatCall(const CallExpr& node, Expr* base, const Type* type)
{
    const SourceRange range = rangeOf(&node);
    if (node.arguments.size() != 2)
    {
        error(range, "'format' takes two arguments").help("write '(*var TextWriter writer, FormatOptions options)'").explain("text-format");
        return errorExpr(range);
    }
    const Type* writerType = types.interfacePointer(coreType("TextWriter"), true);
    Expr* writer = coerce(checkValue(node.arguments[0], writerType), writerType);
    Expr* options = coerce(checkValue(node.arguments[1], coreType("FormatOptions")), coreType("FormatOptions"));
    if (writer->kind == ExprKind::Error || options->kind == ExprKind::Error)
    {
        return errorExpr(range);
    }
    if (base->type->is(TypeKind::Pointer))
    {
        base = make(ExprKind::Dereference, type, base->range, base);
    }
    Expr* part = formatPart(base, options);
    const Type* partType = coreType("FormatPart");
    Function* write = infoOf(partType)->methods.at("writeTo")[0];
    Expr* call = make(ExprKind::Call, types.voidType, range, functionValue(*write, range, true), temporary(part));
    call->items = program.arena.copy(std::vector<Expr*>{writer});
    return call;
}

} // namespace tempra
