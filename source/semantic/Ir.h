#pragma once

#include "semantic/Types.h"
#include "syntax/Ast.h"

#include <llvm/ADT/APFloat.h>
#include <llvm/ADT/APSInt.h>

#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace tempra
{

// The checked form of a program. Names are resolved, every expression has its
// final type, and every conversion and address is written out. The next step
// turns it into a graph, on which the rules about memory are checked.

enum class State : uint8_t
{
    New,
    Busy,
    Done
};

struct Function;
struct Module;
struct Stmt;

struct Local
{
    std::string_view name;
    const Type* type = nullptr;
    SourceRange range; ///< The name in the declaration.
    bool isMutable = false;
    bool isParameter = false;
    PassMode mode = PassMode::Take; ///< Of a parameter. One that is only read or changed belongs to the caller.
    bool isThis = false;
    bool isLate = false; ///< Declared without a value.
    bool isSent = false; ///< A parameter that another thread uses.
    bool isShared = false; ///< A parameter that several threads call at once.
    bool isAlias = false; ///< Another name for a place, which it does not own.
    bool isOfCase = false; ///< Stands for data of an enum in a `switch`, or behind `is`.
    bool isOfGuard = false; ///< The same in the condition of a case, which can only read it.
    struct Global* constant = nullptr; ///< After `comptime val`, what holds the value.
};

struct Expr;

struct Global
{
    std::string_view name;
    const Type* type = nullptr;
    bool isMutable = false;
    Expr* value = nullptr; ///< A constant.
    const GlobalDecl* declaration = nullptr;
    Module* module = nullptr;
    State state = State::New;
    bool isExtern = false; ///< Defined in C. Has no `value`.
    bool isExported = false; ///< C knows it as `linkName`.
    Access access = Access::File;
    std::string section; ///< Where it goes. Empty for the usual place.
    bool isThreadLocal = false;
    std::string linkName;
    uint64_t alignment = 0; ///< If it is more than that of the type.
};

struct Field
{
    std::string_view name;
    const Type* type = nullptr;
    Expr* defaultValue = nullptr; ///< May be null.
    Access access = Access::File;
    uint64_t offset = 0; ///< Known when `isPlaced` is set.
    bool isShared = false; ///< In a union: other fields use the same memory.
    unsigned bitCount = 0; ///< Of a bit-field of C. 0 for all others.
    unsigned firstBit = 0; ///< In the byte at `offset`.
};

/// What stands for a parameter of generic code. Exactly one of the two is set.
struct GenericArgument
{
    std::string_view name;
    const Type* type = nullptr;
    Expr* value = nullptr;
    /// Whether this is not a real argument, but stands for any while the generic
    /// code itself is checked.
    bool isAbstract = false;
};

using GenericArguments = std::vector<GenericArgument>;

/// What all types with a declaration have in common.
struct TypeInfo
{
    std::string_view name;
    Module* module = nullptr;
    const Type* type = nullptr;
    /// By name, and more than one where they are overloaded. Operators have
    /// their first token as a name.
    std::map<std::string_view, std::vector<Function*>> methods;
    std::vector<Function*> constructors;
    Function* destructor = nullptr;
    State state = State::New;
    const Node* origin = nullptr; ///< The declaration.
    GenericArguments arguments; ///< If the declaration is generic.
    bool isAbstract = false; ///< Whether this exists only to check generic code.
    bool isIdentity = false; ///< Whether its parameters stand for themselves.
    std::vector<TypeInfo*> interfaces; ///< Declared ones, and those they include.
    bool isVouched = false; ///< Declares `unsafe Sendable`, so its fields do not matter.
    State bases = State::New; ///< Whether `interfaces` is ready.
    State conformance = State::New; ///< Whether the methods were compared with them.
};

struct InterfaceInfo : TypeInfo
{
    const InterfaceDecl* declaration = nullptr;
    /// All methods, with those of the interfaces it includes in front.
    std::vector<Function*> slots;
};

/// The parameter of generic code as a type.
struct ParameterInfo : TypeInfo
{
    const GenericParameter* declaration = nullptr;
    const GenericArguments* scope = nullptr; ///< What its bounds may refer to.
};

/// The methods with which a type implements an interface. Null where a method
/// cannot be called through the interface.
struct MethodTable
{
    std::string name;
    const Type* type = nullptr;
    const InterfaceInfo* interface = nullptr;
    std::vector<const Function*> methods;
};

struct StructInfo : TypeInfo
{
    const StructDecl* declaration = nullptr;
    List<Field> fields;
    State defaults = State::New; ///< Whether `defaultValue` of the fields is ready.

    bool isUnion = false;
    bool isRef = false; ///< May hold borrowed pointers.
    bool isExtern = false; ///< Has the layout of C.
    bool isClass = false;
    bool isOpen = false; ///< A class that may be a base class.
    bool isUnfinished = false; ///< An abstract class, which has no objects of its own.
    StructInfo* base = nullptr; ///< Of a class. Its fields are the first in `fields`.
    size_t inheritedFields = 0;
    bool slotsDone = false;
    std::vector<Function*> slots; ///< The virtual methods, with those of the base class in front.
    bool isPacked = false; ///< Has no space between its fields.
    bool isPlaced = false; ///< Whether the size, alignment and offsets are known.
    uint64_t size = 0;
    uint64_t alignment = 1; ///< Before `isPlaced`, the lowest that it may be.

    // For structs and unions from C headers. A literal may leave out their
    // fields, which are then zero and null in `items`.
    bool isForeign = false;
    std::string nameInC{}; ///< With `struct` where C needs it. Empty if it has none.
    bool isOpaque = false; ///< Only declared, so nothing is known about it.
    std::map<std::string_view, std::string> hidden; ///< Unusable fields, and why.
    bool hidesPointer = false; ///< Whether one of those may be a pointer.
    bool hidesRawPointer = false; ///< Of C++: whether others may use what a private part leads to.
    bool isCpp = false; ///< From a C++ header. Its methods are looked for when they are needed.
    bool needsConstructor = false; ///< Whether C++ forbids to set its fields when it is made.
    bool endsVirtually = false; ///< Whether a pointer to it can own an object of a derived class.
    std::vector<StructInfo*> basesInCpp{}; ///< Those at the start of its objects.
};

struct Variant
{
    std::string_view name;
    List<const Type*> payload;
    const llvm::APSInt* value = nullptr; ///< What is stored, in the width of the tag.
    /// The enum that declared it and its place there. Differs from this enum
    /// only in a set of errors.
    const Type* origin = nullptr;
    uint32_t originIndex = 0;
    const VariantDecl* declaration = nullptr;
};

/// An enum of the program, or a set of errors: all variants of several enums,
/// which the compiler makes for functions that return `!T`.
struct EnumInfo : TypeInfo
{
    const EnumDecl* declaration = nullptr; ///< Null for a set.
    List<Variant> variants;
    const Type* tag = nullptr; ///< The integer type that tells the variants apart.
    bool hasPayload = false; ///< Whether any variant has data.
    List<const Type*> members; ///< The enums in a set.
};

/// An enum inside of another one that a pattern such as `.Group(.Circle(r))` looks at.
struct SwitchPart
{
    uint32_t around = 0; ///< What it is in: 0 for the subject, or the number of an earlier part, from 1 on.
    uint32_t variant = 0; ///< Which data of that it is.
    uint32_t index = 0;
    bool isBehindPointer = false; ///< Whether that data is a pointer to it.
    const Type* type = nullptr;
    const llvm::APSInt* tag = nullptr; ///< The value that it has to have.
};

/// Data of the matched variant that an arm of a `switch` gives a name to.
struct SwitchBinding
{
    Local* local = nullptr;
    uint32_t variant = 0;
    uint32_t index = 0;
    bool byPointer = false;
    uint32_t part = 0; ///< Where the variant is: 0 for the subject, or the number of a part, from 1 on.
};

struct SwitchCase
{
    const llvm::APSInt* low = nullptr; ///< For enums, the value of the tag.
    const llvm::APSInt* high = nullptr;
    Expr* text = nullptr; ///< Instead of numbers, when strings are compared.
    List<SwitchPart> parts{}; ///< What else has to match, from the outside to the inside.
};

struct SwitchBranch
{
    List<SwitchCase> cases; ///< Empty for `else`.
    List<SwitchBinding> bindings; ///< With names, there is only one case.
    /// A condition that has to hold as well. It sees the same data through `guardBindings`, which
    /// only read it: the names in `bindings` start after it. May be null.
    Expr* guard = nullptr;
    List<SwitchBinding> guardBindings;
    Expr* value = nullptr; ///< Null when `body` is set.
    Stmt* body = nullptr;
};

enum class ExprKind : uint8_t
{
    Error,
    // Constants
    Integer, ///< `integer`. Also Bool and Character.
    Float, ///< `real`
    Null, ///< An absent optional.
    String, ///< `text`, as a slice, or as a pointer for C.
    // Constants that only code makes that runs while compiling
    GlobalAddress, ///< The address of byte `index` of the global a
    Table, ///< The address of `table`, or of the methods of the class that `type` points to
    Bytes, ///< The bytes in `text`. In items, an offset is in front of each address among them.
    // Places: things that have an address
    Local, ///< `local`. For a parameter that belongs to the caller, what was passed.
    Global, ///< `global`
    Dereference, ///< *a
    Field, ///< a.fields[index]
    Element, ///< a[b], where a is an array place
    SliceElement, ///< a[b], where a is a slice
    Temporary, ///< The value of a, kept in `local` until the block around the statement ends.
    // Values
    Type, ///< `made`, as a value of the type `Type`
    Function, ///< `function`
    Closure, ///< `function`, together with the variables around it that it uses
    Address, ///< &a
    SliceOf, ///< a[b..c], where a is a slice. b and c may be null.
    ArraySlice, ///< The array place a as a slice.
    Length, ///< The length of slice a.
    Data, ///< The pointer of slice a.
    Unary, ///< `unary` a. Only Negate, Not and Complement.
    Binary, ///< a `binary` b, on operands of one type. Shifts may differ.
    And, ///< a && b
    Or, ///< a || b
    Convert, ///< a, changed as `conversion` says
    Call, ///< a(items...). An item for a parameter with `var` is a place.
    CallMethod, ///< The method `index` of the interface or class of the first item, which is a place
    Construct, ///< A new value, made by the constructor `function` with items
    New, ///< The value a, or the array a, in memory of its own. With `isChecked`, null if there is none.
    Struct, ///< items, one for each field. They run in the order of their ranges. Null for zero.
    Array, ///< items, one for each element
    Fill, ///< a, repeated for every element
    Coalesce, ///< a ?? b
    If, ///< if (a) b else c
    Jump, ///< `jump`, which never finishes
    Never, ///< a, which never finishes, where a value of another type is wanted
    Variant, ///< The variant `index` of an enum, with items as its data
    Is, ///< Whether the value of a is the case of the only one of `branches`, whose names count from then on
    NamedValue, ///< Whether the optional a has a value, which is then in `local`
    InRange, ///< Whether a is between b and c, which are computed once each, from left to right
    Switch, ///< Picks one of `branches` by the value of a
    Try, ///< The value of result a, or leaves the function with its error
    Catch, ///< The value of result a; or with its error in `local`, b or `body`
    VolatileRead, ///< *a, always and exactly once
    VolatileWrite, ///< *a = b, always and exactly once
    MoveOut, ///< The value at the raw pointer a, which is empty after that
    MoveInto, ///< Puts b into the empty memory at the raw pointer a
    Hash, ///< A number for the value in the place a, which is the same for equal values
    Destroy, ///< Runs the destructor of the value at the raw pointer a
    Panic, ///< Stops the program with the text a
    Uninitialized, ///< Memory as it happens to be
    Offset, ///< Pointer a, moved by b elements
    MakeSlice, ///< Pointer a and length b
    Unknown, ///< A constant that differs for each use of generic code. Never generated.
};

enum class Conversion : uint8_t
{
    Widen, ///< Number to a wider number that holds every value.
    Cast, ///< Checked conversion between numbers and characters.
    Truncate, ///< Keeps the low bits.
    Wrap, ///< T to ?T.
    Succeed, ///< T to !T.
    Reach, ///< *?T to ?*T: the address of what is in an optional.
    Unwrap, ///< ?T to T where the checker has proved that it is not null.
    Reinterpret, ///< The same bytes as another type of the same size.
    Implement, ///< *T to *I, with `table`.
    Upcast, ///< *Derived to *Base.
    Relax, ///< The same bits: *var T to *T, *T to *void, or []var T to []T.
    Lend, ///< An owned pointer or slice to a borrowed one.
};

struct Expr
{
    ExprKind kind = ExprKind::Error;
    const Type* type = nullptr;
    SourceRange range;
    Expr* a = nullptr;
    Expr* b = nullptr;
    Expr* c = nullptr;
    List<Expr*> items;

    union
    {
        const llvm::APSInt* integer = nullptr;
        const llvm::APFloat* real;
        Local* local;
        Global* global;
        Function* function;
        Stmt* jump;
        uint64_t index;
        const MethodTable* table;
        const Type* made;
    };

    List<SwitchBranch> branches; ///< Switch and Is
    bool byAddress = false; ///< Switch and Is: a is a place that bindings point into.
    Stmt* body = nullptr; ///< Catch
    std::string_view text;
    UnaryOperator unary = UnaryOperator::Negate;
    BinaryOperator binary = BinaryOperator::Add;
    Conversion conversion = Conversion::Widen;
    bool inUnsafe = false;
    bool isChecked = false; ///< New
    bool isInclusive = false; ///< InRange
    /// A literal, or arithmetic on literals, that has not got its type yet.
    /// Only the checker sees these.
    bool isUntyped = false;
    /// The type of a literal from C where the code does not ask for another.
    const Type* natural = nullptr;
};

enum class StmtKind : uint8_t
{
    Block, ///< statements
    Group, ///< statements, whose variables belong to the block around them
    Local, ///< `local` = value
    Assign, ///< target = value, or target `binary`= value when compound
    Expr, ///< value, with its result unused
    Discard, ///< The destructor of `this` does not run.
    If, ///< if (value) body else elseBody
    While, ///< while (value) body
    ForRange, ///< for (local in value..end) body
    ForEach, ///< for (index, local in value) body, where value is a slice
    Return, ///< return value
    Fail, ///< Leaves the function with the error `value`.
    Break, ///< Leaves `loop`
    Continue, ///< Goes on with `loop`
    Unpack, ///< Names the data in the `is` of value until the block around it ends, or runs elseBody, which leaves.
    Defer, ///< Runs body when the block ends, or only after an error
    Asm, ///< `code` of the processor, with `operands`
};

/// What inline assembly reads, writes or changes.
struct AssemblyOperand
{
    AsmOperand::Kind kind = AsmOperand::Kind::In;
    std::string_view place; ///< A register, "reg" for any, or "memory".
    Expr* value = nullptr; ///< A place, except for In. Null for Clobber.
};

/// The bit-field that this place is, or null.
inline const Field* bitFieldOf(const Expr* place)
{
    if (place->kind != ExprKind::Field || !place->a->type->is(TypeKind::Struct))
    {
        return nullptr;
    }
    const Field& field = place->a->type->structure->fields[place->index];
    return field.bitCount != 0 ? &field : nullptr;
}

/// Whether a bit-field can hold a number.
inline bool fitsBits(const llvm::APSInt& value, const Field& field)
{
    return field.type->isSigned ? value.getSignificantBits() <= field.bitCount
                                : !value.isNegative() && value.getActiveBits() <= field.bitCount;
}

/// `{1}` or `{1:w}` in inline assembly.
struct AssemblyReference
{
    size_t operand = 0;
    char modifier = 0; ///< The letter after the ':', or 0.
    size_t length = 0; ///< Of the whole text.
};

/// Reads one that starts at a '{'. Other braces belong to the assembly.
inline std::optional<AssemblyReference> readReference(std::string_view text, size_t start)
{
    AssemblyReference result;
    size_t at = start + 1;
    for (; at < text.size() && text[at] >= '0' && text[at] <= '9' && at < start + 4; ++at)
    {
        result.operand = result.operand * 10 + static_cast<size_t>(text[at] - '0');
    }
    if (at == start + 1)
    {
        return std::nullopt;
    }
    if (at + 1 < text.size() && text[at] == ':' && text[at + 1] >= 'a' && text[at + 1] <= 'z')
    {
        result.modifier = text[at + 1];
        at += 2;
    }
    if (at >= text.size() || text[at] != '}')
    {
        return std::nullopt;
    }
    result.length = at + 1 - start;
    return result;
}

struct Stmt
{
    StmtKind kind = StmtKind::Block;
    SourceRange range;
    List<Stmt*> statements;
    Local* local = nullptr;
    Local* index = nullptr; ///< ForEach. May be null.
    Expr* target = nullptr;
    Expr* value = nullptr;
    Expr* end = nullptr; ///< ForRange.
    Expr* step = nullptr; ///< ForRange and ForEach: above 0, or null for 1.
    Expr* keys = nullptr; ///< ForEach over a map: a slice, and `index` is an element of it. Else null.
    Stmt* body = nullptr;
    Stmt* elseBody = nullptr;
    Stmt* loop = nullptr; ///< Break and Continue.
    std::string_view code; ///< Asm.
    List<AssemblyOperand> operands;
    BinaryOperator binary = BinaryOperator::Add;
    bool isCompound = false;
    bool isInclusive = false; ///< ForRange.
    bool isReversed = false; ///< ForRange and ForEach: the last one comes first.
    bool onErrorOnly = false; ///< Defer.
    bool isAlias = false; ///< ForEach: `local` is another name for the element.
    bool byPointer = false; ///< ForEach: `local` is a pointer to the element.
    bool inUnsafe = false;
};

/// What the result of a function may point into: a parameter, or `this` with
/// the number -1.
struct ResultSource
{
    int parameter = 0;
    /// Whether that is the memory of the parameter itself, and not only what the
    /// parameter points to.
    bool isPlace = true;

    bool operator==(const ResultSource&) const = default;
};

struct Function
{
    std::string_view name;
    Module* module = nullptr;
    const SourceFile* file = nullptr; ///< Where all ranges in the body are.
    Access access = Access::File;
    std::string linkName;
    const FunctionDecl* declaration = nullptr;
    TypeInfo* owner = nullptr;
    FunctionKind kind = FunctionKind::Plain;
    /// What `this` stands for. Null for functions without it. A constructor
    /// starts with nothing in it.
    Local* self = nullptr;
    bool isStatic = false;
    bool isVirtual = false; ///< Also when it overrides another one.
    bool isPure = false; ///< An abstract method, which has no body.
    size_t slot = 0; ///< Of a virtual method.
    const Type* made = nullptr; ///< The class of C++ whose object it makes in memory that it is given.
    Function* changer = nullptr; ///< The same method for an object that is changed through its result.
    /// Null while the errors of a function that returns `!T` are not known.
    const Type* result = nullptr;
    const Type* success = nullptr; ///< `result` without its errors.
    bool isFallible = false;
    bool infersErrors = false;
    std::vector<const Type*> errors; ///< Enums found so far, if they are inferred.
    State signature = State::New;
    State check = State::New; ///< Of the body.
    std::vector<Local*> parameters;
    bool isExtension = false; ///< Its first parameter has `this`, so it can be called like a method.
    bool isTest = false;
    const Function* outer = nullptr; ///< Of a short function: the one that it is in. May be null.
    std::vector<Local*> captures; ///< Of a short function: the variables around it that it uses.
    bool ownsCaptures = false;
    std::vector<ResultSource> sources;
    std::vector<Expr*> defaults; ///< One for each parameter. May be null.
    const Type* type = nullptr;
    GenericArguments arguments;
    bool isTemplate = false; ///< Has parameters that are not filled in.
    bool isAbstract = false; ///< Exists only to check generic code.
    bool isIdentity = false; ///< Its own parameters stand for themselves.
    bool isRequirement = false; ///< A method of an interface.
    bool isExtern = false;
    bool isGenerated = false; ///< The compiler has written its code, which may use every field.
    bool isBridge = false; ///< Clang makes it, to help with a function of C.
    bool isVariadic = false;
    bool isResultOptional = false; ///< Whether a call may ignore the result, as most of C does.
    bool isUnsafe = false;
    bool isExported = false;
    bool isUsed = false; ///< Whether anything calls it or takes its address.
    Expr* delegation = nullptr; ///< Of a constructor: what it runs first. May be null.
    Stmt* body = nullptr; ///< Null when defined elsewhere.
    uint64_t stepLimit = 0; ///< How much work it may do while compiling. 0 for the usual limit.
    bool isUncertain = false; ///< Whether parts of its body depend on parameters without a value.
    bool isBroken = false; ///< Whether an error was found in the body.
    bool isNaked = false; ///< Has only assembly, and nothing around it.
    std::string section; ///< Where its code goes. Empty for the usual place.
};

/// What a program is built for, by the names that `target` uses.
struct TargetNames
{
    bool hasSystem() const { return operatingSystem != "None"; }

    std::string operatingSystem = "Linux";
    std::string architecture = "X64";
    std::string optimization = "None";
    bool checksOverflow = true;
    bool isAndroid = false;
    bool isProgram = true;
    bool isThumb = false; ///< Whether an ARM32 uses its short instructions.
    bool hasFloat128InC = true; ///< Whether a type of C has as many bits.
};

/// Everything that code generation needs from all modules.
struct Program
{
    const SourceFile* file = nullptr; ///< The first one.
    TargetNames target;
    /// The functions of Windows that are called in a way of their own. Only for x86 with 32 bits.
    std::set<std::string, std::less<>> windowsNames;
    /// Where the stack of the checker starts, and how much of it may be used.
    uintptr_t stackStart = 0;
    uintptr_t stackSize = 0;
    TypeTable types;
    Arena arena;
    std::deque<llvm::APSInt> integers;
    std::deque<llvm::APFloat> reals;
    std::deque<std::string> texts;
    std::deque<Function> functions;
    std::deque<Global> globals;
    std::deque<StructInfo> structs;
    std::deque<EnumInfo> enums;
    std::deque<InterfaceInfo> interfaces;
    std::deque<ParameterInfo> parameters;
    std::deque<GenericArguments> scopes;
    std::deque<MethodTable> tables;
    Function* main = nullptr; ///< May be null.
    Function* trapHandler = nullptr; ///< May be null.
    std::vector<Function*> tests;
    Function* startTest = nullptr; ///< In `std.testing`. Null if there are no tests.
    Function* endTest = nullptr;
    std::string project; ///< What `std.projects` wrote about the value in a project file.

    /// A function of the core that the compiler itself calls.
    const Function& coreFunction(std::string_view name) const;
    const Global& coreGlobal(std::string_view name) const;
};

} // namespace tempra
