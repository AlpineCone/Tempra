#pragma once

#include "backend/CodeGenerator.h"
#include "backend/Target.h"
#include "c/Calls.h"
#include "c/Headers.h"
#include "middle/Analyze.h"
#include "middle/Glue.h"
#include "middle/Graph.h"
#include "semantic/Layout.h"

#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace tempra
{

using llvm::APFloat;
using llvm::APInt;
using llvm::APSInt;
using llvm::BasicBlock;

/// Whether a value can change while others only look at it, or whether this is
/// not known.
bool mayChangeQuietly(const Type* type);

/// Two numbers that say more about a mistake, such as the index and the length.
struct TrapNumbers
{
    std::string_view firstName;
    llvm::Value* first = nullptr;
    bool isSigned = false;
    std::string_view secondName;
    llvm::Value* second = nullptr;
};

/// Turns graphs into code of LLVM. All variables have memory, and the steps of
/// a graph read and write it. LLVM puts them into registers when it optimizes.
///
/// Numbers, references and vectors are values of LLVM. Everything else stays in
/// memory, laid out by `Layouts`, and the code only knows its address.
class Generator
{
public:
    Generator(Program& program, Middle& middle, llvm::LLVMContext& context, llvm::TargetMachine& target, const TargetOptions& options);

    std::unique_ptr<llvm::Module> run();

    const CallWriter& neededCalls() const { return calls; }

    /// The functions that Clang made for calls to and from C become part of the program.
    void addBridges(llvm::Module& whole, std::unique_ptr<llvm::Module> bridges);

    Homes homes; ///< Of what has code or a value here. What Clang made is not in it.
    std::string problem; ///< What the program needs and this compiler cannot do yet.

private:
    using Code = llvm::Value;

    Program& program;
    Middle& middle;
    llvm::LLVMContext& context;
    TargetOptions options;
    std::unique_ptr<llvm::Module> module;
    llvm::IRBuilder<> builder;
    llvm::DataLayout layout;
    llvm::DIBuilder debug;
    Layouts layouts{program.types};

    llvm::PointerType* pointerType;
    llvm::IntegerType* sizeType;
    llvm::StructType* sliceType; ///< An address and a length.
    llvm::StructType* pairType; ///< Two addresses: of a value and its methods, or of code and its variables.

    // ---- types (Generator.cpp)

    /// Whether code only knows the address of values of this type.
    static bool isInMemory(const Type* type);

    static bool isNothing(const Type* type) { return type->is(TypeKind::Void) || type->is(TypeKind::Never); }

    /// What stands for a type that is not in memory: the number of a plain enum
    /// and the reference in an optional.
    static const Type* plain(const Type* type);
    llvm::Type* lower(const Type* type);
    /// The same type with whole bytes, as it is stored.
    llvm::Type* stored(const Type* type);

    uint64_t sizeOf(const Type* type) { return layouts.of(type).size; }

    llvm::Align alignmentOf(const Type* type) { return llvm::Align(layouts.of(type).alignment); }

    llvm::ConstantInt* size(uint64_t value) { return llvm::ConstantInt::get(sizeType, value); }

    static llvm::Type* withLanes(llvm::Type* type, const Code* value);

    // ---- functions (Generator.cpp)

    // A function gets the address for a large result first, then its variables or
    // `this`, and then the arguments. Small values that live in memory travel as
    // numbers.

    // C has rules of its own for structs. Only Clang knows them all, so such calls
    // go through functions that it makes. Those get the addresses of the values.

    /// How a value goes to a function or comes back. Null if by its address.
    llvm::Type* carrier(const Type* type, bool isInC = false);

    /// The float32 or float64 that a value has any number of and nothing else, not
    /// even space between them. Null for all other types.
    const Type* onlyFloat(const Type* type);

    bool isIndirect(const Type* type, bool isInC = false) { return !isNothing(type) && carrier(type, isInC) == nullptr; }

    struct Signature
    {
        const Type* result = nullptr;
        std::vector<const Type*> parameters; ///< Null for an address.
        bool isVariadic = false;
        bool isInC = false;
        bool isOfWindows = false; ///< See Type.
    };

    Signature signatureOf(const Function& function);
    Signature signatureOf(const Type* function);
    llvm::FunctionType* lower(const Signature& signature);
    /// `extra` is the number of arguments in front of the ones in the signature.
    llvm::AttributeList attributesInC(const Signature& signature, unsigned extra);
    std::optional<llvm::Attribute::AttrKind> extension(const Type* type) const;

    std::unordered_map<const Function*, llvm::Function*> functions;
    std::vector<const Function*> pendingFunctions; ///< The ones whose bodies are still to be made.
    std::unordered_map<const Function*, llvm::Function*> thunks;
    std::unordered_map<const Function*, llvm::Function*> unpackers;
    std::map<std::pair<GlueKind, const Type*>, llvm::Function*> glues;
    std::vector<std::pair<const Graph*, llvm::Function*>> pendingGlues;
    std::deque<std::unique_ptr<Graph>> glueGraphs;
    CallWriter calls{[this](const Type* type) { return sizeOf(type); }}; ///< The functions that Clang has to make.
    std::map<std::tuple<const Type*, bool, std::vector<const Type*>>, std::string> callers;
    std::map<const Function*, llvm::Function*> doorsForWindows;
    std::map<const Function*, llvm::Function*> doors; ///< Where C enters functions that need help.
    std::vector<llvm::GlobalValue*> placed; ///< What has a section of its own.

    std::set<std::string> namesForClang;

    std::unordered_map<const Type*, uint64_t> meanings;

    uint64_t meaningOf(const Type* type);
    std::string suffixFor(const Type* type);
    std::string suffixFor(const Function& function);
    std::string nameForClang(std::string_view kind, std::string_view meaning);
    llvm::Function* codeOf(const Function& function);
    llvm::Function* declare(const Function& function);
    /// What C knows as this function.
    llvm::Function* addressOf(const Function& function);
    /// A function that calls one of C. It gets its address first.
    llvm::FunctionCallee callerOf(const Type* function, const Signature& signature, const std::vector<const Type*>& more);
    void giveOut(llvm::GlobalValue& made, Access access) const;
    void addPromises(llvm::Function& made, const Function& function);
    /// For a function without variables that is used as a value: ignores them.
    llvm::Function* thunkOf(const Function& function);
    llvm::Function* glueOf(GlueKind kind, const Type* type);
    /// A function of the core library that the compiler calls.
    llvm::Function* coreFunction(std::string_view name);
    llvm::Function* makeInternal(llvm::FunctionType* type, const std::string& name);
    void prepare(llvm::Function& function);
    void defineNaked(const Function& function);
    /// Makes an instruction out of a function of `std.atomics`. Returns false for all others.
    bool defineAtomic(const Function& function);
    void defineStart();
    void runTests();
    void printFailure(const Type* type, Code* result, std::string_view before, BasicBlock* ended);
    void print(std::string_view message);
    llvm::FunctionCallee writeFunction();

    // ---- tables (Generator.cpp)

    // The table of a class or for an interface starts with two functions for the
    // end of an object. After that come the methods.
    static constexpr unsigned endSlot = 0; ///< Ends an object and releases its memory.
    static constexpr unsigned dropSlot = 1; ///< Only ends the object.
    static constexpr unsigned methodSlots = 2;

    std::unordered_map<const MethodTable*, llvm::GlobalVariable*> tables;
    std::unordered_map<const StructInfo*, llvm::GlobalVariable*> classTables;
    std::map<std::pair<unsigned, const Type*>, llvm::Function*> enders;

    llvm::GlobalVariable* tableOf(const MethodTable& table);
    llvm::GlobalVariable* tableOf(const StructInfo& info);
    llvm::GlobalVariable* makeTable(const std::string& name, const Type* type, const std::vector<llvm::Constant*>& methods);
    /// For the first two slots. An object may know better what it is.
    llvm::Function* enderOf(unsigned slot, const Type* type);
    /// A method that takes over `this`, called with an object on the heap.
    llvm::Function* unpackerOf(const Function& method);
    /// Ends the variables of an owned short function, and releases their memory.
    llvm::Function* closureEnder(const Type* captures);
    Code* fromTable(Code* table, size_t slot);

    /// A call of a method that is looked up in the table of an object.
    struct OpenCall
    {
        llvm::CallInst* code;
        const Function* method;
        size_t slot;
    };

    std::vector<std::pair<const TypeInfo*, llvm::GlobalVariable*>> madeTables; ///< Of classes, or for interfaces.
    std::vector<OpenCall> openCalls;

    /// Where only one or two methods can be meant, their address is compared
    /// first. Then they are called directly, and LLVM can put their code there.
    void guessCalls();

    // ---- constants (GeneratorConstants.cpp)
    struct Part
    {
        uint64_t offset = 0;
        llvm::Constant* value = nullptr;
    };

    std::map<std::string, llvm::GlobalVariable*, std::less<>> strings;
    std::unordered_map<const Global*, llvm::GlobalVariable*> globals;
    std::map<llvm::Constant*, llvm::GlobalVariable*> constantPlaces;

    llvm::GlobalVariable* text(std::string_view bytes);
    llvm::Constant* textSlice(std::string_view bytes);
    /// Constants at given places in `size` bytes.
    llvm::Constant* compose(std::vector<Part> parts, uint64_t size);
    /// A constant that is not in memory.
    llvm::Constant* constant(const Expr& expr);
    /// The bytes of any constant.
    llvm::Constant* bytesOf(const Expr& expr);
    llvm::Constant* structBytes(const Expr& expr);
    llvm::Constant* storedConstant(llvm::Constant* value, const Type* type);
    llvm::Constant* constantAddress(const Expr& place);
    llvm::GlobalVariable* placeOf(llvm::Constant* bytes, llvm::Align alignment);
    llvm::GlobalVariable* globalOf(const Global& global);
    /// A function that Windows can call in its own way, and that calls this one.
    llvm::Function* doorForWindows(const Function& function);
    llvm::Constant* functionValue(const Function& function, const Type* type);

    // ---- one function (GeneratorSteps.cpp)
    llvm::Function* code = nullptr;
    const Graph* graph = nullptr;
    const SourceFile* file = nullptr; ///< Null in code that the compiler made.
    std::vector<Code*> places; ///< Of the variables.
    std::vector<BasicBlock*> blocks;
    llvm::Instruction* allocations = nullptr; ///< New variables go in front of it.
    SourceRange here;

    /// A place in memory.
    struct Spot
    {
        Code* address = nullptr;
        const Type* type = nullptr;
        llvm::Align alignment{};
        const Field* bits = nullptr; ///< Set if this is a bit-field in the struct at the address.
        Code* length = nullptr; ///< Set if these are the elements of a slice.
    };

    /// Writes a short function in between.
    class Aside
    {
    public:
        Aside(Generator& generator, llvm::Function& function) : guard(generator.builder)
        {
            generator.builder.SetInsertPoint(BasicBlock::Create(generator.context, "entry", &function));
            generator.builder.SetCurrentDebugLocation({});
        }

    private:
        llvm::IRBuilderBase::InsertPointGuard guard;
    };

    void begin(llvm::Function& function);
    void finishFunction();
    void define(const Graph& made, llvm::Function& function);
    void makeVariables();

    BasicBlock* block(const char* name) { return BasicBlock::Create(context, name, code); }

    Code* allocate(uint64_t bytes, llvm::Align alignment, const llvm::Twine& name = "");
    Spot slotFor(const Type* type);
    Code* moved(Code* address, uint64_t offset);

    Spot spotOf(const Place& place);
    Spot spotOf(uint32_t variable);
    Spot at(Spot base, uint64_t offset, const Type* type);
    Spot next(const Spot& base, const Step& step);
    Spot elementOf(const Spot& base, Code* index, const Type* type);
    Code* load(const Spot& from);
    void store(Code* value, const Spot& to);
    void copy(const Spot& to, const Spot& from);
    Code* loadBits(const Spot& from);
    void storeBits(Code* value, const Spot& to);
    void clear(const Spot& place);

    /// An operand that is not in memory.
    Code* read(const Operand& operand);
    /// Where an operand is, which must not be written to.
    Spot spotOf(const Operand& operand);
    void write(const Operand& operand, const Spot& to);

    void act(const Action& action);
    void assign(const Spot& to, const Value& value);
    /// A value that is not in memory. Null if `assign` has to make it.
    Code* compute(const Value& value);
    void closure(const Spot& to, const Value& value);
    void allocateMemory(const Spot& to, const Value& value);
    /// Conversions of values in memory.
    void convert(const Spot& to, const Value& value);
    /// All others.
    Code* converted(const Value& value);
    Code* pair(llvm::StructType* type, Code* first, Code* second);
    void fail(const Spot& to, const Value& value);
    void fill(const Spot& to, const Operand& operand);
    void variant(const Spot& to, const Value& value);
    Code* slice(const Value& value);
    /// A number as a usize, after checking that it is less than `length`, or at most that.
    Code* position(Code* index, const Type* type, Code* length, bool isEnd = false);
    void call(const Call& call, const Action& action);
    /// `helped` is the address of a function of C, if `target` only helps to call it.
    llvm::CallInst* callFunction(
        llvm::FunctionCallee target, const Signature& signature, std::vector<Code*> arguments, const Spot* to, Code* helped = nullptr);
    /// What a function gets for the value in a place. For a large one, that is its address.
    Code* carry(const Spot& from);
    void receive(Code* carried, const Spot& to);
    /// The same for an operand, which the function may change if it is large.
    Code* passed(const Operand& operand, const Type* type, bool isInC);
    void drop(const Action& action);
    void openEnd(Code* closure);
    void releaseMemory(Code* address, const Type* type);
    void leave(const Exit& exit);
    /// Does something for every number below `count`.
    template <typename Body>
    void repeat(uint64_t count, const Body& body);

    // ---- traps (GeneratorSteps.cpp)
    llvm::Function* trapFunction = nullptr;
    llvm::Function* panicFunction = nullptr;
    llvm::Function* numbersFunction = nullptr;
    llvm::Function* numberWriterFunction = nullptr;
    /// Stops the program with a message unless `good` is true.
    void require(Code* good, std::string_view message, const TrapNumbers& numbers = {});
    void trap(std::string_view what, const TrapNumbers& numbers = {});
    /// Writes a message with two numbers and stops.
    llvm::Function* numbersHandler();
    llvm::Function* numberWriter();
    void panic(Code* message);
    llvm::Function* trapHandler();
    llvm::Function* panicHandler();

    // ---- numbers (GeneratorNumbers.cpp)
    Code* unary(UnaryOperator op, const Type* type, Code* value);
    /// `type` is the type of the left side, and of the right one except in shifts.
    Code* binary(BinaryOperator op, const Type* type, const Type* countType, Code* left, Code* right);
    Code* arithmetic(BinaryOperator op, const Type* type, Code* left, Code* right);
    Code* multiplyLanes(const Type* type, llvm::Intrinsic::ID id, Code* left, Code* right);
    Code* division(BinaryOperator op, const Type* type, Code* left, Code* right);
    Code* shift(BinaryOperator op, const Type* type, const Type* countType, Code* left, Code* right);
    Code* remainder(Code* left, Code* right);
    Code* order(BinaryOperator op, const Type* type, Code* left, Code* right);
    Code* equal(const Type* type, Code* left, Code* right);
    /// Changes the format of a number with a fraction.
    Code* castReal(Code* value, llvm::Type* type);
    Code* widen(Code* value, const Type* from, const Type* to);
    Code* cast(Code* value, const Type* from, const Type* to);
    Code* integerToEnum(Code* value, const Type* from, const Type* to);
    void checkRange(Code* value, const Type* from, const Type* target);
    Code* isNotSurrogate(Code* character);
    Code* realToInteger(Code* value, const Type* from, const Type* target);
    /// Floats without a format of their own are computed in a larger one.
    Code* rounded(Code* value, const Type* type);
    /// How they are in memory, and back.
    Code* packed(Code* value, const Type* type);
    Code* unpacked(Code* packedValue, const Type* type);

    // ---- inline assembly (GeneratorAssembly.cpp)
    void assembly(const Stmt& stmt, const std::vector<Operand>& operands, const std::vector<Place>& outputs);
    std::string constraint(const AssemblyOperand& operand) const;

    // ---- debug information (GeneratorDebug.cpp)
    llvm::DICompileUnit* debugUnit = nullptr;
    llvm::DISubprogram* debugScope = nullptr;
    std::unordered_map<const SourceFile*, llvm::DIFile*> debugFiles;
    std::unordered_map<const Type*, llvm::DIType*> debugTypes;

    /// A part of a function with a variable of its own.
    struct DebugBlock
    {
        SourceRange range;
        uint32_t variable; ///< The one that is known only here.
        uint32_t parent;
        llvm::DIScope* scope;
    };

    std::vector<DebugBlock> debugBlocks; ///< In the order in which they begin. The first one is the function.
    uint32_t blockOf(uint32_t variable) const;

    void startDebugInfo();
    void startDebugScope(const Function& function);
    llvm::DIScope* debugScopeAt(uint32_t offset);
    llvm::DIScope* debugScopeOf(uint32_t index);
    void setLocation(SourceRange range);
    void showVariable(uint32_t variable);
    llvm::DIFile* debugFileOf(const SourceFile* source, const Module* owner = nullptr);
    llvm::DISubroutineType* debugSignature(const Type* type);
    llvm::DIType* debugType(const Type* type);
    llvm::DIType* debugTag(const Type* type);
    llvm::DIType* debugStruct(const Type* type);
};

} // namespace tempra
