#include "semantic/Checker.h"
#include "semantic/Floats.h"

#include <algorithm>
#include <format>
#include <utility>

namespace tempra
{

Checker::Symbol* Checker::coreSymbol(std::string_view name)
{
    Symbols& core = symbolsOf[&set.core];
    const auto found = core.find(name);
    if (found != core.end() && isVisible(found->second.access, set.core))
    {
        return &found->second;
    }
    if (module->projects == nullptr)
    {
        return nullptr;
    }
    Symbols& projects = symbolsOf[module->projects];
    const auto known = projects.find(name);
    return known != projects.end() && known->second.access == Access::Public ? &known->second : nullptr;
}

Module* Checker::coreModuleOf(std::string_view name)
{
    const auto found = symbolsOf[&set.core].find(name);
    return (found != symbolsOf[&set.core].end() && found->second.access == Access::Public) || module->projects == nullptr
        ? &set.core
        : module->projects;
}

Expr* Checker::structExpr(const Type* type, const std::vector<Expr*>& items)
{
    Expr* expr = make(ExprKind::Struct, type, {});
    expr->items = program.arena.copy(items);
    return expr;
}

Expr* Checker::listExpr(const Type* element, const std::vector<Expr*>& items)
{
    const Type* type = types.array(element, items.size());
    Expr* array = make(ExprKind::Array, type, {});
    array->items = program.arena.copy(items);
    Expr* place = make(ExprKind::Global, type, {});
    place->global = makeGlobal("info", array);
    if (items.empty())
    {
        // There is no first element, but the pointer must not be null.
        Expr* start = make(ExprKind::Address, types.pointer(element, false), {}, place);
        Expr* slice = make(ExprKind::MakeSlice, types.slice(element, false), {}, start);
        slice->b = numberExpr(0, types.usize);
        return slice;
    }
    Expr* first = make(ExprKind::Element, element, {}, place);
    first->b = numberExpr(0, types.usize);
    Expr* slice =
        make(ExprKind::MakeSlice, types.slice(element, false), {}, make(ExprKind::Address, types.pointer(element, false), {}, first));
    slice->b = numberExpr(items.size(), types.usize);
    return slice;
}

Expr* Checker::describeType(const Type* type, SourceRange range)
{
    Global*& known = infos[type];
    if (known == nullptr)
    {
        const Type* fieldType = coreType("FieldInfo");
        const Type* variantType = coreType("VariantInfo");
        std::vector<Expr*> fields;
        std::vector<Expr*> variants;
        infoOf(type);
        if (type->is(TypeKind::Struct))
        {
            layoutOf(type);
            checkFieldDefaults(*type->structure);
            const List<Field> all = type->structure->fields;
            for (size_t i = 0; i < all.size(); ++i)
            {
                fields.push_back(structExpr(fieldType,
                    {textExpr(std::string(all[i].name), types.text, {}), textExpr(toString(all[i].type), types.text, {}),
                        numberExpr(all[i].offset, types.usize),
                        booleanExpr(all[i].access == Access::Public || type->structure->isForeign, {}),
                        booleanExpr(all[i].defaultValue != nullptr, {}), numberExpr(reflected.size(), types.usize),
                        numberExpr(i, types.usize)}));
            }
            reflected.push_back(type);
        }
        else if (type->is(TypeKind::Enum))
        {
            for (const Variant& variant : type->enumeration->variants)
            {
                variants.push_back(structExpr(variantType,
                    {textExpr(std::string(variant.name), types.text, {}), typedInteger(widened(*variant.value), types.find("int128"), {}),
                        numberExpr(variant.payload.size(), types.usize)}));
            }
        }
        Expr* kind = make(ExprKind::Variant, coreType("TypeKind"), {});
        kind->index = kindOf(type);
        const Layout layout = layoutOf(type);
        known = makeGlobal("typeInfo",
            structExpr(coreType("TypeInfo"),
                {kind, textExpr(toString(type), types.text, {}), numberExpr(layout.size, types.usize),
                    numberExpr(layout.alignment, types.usize), numberExpr(type->bits, types.find("uint32")), listExpr(fieldType, fields),
                    listExpr(variantType, variants), booleanExpr(isCopyable(type), {}),
                    numberExpr(type->is(TypeKind::Float) ? fractionBitsOf(type) : 0, types.find("uint32"))}));
    }
    Expr* expr = make(ExprKind::Global, known->type, range);
    expr->global = known;
    return expr;
}

uint64_t Checker::kindOf(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Bool: return 0;
    case TypeKind::Integer: return 1;
    case TypeKind::Float: return 2;
    case TypeKind::Character: return 3;
    case TypeKind::Struct: return type->structure->isUnion ? 12 : 4;
    case TypeKind::Enum: return 5;
    case TypeKind::Pointer: return 6;
    case TypeKind::Slice: return 7;
    case TypeKind::Array: return 8;
    case TypeKind::Vector: return 13;
    case TypeKind::Optional: return 9;
    case TypeKind::Function: return 10;
    case TypeKind::InterfacePointer: return 11;
    default: return 14;
    }
}

