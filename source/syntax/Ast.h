#pragma once

#include "syntax/Token.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace tempra
{

// The syntax tree. Every node knows which tokens it covers, so tools can get
// from the tree back to the exact text. Pointers to children are never null
// unless a comment says so; missing code is an ErrorNode.

// clang-format off
#define TEMPRA_NODES(X)                                                                            \
    X(ErrorNode)                                                                                   \
    /* types */                                                                                    \
    X(NamedType) X(PointerType) X(SliceType) X(ArrayType) X(OptionalType) X(ResultType)            \
    X(FunctionType)                                                                                \
    /* expressions */                                                                              \
    X(NameExpr) X(ThisExpr) X(BaseExpr) X(LiteralExpr) X(VariantExpr) X(ImpliedType) X(MemberExpr) X(IndexExpr)   \
    X(SliceExpr) X(CallExpr) X(VarArgument) X(NamedArgument) X(OmittedArgument) X(NewExpr)         \
    X(UnaryExpr) X(BinaryExpr) X(CatchExpr) X(IfExpr) X(IsExpr) X(NamedValue) X(InRange) X(SwitchExpr) X(ArrayLiteral)      \
    X(ArrayFill) X(StructLiteral) X(LambdaExpr) X(StructExpr) X(JumpExpr)                          \
    /* statements */                                                                               \
    X(Block) X(LocalStmt) X(TakeApartStmt) X(UnpackStmt) X(AssignStmt) X(CallStmt) X(IfStmt) X(WhileStmt) X(ForStmt)              \
    X(DeferStmt) X(DiscardStmt) X(UnsafeStmt) X(ComptimeStmt) X(AsmStmt)                           \
    /* declarations */                                                                             \
    X(ImportDecl) X(HeaderImportDecl) X(FunctionDecl) X(StructDecl) X(EnumDecl)                    \
    X(InterfaceDecl) X(AliasDecl) X(GlobalDecl) X(FieldDecl) X(VariantDecl) X(TestDecl)            \
    X(ExternBlock) X(ComptimeDecl)
// clang-format on

enum class NodeKind : uint8_t
{
#define X(name) name,
    TEMPRA_NODES(X)
#undef X
};

std::string_view nodeName(NodeKind kind);

template <typename T>
using List = std::span<T>;

struct Node
{
    NodeKind kind;
    /// Indexes of the first token and the one after the last.
    uint32_t firstToken = 0;
    uint32_t endToken = 0;

protected:
    explicit Node(NodeKind kind) : kind(kind) {}
};

template <NodeKind K>
struct NodeOf : Node
{
    static constexpr NodeKind nodeKind = K;

    NodeOf() : Node(K) {}
};

template <typename T>
const T* as(const Node* node)
{
    return node != nullptr && node->kind == T::nodeKind ? static_cast<const T*>(node) : nullptr;
}

struct Name
{
    std::string_view text;
    uint32_t token = 0;

    explicit operator bool() const { return !text.empty(); }
};

/// What a function may do with a parameter or with `this`.
enum class PassMode : uint8_t
{
    Read,
    Change, ///< `var`
    Take, ///< `own`
};

/// Who is responsible for what a pointer or a slice points to.
enum class Ownership : uint8_t
{
    Borrowed,
    Owned, ///< `own`
    Raw, ///< `raw`
};

struct ErrorNode : NodeOf<NodeKind::ErrorNode>
{
};

// ---- types

/// `std.List<int32>`. Arguments are types, literals or names of constants.
struct NamedType : NodeOf<NodeKind::NamedType>
{
    List<Name> path;
    List<Node*> arguments;
    bool isVouched = false; ///< `unsafe` before the interface of a type.
};

struct PointerType : NodeOf<NodeKind::PointerType>
{
    Ownership ownership = Ownership::Borrowed;
    bool isMutable = false;
    Node* target = nullptr;
};

struct SliceType : NodeOf<NodeKind::SliceType>
{
    Ownership ownership = Ownership::Borrowed;
    bool isMutable = false;
    Node* element = nullptr;
};

struct ArrayType : NodeOf<NodeKind::ArrayType>
{
    Node* length = nullptr;
    Node* element = nullptr;
};

struct OptionalType : NodeOf<NodeKind::OptionalType>
{
    Node* value = nullptr;
};

struct ResultType : NodeOf<NodeKind::ResultType>
{
    Node* error = nullptr; ///< Null in `!T`.
    Node* value = nullptr;
};

struct ParameterType
{
    PassMode mode = PassMode::Read;
    Node* type = nullptr;
};

struct FunctionType : NodeOf<NodeKind::FunctionType>
{
    Node* result = nullptr;
    List<ParameterType> parameters;
    Ownership ownership = Ownership::Borrowed;
};

// ---- expressions

struct NameExpr : NodeOf<NodeKind::NameExpr>
{
    Name name;
    List<Node*> arguments; ///< Generic arguments.
};

struct ThisExpr : NodeOf<NodeKind::ThisExpr>
{
};

struct BaseExpr : NodeOf<NodeKind::BaseExpr>
{
};

struct LiteralExpr : NodeOf<NodeKind::LiteralExpr>
{
    TokenKind literal = TokenKind::Null;
};

/// `.Red`
struct VariantExpr : NodeOf<NodeKind::VariantExpr>
{
    Name name;
};

/// The dot in `.{ x = 1 }`, `.(1)` and `new .(1)`, which stands for the type that is wanted there.
/// It is the type of a StructLiteral or NewExpr, or what a CallExpr calls.
struct ImpliedType : NodeOf<NodeKind::ImpliedType>
{
};

struct MemberExpr : NodeOf<NodeKind::MemberExpr>
{
    Node* base = nullptr;
    Name name;
    List<Node*> arguments; ///< Generic arguments.
};

struct IndexExpr : NodeOf<NodeKind::IndexExpr>
{
    Node* base = nullptr;
    Node* index = nullptr;
};

struct SliceExpr : NodeOf<NodeKind::SliceExpr>
{
    Node* base = nullptr;
    Node* low = nullptr; ///< May be null.
    Node* high = nullptr; ///< May be null.
};

struct CallExpr : NodeOf<NodeKind::CallExpr>
{
    Node* callee = nullptr;
    List<Node*> arguments;
    bool hasReceiver = false; ///< Whether the checker put the value in front of the name into the arguments.
};

/// `var x` as an argument, which lets the function change x.
struct VarArgument : NodeOf<NodeKind::VarArgument>
{
    Node* value = nullptr;
};

/// `width = 800` as an argument, for the parameter with that name.
struct NamedArgument : NodeOf<NodeKind::NamedArgument>
{
    Name name;
    Node* value = nullptr;
};

/// Stands for an argument that is not written, before one that is. The checker makes it.
struct OmittedArgument : NodeOf<NodeKind::OmittedArgument>
{
};

/// `new Node(1)`, `new [1, 2]` and `new [0; 10]`
struct NewExpr : NodeOf<NodeKind::NewExpr>
{
    bool isChecked = false; ///< `new?`, which gives null without memory.
    Node* allocator = nullptr; ///< May be null.
    Node* type = nullptr; ///< Null if there is a literal.
    List<Node*> arguments; ///< Those of the constructor.
    Node* literal = nullptr; ///< An ArrayLiteral, ArrayFill or StructLiteral. May be null.
};

enum class UnaryOperator : uint8_t
{
    Negate,
    Not,
    Complement,
    Dereference,
    Address,
    MutableAddress,
    Try,
    Comptime,
    Unsafe,
};
std::string_view spelling(UnaryOperator op);

struct UnaryExpr : NodeOf<NodeKind::UnaryExpr>
{
    UnaryOperator op = UnaryOperator::Negate;
    Node* operand = nullptr;
};

enum class BinaryOperator : uint8_t
{
    Coalesce,
    Or,
    And,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    BitOr,
    BitXor,
    BitAnd,
    ShiftLeft,
    ShiftRight,
    Add,
    Subtract,
    WrapAdd,
    WrapSubtract,
    Multiply,
    Divide,
    Remainder,
    WrapMultiply,
};
std::string_view spelling(BinaryOperator op);

struct BinaryExpr : NodeOf<NodeKind::BinaryExpr>
{
    BinaryOperator op = BinaryOperator::Add;
    Node* left = nullptr;
    Node* right = nullptr;
};

struct CatchExpr : NodeOf<NodeKind::CatchExpr>
{
    Node* value = nullptr;
    Name error;
    Node* fallback = nullptr; ///< A Block or an expression.
};

struct IfExpr : NodeOf<NodeKind::IfExpr>
{
    Node* condition = nullptr;
    Node* thenValue = nullptr;
    Node* elseValue = nullptr;
};

enum class BindingKind : uint8_t
{
    Value,
    Change, ///< `var item`: another name for the place itself.
    Pointer,
    MutablePointer,
};

struct Pattern;

struct Binding
{
    BindingKind kind = BindingKind::Value;
    Name name; ///< Empty if there is a pattern.
    Pattern* inner = nullptr; ///< `.Circle(r)` in `.Group(.Circle(r))`, which the data has to be. May be null.
};

struct Pattern
{
    enum class Kind : uint8_t
    {
        Else,
        Variant,
        Constant,
        Range,
    };
    Kind kind = Kind::Else;
    Name variant;
    List<Binding> bindings;
    Node* low = nullptr; ///< The constant, or the start of the range.
    Node* high = nullptr; ///< Only for Range.
};

struct SwitchArm
{
    List<Pattern> patterns;
    Node* guard = nullptr; ///< The condition in `.Box(w, h) if (w == h) => ...`. May be null.
    Node* body = nullptr; ///< A Block, an AssignStmt, a JumpExpr or another expression.
};

/// A `switch`, whether it is a statement or gives a value.
struct SwitchExpr : NodeOf<NodeKind::SwitchExpr>
{
    Node* subject = nullptr;
    bool isTaken = false; ///< `switch (own value)`: the cases get what is in it.
    List<SwitchArm> arms;
};

/// `shape is .Circle(radius)`
struct IsExpr : NodeOf<NodeKind::IsExpr>
{
    Node* subject = nullptr;
    bool isTaken = false; ///< `own shape is .Circle(radius)`: the names get what is in it.
    Pattern pattern; ///< Always a Variant.
};

/// `val found = find(x)` in a condition, which holds if there is a value.
struct NamedValue : NodeOf<NodeKind::NamedValue>
{
    bool isMutable = false;
    Name name;
    Node* value = nullptr;
};

/// `c in 'a'..='z'`
struct InRange : NodeOf<NodeKind::InRange>
{
    Node* value = nullptr;
    Node* low = nullptr;
    Node* high = nullptr;
    bool isInclusive = false;
};

struct ArrayLiteral : NodeOf<NodeKind::ArrayLiteral>
{
    List<Node*> elements;
    List<Node*> keys; ///< One for each element in `["Ada": 36]`. Else empty.
};

/// `[value; count]`
struct ArrayFill : NodeOf<NodeKind::ArrayFill>
{
    Node* value = nullptr;
    Node* count = nullptr;
};

struct FieldValue
{
    Name name;
    Node* value = nullptr;
    bool isShort = false; ///< Only the name is written, and `value` is the variable with the same name.
};

struct StructLiteral : NodeOf<NodeKind::StructLiteral>
{
    Node* type = nullptr;
    List<FieldValue> fields;
    Node* rest = nullptr; ///< `old` in `Style { width = 20, ..old }`. May be null.
};

struct Block : NodeOf<NodeKind::Block>
{
    List<Node*> statements;
};

struct Attribute
{
    Name name;
    List<Node*> arguments;
};

struct Parameter
{
    List<Name> attributes;
    bool isVariadic = false; ///< `...`, which has nothing else.
    uint32_t thisToken = 0; ///< `this` in front of what a function can be called on, as if it were a method. 0 without.
    PassMode mode = PassMode::Read;
    Node* type = nullptr; ///< Null for `...`, and in a short function that leaves it out.
    Name name;
    Node* defaultValue = nullptr; ///< May be null.
};

/// `(a, b) => a + b`
struct LambdaExpr : NodeOf<NodeKind::LambdaExpr>
{
    bool isOwning = false;
    List<Parameter> parameters;
    Node* body = nullptr; ///< A Block or an expression.
};

/// `struct { ... }` as a value, for building types at compile time.
struct StructExpr : NodeOf<NodeKind::StructExpr>
{
    List<Node*> members;
};

enum class JumpKind : uint8_t
{
    Return,
    Fail,
    Break,
    Continue,
};

/// `return`, `fail`, `break` and `continue`, as a statement or after `??` and
/// `=>`.
struct JumpExpr : NodeOf<NodeKind::JumpExpr>
{
    JumpKind jump = JumpKind::Return;
    Node* value = nullptr; ///< May be null, and always is for break and continue.
    Name label; ///< May be empty.
};

// ---- statements

struct LocalStmt : NodeOf<NodeKind::LocalStmt>
{
    bool isMutable = false;
    Node* type = nullptr; ///< Null when inferred.
    Name name;
    Node* value = nullptr; ///< Null if the value comes later.
};

/// `val (x, y) = point;`
struct TakeApartStmt : NodeOf<NodeKind::TakeApartStmt>
{
    bool isMutable = false;
    List<Name> names; ///< `_` for a field that is not needed.
    Node* value = nullptr;
};

/// `val .Circle(r) = shape else return;`
struct UnpackStmt : NodeOf<NodeKind::UnpackStmt>
{
    Pattern pattern; ///< Always a Variant.
    bool isTaken = false; ///< `= own shape`: the names get what is in it.
    Node* value = nullptr;
    Node* otherwise = nullptr; ///< A JumpExpr, a Block or an expression. None of them goes on.
};

struct AssignStmt : NodeOf<NodeKind::AssignStmt>
{
    Node* target = nullptr;
    bool isCompound = false;
    BinaryOperator op = BinaryOperator::Add; ///< Only when compound.
    Node* value = nullptr;
};

/// A call used as a statement, with any `try`, `unsafe` or `catch` around it.
struct CallStmt : NodeOf<NodeKind::CallStmt>
{
    Node* call = nullptr;
};

struct IfStmt : NodeOf<NodeKind::IfStmt>
{
    Node* condition = nullptr;
    Block* thenBody = nullptr;
    Node* elseBody = nullptr; ///< Null, a Block or an IfStmt.
};

struct WhileStmt : NodeOf<NodeKind::WhileStmt>
{
    Name label;
    Node* condition = nullptr;
    Block* body = nullptr;
};

struct ForStmt : NodeOf<NodeKind::ForStmt>
{
    Name label;
    Name index; ///< May be empty.
    Binding item; ///< Has no name if there are `names`.
    List<Name> names; ///< `x` and `y` in `for ((x, y) in points)`. `_` for a field that is not needed.
    Node* sequence = nullptr; ///< The start when this is a range.
    bool isRange = false;
    bool isInclusive = false;
    Node* rangeEnd = nullptr;
    Node* step = nullptr; ///< After `by`. May be null.
    bool isReversed = false;
    Block* body = nullptr;
};

struct DeferStmt : NodeOf<NodeKind::DeferStmt>
{
    bool onErrorOnly = false;
    Node* body = nullptr;
};

/// `discard this;`
struct DiscardStmt : NodeOf<NodeKind::DiscardStmt>
{
};

struct UnsafeStmt : NodeOf<NodeKind::UnsafeStmt>
{
    Node* body = nullptr; ///< A Block or an AsmStmt.
};

/// `comptime` before a block, an `if`, a loop or a local variable.
struct ComptimeStmt : NodeOf<NodeKind::ComptimeStmt>
{
    Node* body = nullptr;
};

struct AsmOperand
{
    enum class Kind : uint8_t
    {
        In,
        Out,
        InOut,
        Clobber,
    };
    Kind kind = Kind::In;
    uint32_t place = 0; ///< The string token.
    Node* value = nullptr; ///< Null for Clobber.
};

struct AsmStmt : NodeOf<NodeKind::AsmStmt>
{
    uint32_t code = 0; ///< The string token.
    List<AsmOperand> operands;
};

// ---- declarations

enum class Access : uint8_t
{
    File, ///< Nothing is written.
    Internal,
    Protected,
    Public,
};

enum class MethodKind : uint8_t
{
    Plain,
    Static,
    Virtual,
    Override,
    Abstract,
};

/// What may stand in front of any declaration.
struct Modifiers
{
    List<Attribute> attributes;
    Access access = Access::File;
    uint32_t accessToken = 0; ///< Only if one is written.
    bool isFromBlock = false; ///< The access is the one of the block around it.
    uint32_t startToken = 0; ///< The first one behind the attributes.
    MethodKind method = MethodKind::Plain;
    uint32_t methodToken = 0; ///< Only if one is written.
};

struct GenericParameter
{
    Name name;
    Node* type = nullptr; ///< Set when the argument is a value.
    List<Node*> bounds; ///< Interfaces, when the argument is a type.
    Node* defaultValue = nullptr; ///< A type or a constant. May be null.
};

struct ImportDecl : NodeOf<NodeKind::ImportDecl>
{
    Modifiers modifiers;
    List<Name> path;
    Name alias; ///< May be empty.
    List<Name> names; ///< `import std.threads { Locked };` makes only these known, without the module.
};

struct HeaderImportDecl : NodeOf<NodeKind::HeaderImportDecl>
{
    Modifiers modifiers;
    bool isCpp = false;
    bool isUnsafe = false; ///< Its functions need no `unsafe` at each call.
    bool throws = false; ///< Exceptions become errors.
    uint32_t header = 0; ///< The string token.
    Name alias;
};

enum class FunctionKind : uint8_t
{
    Plain,
    Computed, ///< `float32 area => ...`, which reads like a field.
    Operator,
    Constructor,
    Destructor,
};

/// How a constructor starts: `: base(...)` or `: this(...)`.
struct Delegation
{
    Node* target = nullptr; ///< ThisExpr or BaseExpr. Null if there is none.
    List<Node*> arguments;
};

struct FunctionDecl : NodeOf<NodeKind::FunctionDecl>
{
    FunctionKind function = FunctionKind::Plain;
    Modifiers modifiers;
    uint32_t externToken = 0; ///< The string after `extern`, or 0.
    bool isUnsafe = false;
    bool isFallible = false; ///< A constructor with a '!'.
    Node* result = nullptr; ///< For a constructor, its error type, which may be null. Null for a destructor.
    /// The first token of an operator, `this` for constructors and destructors.
    Name name;
    List<GenericParameter> generics;
    List<Parameter> parameters;
    PassMode receiver = PassMode::Read; ///< What is written after the parameters.
    List<Name> sources; ///< After `from`: what the result may point into.
    Delegation delegation;
    Node* body = nullptr; ///< A Block, or an expression or an AssignStmt after `=>`. Null for a declaration without a body.
};

enum class StructKind : uint8_t
{
    Plain,
    Ref, ///< Holds borrowed pointers.
    Packed, ///< Has no space between its fields.
    Extern, ///< Has the layout of C.
    Union,
    Class,
    OpenClass, ///< May be a base class.
    AbstractClass,
};

/// A struct, a class, or a union, which has only fields.
struct StructDecl : NodeOf<NodeKind::StructDecl>
{
    Modifiers modifiers;
    StructKind structure = StructKind::Plain;
    Name name;
    List<GenericParameter> generics;
    List<Node*> bases;
    List<Node*> members;

    bool isClass() const { return structure >= StructKind::Class; }
};

struct EnumDecl : NodeOf<NodeKind::EnumDecl>
{
    Modifiers modifiers;
    Name name;
    List<GenericParameter> generics;
    List<Node*> bases;
    List<Node*> members; ///< VariantDecls, then FunctionDecls.
};

struct InterfaceDecl : NodeOf<NodeKind::InterfaceDecl>
{
    Modifiers modifiers;
    Name name;
    List<GenericParameter> generics;
    List<Node*> bases;
    List<Node*> members; ///< FunctionDecls. A body is what types get that have no own one.
};

struct AliasDecl : NodeOf<NodeKind::AliasDecl>
{
    Modifiers modifiers;
    Name name;
    List<GenericParameter> generics;
    bool isComputed = false; ///< The target is a call, after `comptime`.
    Node* target = nullptr;
};

struct GlobalDecl : NodeOf<NodeKind::GlobalDecl>
{
    Modifiers modifiers;
    bool isMutable = false;
    Node* type = nullptr; ///< Null when inferred.
    Name name;
    Node* value = nullptr; ///< Null if it is defined in C.
};

struct FieldDecl : NodeOf<NodeKind::FieldDecl>
{
    Modifiers modifiers;
    Node* type = nullptr;
    Name name;
    Node* defaultValue = nullptr; ///< May be null.
};

struct VariantDecl : NodeOf<NodeKind::VariantDecl>
{
    Name name;
    List<Parameter> payload;
    Node* value = nullptr; ///< May be null.
};

struct TestDecl : NodeOf<NodeKind::TestDecl>
{
    uint32_t name = 0; ///< The string token.
    Block* body = nullptr;
};

struct ExternBlock : NodeOf<NodeKind::ExternBlock>
{
    uint32_t language = 0; ///< The string token.
    List<Node*> members;
};

/// `public { ... }` or `internal { ... }`. What is in it belongs to the file, the type or the `extern`
/// block around it, as if the word stood in front of each declaration.
struct AccessBlock
{
    uint32_t firstToken = 0; ///< The word, with the '{' right behind it.
    uint32_t endToken = 0; ///< The one after the '}'.
};

struct ComptimeDecl : NodeOf<NodeKind::ComptimeDecl>
{
    Block* body = nullptr;
};

} // namespace tempra
