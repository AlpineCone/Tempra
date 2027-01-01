#include "syntax/Walk.h"

#include <type_traits>

namespace tempra
{

namespace
{

struct Walker
{
    const std::function<void(const Node*)>& visit;

    /// Visits each part, which is a node or something that has nodes.
    template <typename... Parts>
    void all(const Parts&... parts)
    {
        (one(parts), ...);
    }

    template <typename T>
    void one(const List<T>& list)
    {
        for (const T& part : list)
        {
            one(part);
        }
    }

    template <typename T>
        requires std::is_base_of_v<Node, T>
    void one(T* node)
    {
        if (node != nullptr)
        {
            visit(node);
        }
    }

    void one(const Binding& binding)
    {
        if (binding.inner != nullptr)
        {
            one(*binding.inner);
        }
    }

    void one(const Pattern& pattern) { all(pattern.bindings, pattern.low, pattern.high); }

    void one(const SwitchArm& arm) { all(arm.patterns, arm.guard, arm.body); }

    void one(const FieldValue& field) { all(field.value); }

    void one(const Parameter& parameter) { all(parameter.type, parameter.defaultValue); }

    void one(const ParameterType& parameter) { all(parameter.type); }

    void one(const Delegation& delegation) { all(delegation.target, delegation.arguments); }

    void one(const AsmOperand& operand) { all(operand.value); }

    void one(const Attribute& attribute) { all(attribute.arguments); }

    void one(const Modifiers& modifiers) { all(modifiers.attributes); }

    void one(const GenericParameter& parameter) { all(parameter.type, parameter.bounds, parameter.defaultValue); }

    void below(const ErrorNode&) {}

    void below(const NamedType& node) { all(node.arguments); }

    void below(const PointerType& node) { all(node.target); }

    void below(const SliceType& node) { all(node.element); }

    void below(const ArrayType& node) { all(node.length, node.element); }

    void below(const OptionalType& node) { all(node.value); }

    void below(const ResultType& node) { all(node.error, node.value); }

    void below(const FunctionType& node) { all(node.result, node.parameters); }

    void below(const NameExpr& node) { all(node.arguments); }

    void below(const ThisExpr&) {}

    void below(const BaseExpr&) {}

    void below(const LiteralExpr&) {}

    void below(const VariantExpr&) {}

    void below(const ImpliedType&) {}

    void below(const MemberExpr& node) { all(node.base, node.arguments); }

    void below(const IndexExpr& node) { all(node.base, node.index); }

    void below(const SliceExpr& node) { all(node.base, node.low, node.high); }

    void below(const CallExpr& node) { all(node.callee, node.arguments); }

    void below(const VarArgument& node) { all(node.value); }

    void below(const NamedArgument& node) { all(node.value); }

    void below(const OmittedArgument&) {}

    void below(const NewExpr& node) { all(node.allocator, node.type, node.arguments, node.literal); }

    void below(const UnaryExpr& node) { all(node.operand); }

    void below(const BinaryExpr& node) { all(node.left, node.right); }

    void below(const CatchExpr& node) { all(node.value, node.fallback); }

    void below(const IfExpr& node) { all(node.condition, node.thenValue, node.elseValue); }

    void below(const IsExpr& node) { all(node.subject, node.pattern); }

    void below(const NamedValue& node) { all(node.value); }

    void below(const InRange& node) { all(node.value, node.low, node.high); }

    void below(const SwitchExpr& node) { all(node.subject, node.arms); }

    void below(const ArrayLiteral& node)
    {
        for (size_t i = 0; i < node.elements.size(); ++i)
        {
            if (!node.keys.empty())
            {
                one(node.keys[i]);
            }
            one(node.elements[i]);
        }
    }

    void below(const ArrayFill& node) { all(node.value, node.count); }

    void below(const StructLiteral& node) { all(node.type, node.fields, node.rest); }

    void below(const LambdaExpr& node) { all(node.parameters, node.body); }

    void below(const StructExpr& node) { all(node.members); }

    void below(const JumpExpr& node) { all(node.value); }

    void below(const Block& node) { all(node.statements); }

    void below(const LocalStmt& node) { all(node.type, node.value); }

    void below(const TakeApartStmt& node) { all(node.value); }

    void below(const UnpackStmt& node) { all(node.pattern, node.value, node.otherwise); }

    void below(const AssignStmt& node) { all(node.target, node.value); }

    void below(const CallStmt& node) { all(node.call); }

    void below(const IfStmt& node) { all(node.condition, node.thenBody, node.elseBody); }

    void below(const WhileStmt& node) { all(node.condition, node.body); }

    void below(const ForStmt& node) { all(node.sequence, node.rangeEnd, node.step, node.body); }

    void below(const DeferStmt& node) { all(node.body); }

    void below(const DiscardStmt&) {}

    void below(const UnsafeStmt& node) { all(node.body); }

    void below(const ComptimeStmt& node) { all(node.body); }

    void below(const AsmStmt& node) { all(node.operands); }

    void below(const ImportDecl& node) { all(node.modifiers); }

    void below(const HeaderImportDecl& node) { all(node.modifiers); }

    void below(const FunctionDecl& node) { all(node.modifiers, node.result, node.generics, node.parameters, node.delegation, node.body); }

    void below(const StructDecl& node) { all(node.modifiers, node.generics, node.bases, node.members); }

    void below(const EnumDecl& node) { all(node.modifiers, node.generics, node.bases, node.members); }

    void below(const InterfaceDecl& node) { all(node.modifiers, node.generics, node.bases, node.members); }

    void below(const AliasDecl& node) { all(node.modifiers, node.generics, node.target); }

    void below(const GlobalDecl& node) { all(node.modifiers, node.type, node.value); }

    void below(const FieldDecl& node) { all(node.modifiers, node.type, node.defaultValue); }

    void below(const VariantDecl& node) { all(node.payload, node.value); }

    void below(const TestDecl& node) { all(node.body); }

    void below(const ExternBlock& node) { all(node.members); }

    void below(const ComptimeDecl& node) { all(node.body); }
};

} // namespace

void forEachChild(const Node* node, const std::function<void(const Node*)>& visit)
{
    Walker walker{visit};
    switch (node->kind)
    {
#define X(name) \
    case NodeKind::name: walker.below(*static_cast<const name*>(node)); break;
        TEMPRA_NODES(X)
#undef X
    }
}

} // namespace tempra
