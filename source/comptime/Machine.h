#pragma once

#include "comptime/Interpreter.h"
#include "comptime/Memory.h"
#include "middle/Properties.h"

#include <llvm/ADT/APFloat.h>
#include <llvm/ADT/APSInt.h>

#include <span>
#include <string_view>

namespace tempra
{

/// Runs graphs. Every variable has its place in the memory of the machine, with
/// the same bytes that it has in the finished program.
class Machine
{
public:
    explicit Machine(ComptimeSetup& setup);

    /// Runs a function without parameters.
    Evaluation run(Function& function, bool wantsValue, bool mayOwn);

private:
    using APInt = llvm::APInt;
    using APSInt = llvm::APSInt;
    using APFloat = llvm::APFloat;

    ComptimeSetup& setup;
    Program& program;
    Properties properties;
    const uint64_t addressSize; ///< In bytes.
    Memory memory;
    Evaluation outcome;
    uint64_t steps = 0;
    uint64_t stepLimit;

    // ---- where it stops (Machine.cpp)
    /// Thrown when the code cannot go on. The reason is in `outcome`.
    struct Stop
    {
    };

    [[noreturn]] void stop(Evaluation::Status status);
    [[noreturn]] void fail(std::string problem);
    void require(bool isGood, std::string_view problem);
    /// Counts work.
    void step(uint64_t count = 1);
    /// Memory that code uses. Fails if it is not there.
    uint8_t* at(Address address, uint64_t size, bool isWritten);

    // ---- types (Machine.cpp)
    Layout layoutOf(const Type* type);

    uint64_t sizeOf(const Type* type) { return layoutOf(type).size; }

    /// The type of the number in an enum without data, and otherwise the type itself.
    static const Type* plain(const Type* type);
    /// The class of the object at an address.
    const StructInfo& classOf(Address object);

    // ---- calls (Machine.cpp)
    /// A part of memory with a value of a type.
    struct Spot
    {
        Address address = 0;
        const Type* type = nullptr;
        bool isRun = false; ///< Several values in a row, after a slice was followed.
        uint64_t length = 0; ///< How many of them.
        const Field* bits = nullptr; ///< Only these bits.
    };

    struct Frame
    {
        const Code* code = nullptr;
        Address base = 0;
        Address object = 0; ///< What a constructor makes.
        uint32_t block = 0;
        size_t action = 0;
        SourceRange here;
        Spot result; ///< Where the caller wants it.
        Address released = 0; ///< Memory that ends together with the call.
    };

    std::vector<Frame> frames;
    std::map<std::pair<GlueKind, const Type*>, Code> glues;
    std::deque<std::unique_ptr<Graph>> glueGraphs;

    const Code& codeOf(const Function& function);
    const Code& glueOf(GlueKind kind, const Type* type);
    Code place(const Graph& graph);
    void runAll();
    /// Something that is passed on: a value in memory, or an address.
    struct Argument
    {
        Spot from{};
        Address address = 0;
    };

    void enter(const Code& code, const std::vector<Argument>& arguments, const Spot& result, Address released = 0);
    void call(const Function& function, std::vector<Argument> arguments, const Spot& result, Address released = 0);
    /// Runs a function that the interpreter knows itself. Returns false if this is not one.
    bool callKnown(const Function& function, const std::vector<Argument>& arguments, const Spot& result);
    uint64_t word(const Argument& argument);
    double real(const Argument& argument);
    Address allocate(uint64_t size, uint64_t alignment);
    /// Memory for something that the program has already.
    Address create(const Layout& layout);
    void release(Address address);

