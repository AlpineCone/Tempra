// What other threads can use without a data race.

#include "semantic/Checker.h"

#include <algorithm>
#include <format>

namespace tempra
{

bool Checker::isSendable(const Type* type)
{
    return whyNotSendable(type).empty();
}

std::string Checker::whyNotSendable(const Type* type)
{
    std::set<const Type*> visited;
    return whyNotSendable(type, "it", visited);
}

std::string Checker::whyNotSendable(const Type* type, const std::string& subject, std::set<const Type*>& visited)
{
    switch (type->kind)
    {
    case TypeKind::Pointer:
    case TypeKind::Slice:
        // What can be changed has only one user at a time, on every thread.
        return type->isRaw() ? subject + " has a raw pointer, and the compiler cannot know who else uses what it points to"
                             : whyNotSendable(type->element, subject, visited);
    case TypeKind::Array:
        if (type->length == 0)
        {
            return "";
        }
        [[fallthrough]];
    case TypeKind::Optional: return whyNotSendable(type->element, subject, visited);
    case TypeKind::Result:
    {
        const std::string reason = whyNotSendable(type->element, subject, visited);
        return reason.empty() ? whyNotSendable(type->failure, subject, visited) : reason;
    }
    case TypeKind::Function: return type->isRaw() ? "" : subject + " has a function, whose type does not show which variables it uses";
    case TypeKind::InterfacePointer:
        return hasInterface(*type->element->info, "Sendable")
            ? ""
            : std::format("{} has a '{}', and not every type with that is 'Sendable'", subject, type->element->name);
    case TypeKind::Parameter:
        return hasInterface(*type->info, "Sendable")
            ? ""
            : std::format("{} has the type '{}', which says nothing about 'Sendable'", subject, type->name);
    case TypeKind::Struct:
    {
        StructInfo& info = *type->structure;
        resolveStruct(info);
        if (!visited.insert(type).second)
        {
            return "";
        }
        if (info.isVouched)
        {
            for (const GenericArgument& argument : info.arguments)
            {
                if (const std::string reason = argument.type != nullptr ? whyNotSendable(argument.type, subject, visited) : "";
                    !reason.empty())
                {
                    return reason;
                }
            }
            return "";
        }
        if (info.isClass && info.isOpen && !hasInterface(info, "Sendable"))
        {
            return std::format("a class that derives from '{}' can hold anything, unless '{}' declares 'Sendable'", info.name, info.name);
        }
        if (const std::string reason = info.base != nullptr ? whyNotSendable(info.base->type, subject, visited) : ""; !reason.empty())
        {
            return reason;
        }
        if (info.hidesRawPointer)
        {
            return std::format("'{}' of C++ may have a pointer, and the compiler cannot know who else uses what it points to", info.name);
        }
        return whyNotSendable(info, visited);
    }
    case TypeKind::Enum:
        resolveEnum(*type->enumeration);
        if (visited.insert(type).second)
        {
            for (const Variant& variant : type->enumeration->variants)
            {
                for (const Type* data : variant.payload)
                {
                    if (const std::string reason = whyNotSendable(data, std::format("'{}.{}'", type->name, variant.name), visited);
                        !reason.empty())
                    {
                        return reason;
                    }
                }
            }
        }
        return "";
    default: return "";
    }
}

std::string Checker::whyNotSendable(const StructInfo& info, std::set<const Type*>& visited)
{
    for (const Field& field : info.fields)
    {
        if (const std::string reason = whyNotSendable(field.type, std::format("'{}.{}'", info.name, field.name), visited); !reason.empty())
        {
            return reason;
        }
    }
    return "";
}

void Checker::checkSendable(const TypeInfo& info, const Name& name)
{
    if (info.isVouched || !hasInterface(const_cast<TypeInfo&>(info), "Sendable"))
    {
        return;
    }
    const std::string reason = whyNotSendable(info.type);
    if (!reason.empty())
    {
        errorWithHint(rangeOf(name), std::format("'{}' cannot be 'Sendable', because {}", info.name, reason),
            "write 'unsafe Sendable' if it takes care of that itself")
            .explain("thread-safety");
    }
}

bool Checker::checkThreads(const Local& parameter, const Expr* value)
{
    if ((!parameter.isSent && !parameter.isShared) || value->kind == ExprKind::Error)
    {
        return true;
    }
    if (value->kind == ExprKind::Convert)
    {
        value = value->a;
    }
    const auto keeps = [&](const Local& local) { return parameter.isShared ? local.isShared : local.isSent || local.isShared; };
    if (value->kind == ExprKind::Local && keeps(*value->local))
    {
        return true;
    }
    if (value->kind != ExprKind::Closure)
    {
        if (value->kind == ExprKind::Function || !value->type->is(TypeKind::Function))
        {
            return value->kind == ExprKind::Function || checkSent(value->range, "this", value->type);
        }
        errorWithHint(value->range, "another thread calls this function, but the compiler cannot see what it uses",
            "write the function here, as in '() => work()'")
            .explain("thread-safety");
        return false;
    }
    return std::ranges::all_of(value->function->captures, [&](const Local* local)
        { return keeps(*local) || checkSent(value->range, std::format("'{}'", local->isThis ? "this" : local->name), local->type); });
}

bool Checker::checkSent(SourceRange range, std::string_view what, const Type* type)
{
    const std::string reason = whyNotSendable(type);
    if (!reason.empty())
    {
        error(range, "{} cannot be used by another thread, because {}", what, reason).explain("thread-safety");
    }
    return reason.empty();
}

} // namespace tempra
