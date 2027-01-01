#include "syntax/Parser.h"

#include <format>
#include <utility>

namespace tempra
{

std::string_view nodeName(NodeKind kind)
{
    switch (kind)
    {
#define X(name) \
    case NodeKind::name: return #name;
        TEMPRA_NODES(X)
#undef X
    }
    std::unreachable();
}

std::string_view spelling(UnaryOperator op)
{
    using enum UnaryOperator;
    switch (op)
    {
    case Negate: return "-";
    case Not: return "!";
    case Complement: return "~";
    case Dereference: return "*";
    case Address: return "&";
    case MutableAddress: return "&var";
    case Try: return "try";
    case Comptime: return "comptime";
    case Unsafe: return "unsafe";
    }
    std::unreachable();
}

std::string_view spelling(BinaryOperator op)
{
    using enum BinaryOperator;
    switch (op)
    {
    case Coalesce: return "??";
    case Or: return "||";
    case And: return "&&";
    case Equal: return "==";
    case NotEqual: return "!=";
    case Less: return "<";
    case LessEqual: return "<=";
    case Greater: return ">";
    case GreaterEqual: return ">=";
    case BitOr: return "|";
    case BitXor: return "^";
    case BitAnd: return "&";
    case ShiftLeft: return "<<";
    case ShiftRight: return ">>";
    case Add: return "+";
    case Subtract: return "-";
    case WrapAdd: return "+%";
    case WrapSubtract: return "-%";
    case Multiply: return "*";
    case Divide: return "/";
    case Remainder: return "%";
    case WrapMultiply: return "*%";
    }
    std::unreachable();
}

namespace
{

/// Writes the tree as nested lists: `(kind part part ...)`. Words such as
/// `var` appear only when they apply, and types are written as in the source.
class Dumper
{
public:
    explicit Dumper(const SyntaxTree& tree) : tree(tree) {}

    std::string run()
    {
        for (const Node* item : tree.items)
        {
            node(item);
            out += '\n';
        }
        return std::move(out);
    }

private:
    const SyntaxTree& tree;
    std::string out;

    std::string_view token(uint32_t index) const { return tree.file->text(tree.source.tokens[index].range); }

    void word(std::string_view text)
    {
        if (!out.empty() && out.back() != '(' && out.back() != '\n' && out.back() != '[')
        {
            out += ' ';
        }
        out += text;
    }

    void flag(bool set, std::string_view text)
    {
        if (set)
        {
            word(text);
        }
    }

    void open(std::string_view kind)
    {
        word("(");
        out += kind;
    }

    void close() { out += ')'; }

    void optional(const Node* child)
    {
        if (child != nullptr)
        {
            node(child);
        }
    }

    template <typename T>
    void nodes(List<T*> children)
    {
        for (const Node* child : children)
        {
            node(child);
        }
    }

    void group(std::string_view kind, List<Node*> children)
    {
        if (!children.empty())
        {
            open(kind);
            nodes(children);
            close();
        }
    }

    void path(List<Name> names)
    {
        std::string text;
        for (const Name& name : names)
        {
            text += (text.empty() ? "" : ".");
            text += name.text;
        }
        word(text);
    }

    void binding(const Binding& item)
    {
        if (item.inner != nullptr)
        {
            visit(*item.inner);
            return;
        }
        const char* prefix = item.kind == BindingKind::Value ? ""
            : item.kind == BindingKind::Change               ? "var "
            : item.kind == BindingKind::Pointer              ? "*"
                                                             : "*var ";
        word(std::format("{}{}", prefix, item.name.text));
    }

    void modifiers(const Modifiers& value)
    {
        for (const Attribute& attribute : value.attributes)
        {
            if (attribute.arguments.empty())
            {
                word(attribute.name.text);
            }
            else
            {
                open(attribute.name.text);
                nodes(attribute.arguments);
                close();
            }
        }
        constexpr std::string_view access[] = {"", "internal", "protected", "public"};
        constexpr std::string_view methods[] = {"", "static", "virtual", "override", "abstract"};
        flag(value.access != Access::File, access[static_cast<size_t>(value.access)]);
        flag(value.method != MethodKind::Plain, methods[static_cast<size_t>(value.method)]);
    }

    void generics(List<GenericParameter> values)
    {
        for (const GenericParameter& value : values)
        {
            open("generic");
            optional(value.type);
            word(value.name.text);
            nodes(value.bounds);
            if (value.defaultValue != nullptr)
            {
                wrap("=", value.defaultValue);
            }
            close();
        }
    }

    void mode(PassMode value) { flag(value != PassMode::Read, value == PassMode::Change ? "var" : "own"); }