    // ---- steps (MachineSteps.cpp)
    Spot spotOf(uint32_t variable);
    Spot spotOf(const Place& place);
    Spot spotOf(const Operand& operand);
    Spot next(const Spot& base, const Step& step);
    Spot elementOf(const Spot& base, uint64_t index, const Type* type);
    uint64_t position(const APSInt& index, uint64_t length, std::string_view problem);
    /// The bytes at a spot. Bits are put into `scratch` first.
    const uint8_t* look(const Spot& spot, std::vector<uint8_t>& scratch);
    void put(const Spot& spot, const uint8_t* bytes);
    void copy(const Spot& to, const Spot& from);
    uint64_t wordAt(Address address);
    void putWord(Address address, uint64_t value);
    /// Writes an address or a length to a place in the memory of the compiler.
    void storeWord(uint8_t* to, uint64_t value);
    void putPair(const Spot& to, uint64_t first, uint64_t second);
    void putNumber(const Spot& to, const APInt& number);
    void putBool(const Spot& to, bool value);
    bool readBool(Address address);
    APSInt numberIn(const Operand& operand);
    std::string textIn(const Operand& operand);

    void act(const Action& action);
    void leave(const Exit& exit);
    void drop(const Action& action);
    /// Ends the object at an address, whose type is known exactly.
    void dropExactly(const Type* type, Address object, Address released);
    void callFrom(const Action& action);
    void assign(const Spot& to, const Value& value);
    void fail(const Spot& to, const Value& value);
    void convert(const Spot& to, const Value& value);
    void allocateFor(const Spot& to, const Value& value);
    void slice(const Spot& to, const Value& value);

    // ---- numbers (MachineNumbers.cpp)
    unsigned bitsOf(const Type* type) const;
    APSInt loadNumber(const uint8_t* from, const Type* type) const;
    void storeNumber(uint8_t* to, const APInt& number, const Type* type);
    APFloat loadReal(const uint8_t* from, const Type* type);
    void storeReal(uint8_t* to, const APFloat& number, const Type* type);
    void unary(const Spot& to, const Value& value);
    void binary(const Spot& to, const Value& value);
    static bool isOrdered(BinaryOperator op, const APSInt& left, const APSInt& right);
    static bool isOrdered(BinaryOperator op, const APFloat& left, const APFloat& right);
    APSInt calculate(BinaryOperator op, const Type* type, const Type* whole, const APSInt& left, const APSInt& right);
    static APFloat calculate(BinaryOperator op, const Type* type, APFloat left, const APFloat& right);
    void convertNumbers(const Spot& to, const Value& value);
    void convertNumber(uint8_t* to, const uint8_t* from, const Type* target, const Type* source, const Value& value);

    // ---- constants (MachineConstants.cpp)
    std::unordered_map<const Expr*, Address> constants;
    std::unordered_map<const Type*, Address> zeros;
    std::unordered_map<const Global*, Address> globals;
    std::map<std::string_view, Address> texts;

    /// Memory with the value of a constant.
    Address addressOf(const Expr& constant);
    Address zeroOf(const Type* type);
    Address addressOf(const Global& global);
    Address addressOfText(std::string_view text);
    Address addressOfPlace(const Expr& place);
    void writeConstant(const Expr& expr, uint8_t* to);

    bool mayOwn = false;
    const Type* wanted = nullptr; ///< The type of the whole result.
    std::map<Address, const Global*> kept; ///< Memory that is in the program now.
    SourceRange range; ///< Of the whole expression.

    Expr* make(ExprKind kind, const Type* type);
    Expr* numberExpr(const APSInt& number, const Type* type);
    Expr* sizeExpr(uint64_t number);
    /// Turns what is in memory into a constant of the program.
    Expr* toExpr(Address from, const Type* type);
    Expr* structExpr(Address from, const Type* type);
    Expr* enumExpr(Address from, const Type* type);
    Expr* rowExpr(Address from, const Type* type);
    Expr* sliceExpr(Address from, const Type* type);
    Expr* functionExpr(Address from, const Type* type);
    /// The bytes as they are, with the addresses among them.
    Expr* bytesExpr(Address from, uint64_t size, const Type* type);
    /// The address of something that is in the program, or gets there. It
    /// points to `length` elements.
    Expr* pointerExpr(Address address, const Type* type, uint64_t length);
    Expr* globalExpr(const Global& global, uint64_t offset, const Type* type);
    const Global* keep(Address start, const Object& object);
    Global& newGlobal(const Type* type, uint64_t alignment);
};

} // namespace tempra
