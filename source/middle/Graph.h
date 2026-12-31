#pragma once

#include "semantic/Ir.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tempra
{

// A function as a graph of blocks. Every step is written out: temporary values,
// the end of every variable, and what happens on each way out. The rules about
// memory are checked on this form, and both machine code and the interpreter
// start from it.

constexpr uint32_t None = UINT32_MAX;

/// Something in the graph that has memory of its own.
struct Variable
{
    std::string name{}; ///< Empty for a temporary value.
    const Type* type = nullptr;
    SourceRange range;
    SourceRange scope{}; ///< Where a debugger shows it. Empty for a parameter.
    bool isMutable = false;
    bool isLate = false; ///< Declared without a value.
    bool isParameter = false;
    /// The caller provides the memory. For `this` of a constructor.
    bool isPlaceOfCaller = false;
    /// Holds the address of what the code calls by this name.
    bool isAddress = false;
    /// The variable of the program, if there is one.
    const Local* local = nullptr;
};

enum class StepKind : uint8_t
{
    Follow, ///< What a pointer or a slice points to.
    Field, ///< `index`
    Element, ///< The number `index`
    Index, ///< The number in the variable `index`
    Data, ///< Value `index` of the data of `variant`
    Some, ///< The value in an optional
    Success, ///< The value of a result
    Failure, ///< The error of a result
    Base, ///< An object as one of its base class
};

struct Step
{
    StepKind kind = StepKind::Follow;
    uint32_t index = 0;
    uint32_t variant = 0;
    const Type* type = nullptr; ///< Of what the step leads to. For Follow on a slice, that is its element.

    bool operator==(const Step&) const = default;
};

/// A variable or a global, and the way from there to a part of it.
struct Place
{
    uint32_t variable = None;
    const Global* global = nullptr;
    std::vector<Step> steps;

    bool operator==(const Place&) const = default;
};

struct Operand
{
    enum class Kind : uint8_t
    {
        Constant,
        Copy,
        Move,
    };
    Kind kind = Kind::Constant;
    const Expr* constant = nullptr;
    Place place;
    const Type* type = nullptr;
    bool isUnchecked = false; ///< Move: the program says that this is right, in `unsafe`.
};

enum class ValueKind : uint8_t
{
    Use, ///< operands[0]
    AddressOf, ///< The address of `place`. A slice if `type` is one and the place is an array.
    Reborrow, ///< The reference in `place`, lent to someone else.
    Unary, ///< `unary` operands[0]
    Binary, ///< operands[0] `binary` operands[1]
    Convert, ///< operands[0], changed as `conversion` says
    Fail, ///< A result with the error operands[0]
    Struct, ///< One operand for each field
    Array, ///< One operand for each element
    Fill, ///< operands[0] for each element
    Variant, ///< The variant `index` with operands as its data
    Closure, ///< The code of `function` with the variables in `place`, or with a copy of operands[0] on the heap
    Slice, ///< operands[0], from operands[1] on, and up to operands[2] if there are three
    Length, ///< Of the slice in `place`
    Data, ///< The address in the slice in `place`
    Tag, ///< Which variant `place` has, as the number of its type
    IsPresent, ///< Whether the optional in `place` has a value
    IsFailure, ///< Whether the result in `place` is an error
    Offset, ///< operands[0], moved by operands[1] elements
    MakeSlice, ///< operands[0] with the length operands[1]
    SameElements, ///< Whether the elements of the slices operands[0] and operands[1], which have the same length, have the same bytes
    Allocate, ///< An owned pointer to memory without a value, or a slice of operands[0] elements. With `isChecked`, null if there is none.
    VolatileRead, ///< What operands[0] points to
    Uninitialized,
};

struct Value
{
    ValueKind kind = ValueKind::Use;
    const Type* type = nullptr;
    std::vector<Operand> operands;
    Place place;
    bool isMutable = false; ///< AddressOf and Reborrow
    bool isChecked = false; ///< Allocate
    bool isForMaking = false; ///< AddressOf: something will make a value there.
    UnaryOperator unary = UnaryOperator::Negate;
    BinaryOperator binary = BinaryOperator::Add;
    Conversion conversion = Conversion::Widen;
    const MethodTable* table = nullptr;
    const Function* function = nullptr;
    uint32_t index = 0;
};

enum class CallKind : uint8_t
{
    Direct, ///< `function`
    Pointer, ///< The function in `callee`
    Interface, ///< Method `slot` of the interface pointer arguments[0]
    Virtual, ///< Method `slot` of the class of arguments[0]
    Glue, ///< The function `glue` that the compiler makes for `type`
};

/// Functions that the compiler makes for types.
enum class GlueKind : uint8_t
{
    Drop, ///< Ends a value: void(*var T)
    Equal, ///< bool(*T, *T)
    Hash, ///< uint64(*T)
};

struct Call
{
    CallKind kind = CallKind::Direct;
    const Function* function = nullptr; ///< For methods of interfaces and classes, the one that was named.
    GlueKind glue = GlueKind::Drop;
    const Type* type = nullptr;
    size_t slot = 0;
    Operand callee;
    std::vector<Operand> arguments; ///< With `this` first.
    /// Which arguments the result may point into, by their number here.
    std::vector<ResultSource> sources;
    bool isConstruction = false; ///< arguments[0] is the address of the new object, which has no value yet.
};

enum class ActionKind : uint8_t
{
    Assign, ///< place = value. What was there before does not end here.
    Call, ///< place = call. There is no place if it gives nothing.
    Begin, ///< The memory of `place` comes into use.
    End, ///< The memory of `place` is not used any more.
    Drop, ///< Ends the value in `place`, if it has one.
    Forget, ///< There is no value in `place` any more.
    Initialize, ///< There is a value in `place` from here on.
    Require, ///< `place` must have its whole value here.
    Disarm, ///< The destructor of `place` will not run.
    SetClass, ///< The object in `place` is one of its type from here on.
    VolatileWrite, ///< Writes operands[1] to where operands[0] points
    Assembly, ///< `assembly`, with operands for what goes in and places for what comes out
    ReleaseMemory, ///< Frees the memory of the owned pointer in `place`, but not what is in it.
};

struct Action
{
    ActionKind kind = ActionKind::Assign;
    SourceRange range;
    Place place;
    Value value;
    std::vector<Call> call; ///< One, if this is a Call.
    std::vector<Operand> operands;
    std::vector<Place> places;
    const Stmt* assembly = nullptr;
    /// Drop: does not depend on what is known about the place, because the
    /// program says so or the compiler has found it out.
    bool isCertain = false;
    bool isLast = false; ///< Drop: the variable itself ends as well.
};

enum class ExitKind : uint8_t
{
    Goto, ///< targets[0]
    Branch, ///< targets[0] if the operand is true, or else targets[1]
    Switch, ///< The target with the number of the operand, or else the last one
    Return,
    Unreachable,
    Panic, ///< Stops the program with the text in the operand
};

struct Exit
{
    ExitKind kind = ExitKind::Unreachable;
    SourceRange range;
    Operand operand;
    std::vector<llvm::APSInt> numbers; ///< Switch: one for each target but the last
    std::vector<uint32_t> targets;
};

struct GraphBlock
{
    std::vector<Action> actions;
    Exit exit;
};

struct Graph
{
    const Function* function = nullptr; ///< Null for glue.
    std::string name;
    std::vector<Variable> variables; ///< The first one is the result.
    std::vector<uint32_t> parameters; ///< With `this` first, or the variables that a short function uses.
    std::vector<GraphBlock> blocks; ///< It starts in the first one.
    std::vector<bool> changedCaptures; ///< Which of the captures the short function changes.
    const Type* captures = nullptr; ///< A struct with the variables that a short function uses.
    bool ownsCaptures = false;
    /// Whether the short function may put something that one of the variables from outside points
    /// to into another one of them. Known once its loans are checked.
    bool mixesCaptures = false;
};

const Type* typeOf(const Graph& graph, const Place& place);

/// The graph as text, for tests and for debugging.
std::string dump(const Graph& graph);

} // namespace tempra