    static std::string pointer(Ownership ownership, std::string_view symbol, bool isMutable)
    {
        const char* prefix = ownership == Ownership::Owned ? "own " : ownership == Ownership::Raw ? "raw " : "";
        return std::format("{}{}{}", prefix, symbol, isMutable ? "var" : "");
    }

    void parameters(List<Parameter> values)
    {
        open("parameters");
        for (const Parameter& value : values)
        {
            if (value.isVariadic)
            {
                word("...");
                continue;
            }
            open("parameter");
            for (const Name& attribute : value.attributes)
            {
                word(attribute.text);
            }
            if (value.thisToken != 0)
            {
                word("this");
            }
            mode(value.mode);
            optional(value.type);
            word(value.name.text);
            optional(value.defaultValue);
            close();
        }
        close();
    }

    void node(const Node* any)
    {
        if (any->kind == NodeKind::ErrorNode)
        {
            word("<error>");
            return;
        }
        switch (any->kind)
        {
#define X(name) \
    case NodeKind::name: visit(*static_cast<const name*>(any)); break;
            TEMPRA_NODES(X)
#undef X
        }
    }

    void visit(const ErrorNode&) {}

    void visit(const NamedType& n)
    {
        flag(n.isVouched, "unsafe");
        if (n.arguments.empty())
        {
            path(n.path);
            return;
        }
        open("type");
        path(n.path);
        nodes(n.arguments);
        close();
    }

    void visit(const PointerType& n) { wrap(pointer(n.ownership, "*", n.isMutable), n.target); }

    void visit(const SliceType& n) { wrap(pointer(n.ownership, "[]", n.isMutable), n.element); }

    void visit(const ArrayType& n) { pair("array", n.length, n.element); }

    void visit(const OptionalType& n) { wrap("?", n.value); }

    void visit(const ResultType& n)
    {
        open("!");
        optional(n.error);
        node(n.value);
        close();
    }

    void visit(const FunctionType& n)
    {
        open(n.ownership == Ownership::Owned ? "own function" : n.ownership == Ownership::Raw ? "raw function" : "function");
        node(n.result);
        for (const ParameterType& parameter : n.parameters)
        {
            mode(parameter.mode);
            node(parameter.type);
        }
        close();
    }

    void wrap(std::string_view kind, const Node* child)
    {
        open(kind);
        node(child);
        close();
    }

    void pair(std::string_view kind, const Node* left, const Node* right)
    {
        open(kind);
        node(left);
        node(right);
        close();
    }

    void visit(const NameExpr& n)
    {
        if (n.arguments.empty())
        {
            word(n.name.text);
            return;
        }
        open("generic");
        word(n.name.text);
        nodes(n.arguments);
        close();
    }

    void visit(const ThisExpr&) { word("this"); }

    void visit(const BaseExpr&) { word("base"); }

    void visit(const ImpliedType&) { word("."); }

    void visit(const VarArgument& n) { wrap("var", n.value); }

    void visit(const NamedArgument& n) 
    {
        open("named");
        word(n.name.text);
        node(n.value);
        close();
    }

    void visit(const OmittedArgument&) { word("omitted"); }

    void visit(const NewExpr& n)
    {
        open(n.isChecked ? "new?" : "new");
        if (n.allocator != nullptr)
        {
            wrap("in", n.allocator);
        }
        optional(n.type);
        nodes(n.arguments);
        optional(n.literal);
        close();
    }

    void visit(const LiteralExpr& n) { word(token(n.firstToken)); }

    void visit(const VariantExpr& n) { word(std::format(".{}", n.name.text)); }

    void visit(const MemberExpr& n)
    {
        open("member");
        node(n.base);
        word(n.name.text);
        nodes(n.arguments);
        close();
    }

    void visit(const IndexExpr& n) { pair("index", n.base, n.index); }

    void visit(const SliceExpr& n)
    {
        open("slice");
        node(n.base);
        n.low != nullptr ? node(n.low) : word("..");
        n.high != nullptr ? node(n.high) : word("..");
        close();
    }

    void visit(const CallExpr& n)
    {
        open("call");
        node(n.callee);
        nodes(n.arguments);
        close();
    }

    void visit(const UnaryExpr& n) { wrap(spelling(n.op), n.operand); }

    void visit(const BinaryExpr& n) { pair(spelling(n.op), n.left, n.right); }

    void visit(const CatchExpr& n)
    {
        open("catch");
        node(n.value);
        word(n.error.text);
        node(n.fallback);
        close();
    }

    void visit(const IfExpr& n)
    {
        open("if");
        node(n.condition);
        node(n.thenValue);
        node(n.elseValue);
        close();
    }

