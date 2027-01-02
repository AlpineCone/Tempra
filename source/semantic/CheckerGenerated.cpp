#include "semantic/Checker.h"

#include <algorithm>
#include <format>
#include <set>

// The methods that the compiler writes for a type that only declares an interface: `clone`, and
// `format` of an enum. They are written as code, so everything in them is checked like the code of
// the program.

namespace tempra
{

namespace
{

/// Makes code without a file. All of it stands at the name of the method in the interface.
class CodeWriter
{
public:
    CodeWriter(Arena& arena, uint32_t token) : arena(arena), token(token) {}

    template <typename T>
    T* make() const
    {
        T* node = arena.create<T>();
        node->firstToken = token;
        node->endToken = token + 1;
        return node;
    }

    Name named(std::string_view text) const { return {text, token}; }

    Node* name(std::string_view text) const
    {
        auto* node = make<NameExpr>();
        node->name = named(text);
        return node;
    }

    Node* member(Node* base, std::string_view text) const
    {
        auto* node = make<MemberExpr>();
        node->base = base;
        node->name = named(text);
        return node;
    }

    Node* addressOf(Node* place) const
    {
        auto* node = make<UnaryExpr>();
        node->op = UnaryOperator::Address;
        node->operand = place;
        return node;
    }

    Node* call(Node* callee, const std::vector<Node*>& arguments) const
    {
        auto* node = make<CallExpr>();
        node->callee = callee;
        node->arguments = arena.copy(arguments);
        return node;
    }

    Node* statement(Node* call) const
    {
        auto* node = make<CallStmt>();
        node->call = call;
        return node;
    }

    Node* giveBack(Node* value) const
    {
        auto* node = make<JumpExpr>();
        node->value = value;
        return node;
    }

    Block* block(const std::vector<Node*>& statements) const
    {
        auto* node = make<Block>();
        node->statements = arena.copy(statements);
        return node;
    }

