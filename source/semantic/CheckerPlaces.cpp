#include "semantic/Checker.h"

#include <algorithm>
#include <format>
#include <utility>

#include <llvm/ADT/StringExtras.h>

namespace tempra
{

bool Checker::isPlace(const Expr* expr)
{
    switch (expr->kind)
    {
    case ExprKind::Local:
    case ExprKind::Global:
    case ExprKind::Dereference:
    case ExprKind::SliceElement: return true;
    case ExprKind::Field:
    case ExprKind::Element: return isPlace(expr->a);
    case ExprKind::Convert: return expr->conversion == Conversion::Unwrap && isPlace(expr->a);
    default: return false;
    }
}

bool Checker::isNarrowed(const Expr* expr)
{
    return expr->kind == ExprKind::Convert && expr->conversion == Conversion::Unwrap;
}

bool Checker::isInPacked(const Expr* place)
{
    for (; place->kind == ExprKind::Field || place->kind == ExprKind::Element; place = place->a)
    {
        if (place->a->type->is(TypeKind::Struct) && place->a->type->structure->isPacked && isAbstract(place->a->type))
        {
            return true;
        }
    }
    return false;
}

uint64_t Checker::alignmentOf(const Expr* place)
{
    const uint64_t natural = isAbstract(place->type) ? 1 : layoutOf(place->type).alignment;
    if (place->kind == ExprKind::Element && isAbstract(place->a->type))
    {
        return isInPacked(place) ? 1 : natural;
    }
    if (place->kind == ExprKind::Element)
    {
        return std::min(natural, alignmentOf(place->a));
    }
    if (place->kind != ExprKind::Field || !place->a->type->is(TypeKind::Struct))
    {
        return natural;
    }
    if (isAbstract(place->a->type))
    {
        return isInPacked(place) ? 1 : natural;
    }
    layoutOf(place->a->type);
    const uint64_t offset = place->a->type->structure->fields[place->index].offset;
    const uint64_t ofOffset = offset == 0 ? natural : offset & (~offset + 1);
    return std::min({natural, ofOffset, alignmentOf(place->a)});
}

bool Checker::isAlignedPlace(const Expr* place)
{
    if (isAbstract(place->type))
    {
        return !isInPacked(place); // It depends on what stands for the parameter.
    }
    return place->kind == ExprKind::Convert || alignmentOf(place) >= layoutOf(place->type).alignment;
}

bool Checker::requireAligned(const Expr* place)
{
    if (const Field* field = bitFieldOf(place))
    {
        errorWithHint(place->range, std::format("the bit-field '{}' has no address", field->name), "copy it into a variable first");
        return false;
    }
    if (isAlignedPlace(place))
    {
        return true;
    }
    errorWithHint(place->range,
        std::format("a pointer to {} must be aligned, and this place in a packed struct may not be", quoted(place->type)),
        "copy it into a variable first");
    return false;
}

bool Checker::checkBits(const Field& field, const Expr* value)
{
    if (field.bitCount == 0 || value->kind != ExprKind::Integer || fitsBits(*value->integer, field))
    {
        return true;
    }
    error(value->range, "{} does not fit in the {} bits of '{}'", llvm::toString(*value->integer, 10), field.bitCount, field.name)
        .help("use a smaller number, or give the field more bits")
        .explain("number-range");
    return false;
}

bool Checker::isExclusive(const Expr* place)
{
    switch (place->kind)
    {
    case ExprKind::Local:
    {
        const Local& local = *place->local;
        const Type* type = local.type->isNullable() ? local.type->element : local.type;
        const bool isShared = local.isParameter && local.mode == PassMode::Read && !(type->isReference() && !type->isOwned());
        return (!local.isAlias || local.isMutable) && !isShared;
    }
    case ExprKind::Global: return place->global->isMutable;
    case ExprKind::Dereference:
    case ExprKind::SliceElement:
        return place->a->type->isRaw() ? place->a->type->isMutable : place->a->type->isMutable && isExclusive(place->a);
    case ExprKind::Field:
    case ExprKind::Element: return isExclusive(place->a);
    case ExprKind::Convert: return place->conversion != Conversion::Unwrap || isExclusive(place->a);
    default: return true;
    }
}

std::string Checker::whyImmutable(const Expr* place)
{
    switch (place->kind)
    {
    case ExprKind::Local:
        return place->local->isMutable ? ""
            : place->local->isThis     ? "this method only reads its object"
                                       : std::format("'{}' is immutable", place->local->name);
    case ExprKind::Global: return place->global->isMutable ? "" : std::format("'{}' is immutable", place->global->name);
    case ExprKind::Dereference:
    case ExprKind::SliceElement:
    {
        const Type* type = place->a->type;
        if (type->isOwned())
        {
            // Who may change the owner may change what it owns.
            return isPlace(place->a) ? whyImmutable(place->a) : "";
        }
        if (!type->isMutable)
        {
            const Expr* owner = ownerBehind(place->a);
            return owner != nullptr         ? whyImmutable(owner)
                : type->is(TypeKind::Slice) ? "this slice can only be read"
                                            : "this pointer is read-only";
        }
        return isExclusive(place->a) ? "" : "it is reached through a read-only pointer";
    }
    case ExprKind::Field:
    case ExprKind::Element: return whyImmutable(place->a);
    case ExprKind::Convert:
        if (place->conversion == Conversion::Unwrap)
        {
            return whyImmutable(place->a);
        }
        [[fallthrough]];
    default: return "it is a temporary value";
    }
}

Function* Checker::changerFor(const Expr* call)
{
    if (call->kind != ExprKind::Call || call->b == nullptr || call->a->kind != ExprKind::Function)
    {
        return nullptr;
    }
    const Function& reading = *call->a->function;
    if (reading.changer != nullptr)
    {
        return reading.changer;
    }
    const bool isView = reading.name == "view" && itemOf(call->b->type) != nullptr;
    if ((reading.kind != FunctionKind::Operator && !isView) || reading.self->mode != PassMode::Read)
    {
        return nullptr;
    }
    for (Function* other : methodsOf(call->b->type, isView ? "varView" : reading.name))
    {
        resolveSignature(*other);
        const bool isSame = other->type != nullptr && std::ranges::equal(other->type->parameters, reading.type->parameters);
        if (isSame && other->self->mode == PassMode::Change)
        {
            return other;
        }
    }
    return nullptr;
}

const Expr* Checker::ownerBehind(const Expr* call)
{
    const bool isStuck = changerFor(call) != nullptr && isPlace(call->b) && !whyImmutable(call->b).empty();
    return isStuck ? call->b : nullptr;
}

void Checker::makeChangeable(Expr* place)
{
    // `list[i]` calls the operator that only reads, until something is changed
    // through it.
    for (Expr* part = place; part != nullptr; part = part->a)
    {
        Function* const changer = changerFor(part);
        if (changer != nullptr)
        {
            makeChangeable(part->b);
        }
        if (changer != nullptr && ownerBehind(part) == nullptr)
        {
            const bool isOperator = changer->kind == FunctionKind::Operator;
            part->a = functionValue(*changer, part->a->range, true);
            part->type = isOperator ? changer->type->element : changer->result;
        }
        if (part->kind == ExprKind::Call)
        {
            return;
        }
    }
}

bool Checker::requireChangeableView(Expr* view)
{
    makeChangeable(view);
    return ownerBehind(view) == nullptr || requireMutable(view->b, "change");
}

bool Checker::requireMutable(Expr* place, std::string_view action)
{
    if (place->type->isError())
    {
        return false;
    }
    makeChangeable(place);
    const std::string reason = whyImmutable(place);
    const Expr* root = place;
    while (root->kind == ExprKind::Field || root->kind == ExprKind::Element || root->kind == ExprKind::Convert ||
        ((root->kind == ExprKind::Dereference || root->kind == ExprKind::SliceElement) && root->a->type->isOwned()))
    {
        root = root->a;
    }
    while (root->kind == ExprKind::Dereference || root->kind == ExprKind::SliceElement)
    {
        const Expr* owner = ownerBehind(root->a);
        if (owner == nullptr)
        {
            break;
        }
        root = owner;
    }
    if (reason.empty())
    {
        return true;
    }
    std::string hint;
    SourceRange declared;
    std::string about;
    const Global* global = nullptr;
    if (root->kind == ExprKind::Local)
    {
        const Local& local = *root->local;
        const std::string name(local.name);
        const auto before = std::ranges::lower_bound(
            module->tree.source.tokens, local.range.begin, {}, [](const Token& token) { return token.range.begin; });
        const bool isVal = before != module->tree.source.tokens.begin() && std::prev(before)->kind == TokenKind::Val;
        hint = local.isOfGuard                ? "change it after the '=>', where the case has matched"
            : local.isThis                    ? "write 'var' after the parameters of the method, which allows it to change its object"
            : local.isAlias || local.isOfCase ? std::format("write 'var {}' where it gets its name", name)
            : !local.isParameter              ? (isVal ? std::format("declare '{}' with 'var' instead of 'val'", name)
                                                       : std::format("declare '{}' with 'var', as in 'var {} {}'", name, toString(local.type), name))
            : local.mode == PassMode::Take    ? std::format("move it into a variable that can change, as in 'var changed = {};'", name)
                                              : std::format("write 'var' before the type of '{}'. The caller then sees the change", name);
        declared = local.range;
        about = local.isThis ? "" : local.isOfGuard ? std::format("the condition of a case can only read '{}'", name) : std::format("'{}' is declared here without 'var'", name);
    }
    else if (root->kind == ExprKind::Global)
    {
        global = root->global;
        hint = std::format("declare '{}' with 'var'", global->name);
    }
    else if (root->kind == ExprKind::Dereference || root->kind == ExprKind::SliceElement)
    {
        const Type* type = root->a->type;
        if (root->a->kind == ExprKind::Local && root->a->local->isOfGuard)
        {
            hint = "change it after the '=>', where the case has matched";
        }
        else if (!type->isMutable)
        {
            hint = std::format("its type would have to be '{}'",
                toString(type->is(TypeKind::Slice) ? types.slice(type->element, true, type->ownership)
                                                   : types.pointer(type->element, true, type->ownership)));
        }
    }
    const std::string code = shown(place->range);
    const std::string what = code == "..." ? "this" : code == "this" ? "the object" : std::format("'{}'", code);
    // "cannot change 'count', because it is immutable" does not say the name twice.
    Report report = errorWithHint(place->range,
        std::format("cannot {} {}, because {}", action, what, reason == what + " is immutable" ? "it is immutable" : reason), hint);
    report.explain(reason.contains("temporary") ? "mutable-argument" : "immutable");
    if (!about.empty())
    {
        pointTo(report, module, declared, about);
    }
    else if (root->kind == ExprKind::Local && root->local->isThis && body.function != nullptr)
    {
        pointTo(report, *body.function, "this method has no 'var' after its parameters");
    }
    else if (global != nullptr && global->declaration != nullptr)
    {
        pointTo(report, global->module, global->module->tree.source.tokens[global->declaration->name.token].range,
            std::format("'{}' is declared here without 'var'", global->name));
    }
    return false;
}

Expr* Checker::checkPlace(const Node* node)
{
    const Symbol* symbol = nullptr;
    if (const auto* name = as<NameExpr>(node); name != nullptr && findLocal(name->name.text) == nullptr)
    {
        const auto found = symbols().find(name->name.text);
        symbol = found != symbols().end() ? &found->second : nullptr;
        if (symbol != nullptr && symbol->global != nullptr)
        {
            noteSymbol(name->name, *symbol, module);
        }
    }
    else if (const Outside outside = asOutside(node); outside.isOutside)
    {
        symbol = outside.symbol;
    }
    if (symbol != nullptr && symbol->global != nullptr)
    {
        // A constant is a value elsewhere, but here its address counts.
        Expr* value = globalValue(*symbol->global, rangeOf(node));
        if (value->kind != ExprKind::Error && value->kind != ExprKind::Global)
        {
            value = make(ExprKind::Global, symbol->global->type, rangeOf(node));
            value->global = symbol->global;
        }
        return value;
    }
    if (const auto* name = as<NameExpr>(node))
    {
        if (const Local* local = findLocal(name->name.text); local != nullptr && local->constant != nullptr)
        {
            noteLocal(rangeOf(name->name), *local);
            Expr* value = make(ExprKind::Global, local->constant->type, rangeOf(node));
            value->global = local->constant;
            return value;
        }
    }
    Expr* value = checkValue(node, nullptr);
    if (Function* changer = changerFor(value);
        changer != nullptr && changer->result->is(TypeKind::Pointer) && !value->type->is(TypeKind::Pointer))
    {
        // C++ has the same method twice. The one that only reads gave a copy.
        if (requireMutable(value->b, "change"))
        {
            value->a = functionValue(*changer, value->range, true);
            value->type = changer->result;
            value = make(ExprKind::Dereference, value->type->element, value->range, value);
        }
        return value;
    }
    return isNarrowed(value) ? value->a : value;
}

} // namespace tempra