    void visit(const IsExpr& n)
    {
        open(n.isTaken ? "is own" : "is");
        node(n.subject);
        visit(n.pattern);
        close();
    }

    void visit(const NamedValue& n)
    {
        open("named-value");
        flag(n.isMutable, "var");
        word(n.name.text);
        node(n.value);
        close();
    }

    void visit(const InRange& n)
    {
        open("in");
        node(n.value);
        pair(n.isInclusive ? "..=" : "..", n.low, n.high);
        close();
    }

    void visit(const SwitchExpr& n)
    {
        open(n.isTaken ? "switch own" : "switch");
        node(n.subject);
        for (const SwitchArm& arm : n.arms)
        {
            open("case");
            for (const Pattern& pattern : arm.patterns)
            {
                visit(pattern);
            }
            if (arm.guard != nullptr)
            {
                wrap("if", arm.guard);
            }
            word("=>");
            node(arm.body);
            close();
        }
        close();
    }

    void visit(const Pattern& pattern)
    {
        switch (pattern.kind)
        {
        case Pattern::Kind::Else: word("else"); break;
        case Pattern::Kind::Constant: node(pattern.low); break;
        case Pattern::Kind::Range: pair("..=", pattern.low, pattern.high); break;
        case Pattern::Kind::Variant:
            if (pattern.bindings.empty())
            {
                word(std::format(".{}", pattern.variant.text));
                break;
            }
            open(std::format(".{}", pattern.variant.text));
            for (const Binding& item : pattern.bindings)
            {
                binding(item);
            }
            close();
        }
    }

    void visit(const ArrayLiteral& n)
    {
        open(n.keys.empty() ? "elements" : "pairs");
        for (size_t i = 0; i < n.elements.size(); ++i)
        {
            if (!n.keys.empty())
            {
                node(n.keys[i]);
            }
            node(n.elements[i]);
        }
        close();
    }

    void visit(const ArrayFill& n) { pair("fill", n.value, n.count); }

    void visit(const StructLiteral& n)
    {
        open("literal");
        node(n.type);
        for (const FieldValue& field : n.fields)
        {
            if (field.isShort)
            {
                word(field.name.text);
                continue;
            }
            wrap(field.name.text, field.value);
        }
        if (n.rest != nullptr)
        {
            wrap("..", n.rest);
        }
        close();
    }

    void visit(const LambdaExpr& n)
    {
        open(n.isOwning ? "own lambda" : "lambda");
        parameters(n.parameters);
        node(n.body);
        close();
    }

    void visit(const StructExpr& n)
    {
        open("struct");
        nodes(n.members);
        close();
    }

    void visit(const JumpExpr& n)
    {
        constexpr std::string_view names[] = {"return", "fail", "break", "continue"};
        open(names[static_cast<size_t>(n.jump)]);
        optional(n.value);
        flag(static_cast<bool>(n.label), n.label.text);
        close();
    }

    void visit(const Block& n)
    {
        open("block");
        nodes(n.statements);
        close();
    }

    void visit(const LocalStmt& n) { variable("local", n); }

    void visit(const TakeApartStmt& n)
    {
        open("apart");
        flag(n.isMutable, "var");
        for (const Name& name : n.names)
        {
            word(name.text);
        }
        node(n.value);
        close();
    }

    void visit(const UnpackStmt& n)
    {
        open(n.isTaken ? "unpack own" : "unpack");
        visit(n.pattern);
        node(n.value);
        node(n.otherwise);
        close();
    }

    template <typename T>
    void variable(std::string_view kind, const T& n)
    {
        open(kind);
        if constexpr (requires { n.modifiers; })
        {
            modifiers(n.modifiers);
        }
        flag(n.isMutable, "var");
        optional(n.type);
        word(n.name.text);
        optional(n.value);
        close();
    }

    void visit(const AssignStmt& n) { pair(n.isCompound ? std::format("{}=", spelling(n.op)) : "=", n.target, n.value); }

    void visit(const CallStmt& n) { node(n.call); }

    void visit(const IfStmt& n)
    {
        open("if");
        node(n.condition);
        node(n.thenBody);
        optional(n.elseBody);
        close();
    }

    void visit(const WhileStmt& n)
    {
        open("while");
        flag(static_cast<bool>(n.label), std::format("{}:", n.label.text));
        node(n.condition);
        node(n.body);
        close();
    }