    /// `switch (this)`, with a name for all data of each variant.
    template <typename Body>
    SwitchExpr* switchOver(Program& program, List<Variant> variants, const Body& bodyOf) const
    {
        std::vector<SwitchArm> arms;
        for (const Variant& variant : variants)
        {
            std::vector<Binding> bindings;
            for (size_t i = 0; i < variant.payload.size(); ++i)
            {
                // Nobody can write such a name, so it is never the name of something else.
                bindings.push_back({.name = named(program.texts.emplace_back(std::format("value#{}", i)))});
            }
            Pattern pattern;
            pattern.kind = Pattern::Kind::Variant;
            pattern.variant = named(variant.name);
            pattern.bindings = arena.copy(bindings);
            SwitchArm arm;
            arm.patterns = arena.copy(std::vector{pattern});
            arm.body = bodyOf(variant, bindings);
            arms.push_back(arm);
        }
        auto* node = make<SwitchExpr>();
        node->subject = make<ThisExpr>();
        node->arms = arena.copy(arms);
        return node;
    }

private:
    Arena& arena;
    uint32_t token;
};

} // namespace

const Node* Checker::writtenBody(const Function& function)
{
    const Node* const usual = function.declaration->body;
    if (!function.isGenerated || function.isAbstract)
    {
        return usual;
    }
    TypeInfo& info = *function.owner;
    const Type* const type = info.type;
    if (!type->is(TypeKind::Struct) && !type->is(TypeKind::Enum))
    {
        return usual;
    }
    const CodeWriter code(program.arena, function.declaration->name.token);
    if (function.name == "format")
    {
        if (!type->is(TypeKind::Enum))
        {
            return usual; // The library can write the fields of a struct.
        }
        resolveEnum(*type->enumeration);
        return code.block({code.switchOver(program, type->enumeration->variants,
            [&](const Variant& variant, const std::vector<Binding>& values) { return writtenFormat(code, variant, values); })});
    }
    const SourceRange place = placeOfType(info);
    if (!checkCloneable(info, place))
    {
        return usual;
    }
    // What a plain copy copies needs no more than that.
    const auto copyOf = [&](const Type* part, Node* value)
    { return isCopyable(part) && !declaresCloneable(part) ? value : code.call(code.name("cloneValue"), {code.addressOf(value)}); };
    if (type->is(TypeKind::Enum))
    {
        return code.giveBack(code.switchOver(program, type->enumeration->variants,
            [&](const Variant& variant, const std::vector<Binding>& values) -> Node*
            {
                auto* made = code.make<VariantExpr>();
                made->name = code.named(variant.name);
                std::vector<Node*> copies;
                for (size_t i = 0; i < values.size(); ++i)
                {
                    copies.push_back(copyOf(variant.payload[i], code.name(values[i].name.text)));
                }
                return copies.empty() ? made : code.call(made, copies);
            }));
    }
    auto* made = code.make<StructLiteral>();
    auto* self = code.make<NamedType>();
    self->path = program.arena.copy(std::vector{code.named("Self")});
    made->type = self;
    std::vector<FieldValue> fields;
    for (const Field& field : type->structure->fields)
    {
        fields.push_back({.name = code.named(field.name), .value = copyOf(field.type, code.member(code.make<ThisExpr>(), field.name))});
    }
    made->fields = program.arena.copy(fields);
    return code.giveBack(made);
}

template <typename Code>
Node* Checker::writtenFormat(const Code& code, const Variant& variant, const std::vector<Binding>& values)
{
    const auto textNode = [&](std::string text)
    {
        auto* node = code.template make<LiteralExpr>();
        node->literal = TokenKind::String;
        textPieces[node].all.push_back({.text = std::move(text)});
        return node;
    };
    if (values.empty())
    {
        auto* alignment = code.template make<VariantExpr>();
        alignment->name = code.named("Left");
        return code.block({code.statement(code.call(code.name("writePadded"),
            {code.name("writer"), textNode(std::string(variant.name)), code.name("options"), alignment}))});
    }
    std::vector<Node*> steps;
    const auto write = [&](std::string text)
    { steps.push_back(code.statement(code.call(code.member(code.name("writer"), "writeText"), {textNode(std::move(text))}))); };
    for (size_t i = 0; i < values.size(); ++i)
    {
        std::string before = i == 0 ? std::string(variant.name) + "(" : ", ";
        if (variant.declaration != nullptr && variant.declaration->payload[i].name)
        {
            before += std::string(variant.declaration->payload[i].name.text) + " = ";
        }
        write(std::move(before));
        steps.push_back(code.statement(code.call(
            code.name("formatValue"), {code.name("writer"), code.addressOf(code.name(values[i].name.text)), code.name("options")})));
    }
    write(")");
    return code.block(steps);
}

bool Checker::declaresCloneable(const Type* type)
{
    const Type* interface = coreType("Cloneable");
    return !interface->isError() && declares(type, *interface->info);
}

bool Checker::checkCloneable(const TypeInfo& info, SourceRange range)
{
    const Visit visit(*this, info.module, const_cast<TypeInfo*>(&info));
    const auto fail = [&](std::string message)
    {
        errorWithHint(range, std::format("'{}' cannot get a method 'clone' by itself, because {}", info.name, message),
            info.type->is(TypeKind::Struct) && info.type->structure->isClass
                ? "remove 'Cloneable', and create another object where you need one"
                : std::format("write the method '{} clone()' yourself, or remove 'Cloneable'", info.name))
            .explain("clone");
        return false;
    };
    const auto isGood = [&](const Type* type, const std::string& what)
    {
        std::set<const Type*> visited;
        const std::string problem = whyNotCloned(type, visited);
        return problem.empty() || fail(std::format("{} {}", what, problem));
    };
    if (info.type->is(TypeKind::Enum))
    {
        EnumInfo& enumeration = *info.type->enumeration;
        resolveEnum(enumeration);
        return std::ranges::all_of(enumeration.variants, [&](const Variant& variant)
            { return std::ranges::all_of(variant.payload, [&](const Type* type) { return isGood(type, std::format("the data of '.{}'", variant.name)); }); });
    }
    StructInfo& structure = *info.type->structure;
    resolveStruct(structure);
    if (structure.isClass)
    {
        return fail("it is a class, and its objects can belong to a derived class");
    }
    if (structure.destructor != nullptr)
    {
        return fail("it has a destructor, which would run for the copy as well");
    }
    if (structure.isUnion)
    {
        return fail("it is a union, and nobody knows which field has a value");
    }
    for (const Field& field : structure.fields)
    {
        if (!isGood(field.type, std::format("the field '{}'", field.name)))
        {
            return false;
        }
        if (structure.isPacked && (!isCopyable(field.type) || declaresCloneable(field.type)))
        {
            return fail(std::format("nothing can point to the field '{}' of a packed struct", field.name));
        }
    }
    return true;
}

std::string Checker::whyNotCloned(const Type* type, std::set<const Type*>& visited)
{
    switch (type->kind)
    {
    case TypeKind::Array:
    case TypeKind::Optional: return whyNotCloned(type->element, visited);
    case TypeKind::Result:
        return isCopyable(type) ? whyNotCloned(type->element, visited) : std::format("has the type {}, which has no 'clone'", quoted(type));
    case TypeKind::Pointer:
    case TypeKind::Slice:
    case TypeKind::InterfacePointer:
        if (type->isRaw())
        {
            return "has a raw pointer, and the compiler cannot know who owns what it points to";
        }
        if (!type->isOwned())
        {
            return type->isMutable ? std::format("is {}, and only one pointer at a time can change something", quoted(type)) : "";
        }
        if (type->is(TypeKind::InterfacePointer) || (type->element->is(TypeKind::Struct) && type->element->structure->isClass))
        {
            return std::format("is {}, and the object can have another type", quoted(type));
        }
        return whyNotCloned(type->element, visited);
    case TypeKind::Function:
        return type->isRaw() ? "" : "is a function with variables that it can change";
    case TypeKind::Interface: return "is an object of a type that is not known";
    case TypeKind::Struct:
    {
        StructInfo& info = *type->structure;
        if (!visited.insert(type).second || declaresCloneable(type))
        {
            return "";
        }
        resolveStruct(info);
        const auto* declaration = as<StructDecl>(info.origin);
        if (info.module == &set.core && declaration != nullptr &&
            (declaration->name.text == "List" || declaration->name.text == "Map" || declaration->name.text == "Set"))
        {
            for (const GenericArgument& argument : info.arguments)
            {
                if (const std::string problem = argument.type != nullptr ? whyNotCloned(argument.type, visited) : ""; !problem.empty())
                {
                    return problem;
                }
            }
            return "";
        }
        if (info.hidesPointer || info.hidesRawPointer || info.isOpaque || info.isCpp)
        {
            return std::format("has the type '{}', and not all of its fields are known", info.name);
        }
        if (!isCopyable(type))
        {
            return std::format("has the type '{}', which has no 'clone'", info.name);
        }
        for (const Field& field : info.fields)
        {
            if (const std::string problem = whyNotCloned(field.type, visited); !problem.empty())
            {
                return problem;
            }
        }
        return "";
    }
    case TypeKind::Enum:
        if (!visited.insert(type).second || declaresCloneable(type))
        {
            return "";
        }
        resolveEnum(*type->enumeration);
        if (!isCopyable(type))
        {
            return std::format("has the type '{}', which has no 'clone'", type->enumeration->name);
        }
        for (const Variant& variant : type->enumeration->variants)
        {
            for (const Type* part : variant.payload)
            {
                if (const std::string problem = whyNotCloned(part, visited); !problem.empty())
                {
                    return problem;
                }
            }
        }
        return "";
    default: return "";
    }
}

} // namespace tempra