std::pair<const Type*, size_t> Checker::describedField(const Local* local, SourceRange range)
{
    const Expr* value = local->constant != nullptr ? local->constant->value : nullptr;
    if (value == nullptr)
    {
        errorWithHint(range, "the field must be known at compile time", "use 'comptime for' or 'comptime val'").explain("compile-time");
        return {};
    }
    if (value->kind != ExprKind::Struct)
    {
        return {};
    }
    return {reflected.at(value->items[5]->integer->getZExtValue()), value->items[6]->integer->getZExtValue()};
}

const Local* Checker::findFieldInfo(std::string_view name)
{
    const Local* local = findLocal(name);
    return local != nullptr && local->type == coreType("FieldInfo") ? local : nullptr;
}

Expr* Checker::checkFieldOf(const CallExpr& node, const Local* local)
{
    const SourceRange range = rangeOf(&node);
    const auto [type, index] = describedField(local, range);
    Expr* pointer = node.arguments.size() == 1 ? settle(checkValue(node.arguments[0], nullptr)) : nullptr;
    if (pointer == nullptr)
    {
        error(range, "'of' takes one argument").help("pass a pointer to the struct, as in 'field.of(&value)'");
    }
    if (type == nullptr || pointer == nullptr || pointer->type->isError())
    {
        return errorExpr(range);
    }
    if (!pointer->type->is(TypeKind::Pointer) || pointer->type->element != type)
    {
        error(pointer->range, "this is a field of '{}', but {} is not a pointer to one", toString(type), quoted(pointer->type))
            .help("pass a pointer to a '{}'", toString(type));
        return errorExpr(range);
    }
    const Field& field = type->structure->fields[index];
    const bool isRaw = pointer->type->isRaw();
    if (isRaw && !body.inUnsafe)
    {
        errorWithHint(range, "using a field through a raw pointer is unsafe", "write 'unsafe' before it")
            .note("the compiler cannot check whether it still points to a value")
            .explain("unsafe-code");
    }
    if (field.isShared && !body.inUnsafe)
    {
        errorWithHint(range, "using a field of a union is unsafe", "write 'unsafe' before it").explain("union");
    }
    Expr* place = make(ExprKind::Field, field.type, range, make(ExprKind::Dereference, type, range, pointer));
    place->index = index;
    if (!requireAligned(place))
    {
        return errorExpr(range);
    }
    return make(
        ExprKind::Address, types.pointer(field.type, pointer->type->isMutable, isRaw ? Ownership::Raw : Ownership::Borrowed), range, place);
}

Expr* Checker::checkFieldDefault(const CallExpr& node, const Local* local)
{
    const SourceRange range = rangeOf(&node);
    const auto [type, index] = describedField(local, range);
    if (!node.arguments.empty())
    {
        error(range, "'getDefault' takes no arguments").help("write 'field.getDefault()'");
    }
    if (type == nullptr || !node.arguments.empty())
    {
        return errorExpr(range);
    }
    const Field& field = type->structure->fields[index];
    if (field.defaultValue == nullptr)
    {
        errorWithHint(
            range, std::format("the field '{}' has no default", field.name), "check 'field.hasDefault' first, with 'comptime if'");
        return errorExpr(range);
    }
    return field.defaultValue;
}

} // namespace tempra