    void visit(const ForStmt& n)
    {
        open("for");
        flag(static_cast<bool>(n.label), std::format("{}:", n.label.text));
        flag(static_cast<bool>(n.index), std::format("{},", n.index.text));
        if (n.names.empty())
        {
            binding(n.item);
        }
        else
        {
            open("apart");
            for (const Name& name : n.names)
            {
                word(name.text);
            }
            close();
        }
        if (n.isRange)
        {
            pair(n.isInclusive ? "..=" : "..", n.sequence, n.rangeEnd);
        }
        else
        {
            node(n.sequence);
        }
        if (n.step != nullptr)
        {
            wrap("by", n.step);
        }
        flag(n.isReversed, "reversed");
        node(n.body);
        close();
    }

    void visit(const DeferStmt& n) { wrap(n.onErrorOnly ? "errdefer" : "defer", n.body); }

    void visit(const DiscardStmt&) { word("discard"); }

    void visit(const UnsafeStmt& n) { wrap("unsafe", n.body); }

    void visit(const ComptimeStmt& n) { wrap("comptime", n.body); }

    void visit(const AsmStmt& n)
    {
        constexpr std::string_view names[] = {"in", "out", "inout", "clobber"};
        open("asm");
        word(token(n.code));
        for (const AsmOperand& operand : n.operands)
        {
            open(names[static_cast<size_t>(operand.kind)]);
            word(token(operand.place));
            optional(operand.value);
            close();
        }
        close();
    }

    void visit(const ImportDecl& n)
    {
        open("import");
        modifiers(n.modifiers);
        path(n.path);
        flag(static_cast<bool>(n.alias), n.alias.text);
        if (!n.names.empty())
        {
            open("only");
            for (const Name& name : n.names)
            {
                word(name.text);
            }
            close();
        }
        close();
    }

    void visit(const HeaderImportDecl& n)
    {
        open(n.isCpp ? "import-cpp" : "import-c");
        modifiers(n.modifiers);
        flag(n.isUnsafe, "unsafe");
        word(token(n.header));
        word(n.alias.text);
        flag(n.throws, "throws");
        close();
    }

    void visit(const FunctionDecl& n)
    {
        constexpr std::string_view kinds[] = {"function", "computed", "operator", "constructor", "destructor"};
        open(kinds[static_cast<size_t>(n.function)]);
        modifiers(n.modifiers);
        flag(n.externToken != 0, std::format("extern {}", token(n.externToken)));
        flag(n.isUnsafe, "unsafe");
        flag(n.isFallible, "!");
        optional(n.result);
        word(n.name.text);
        generics(n.generics);
        parameters(n.parameters);
        mode(n.receiver);
        for (const Name& source : n.sources)
        {
            word(std::format("from:{}", source.text));
        }
        if (n.delegation.target != nullptr)
        {
            open("delegate");
            node(n.delegation.target);
            nodes(n.delegation.arguments);
            close();
        }
        optional(n.body);
        close();
    }

    void visit(const StructDecl& n)
    {
        constexpr std::string_view kinds[] = {
            "struct", "ref struct", "packed struct", "extern struct", "union", "class", "open class", "abstract class"};
        typeDeclaration(kinds[static_cast<size_t>(n.structure)], n);
    }

    void visit(const EnumDecl& n) { typeDeclaration("enum", n); }

    void visit(const InterfaceDecl& n) { typeDeclaration("interface", n); }

    template <typename T>
    void typeDeclaration(std::string_view kind, const T& n)
    {
        open(kind);
        modifiers(n.modifiers);
        word(n.name.text);
        generics(n.generics);
        group("bases", n.bases);
        nodes(n.members);
        close();
    }

    void visit(const AliasDecl& n)
    {
        open("alias");
        modifiers(n.modifiers);
        word(n.name.text);
        generics(n.generics);
        flag(n.isComputed, "comptime");
        node(n.target);
        close();
    }

    void visit(const GlobalDecl& n) { variable("global", n); }

    void visit(const FieldDecl& n)
    {
        open("field");
        modifiers(n.modifiers);
        node(n.type);
        word(n.name.text);
        optional(n.defaultValue);
        close();
    }

    void visit(const VariantDecl& n)
    {
        open("variant");
        word(n.name.text);
        if (!n.payload.empty())
        {
            parameters(n.payload);
        }
        optional(n.value);
        close();
    }

    void visit(const TestDecl& n)
    {
        open("test");
        word(token(n.name));
        node(n.body);
        close();
    }

    void visit(const ExternBlock& n)
    {
        open("extern");
        word(token(n.language));
        nodes(n.members);
        close();
    }

    void visit(const ComptimeDecl& n) { wrap("comptime", n.body); }
};

} // namespace

std::string dump(const SyntaxTree& tree)
{
    return Dumper(tree).run();
}

} // namespace tempra
