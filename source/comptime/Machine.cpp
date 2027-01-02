#include "comptime/Machine.h"

#include "middle/Glue.h"
#include "middle/Moves.h"
#include "semantic/Floats.h"
#include "semantic/Module.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <ranges>

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace tempra
{

namespace
{

/// Work that a program may do before it is taken for one that never ends.
constexpr uint64_t UsualStepLimit = 100'000'000;
constexpr uint64_t LargestHeap = uint64_t{1} << 30;
constexpr size_t MostFrames = 1'000'000;

/// Whether values of a type depend on a parameter of generic code.
bool dependsOnParameter(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Parameter: return true;
    case TypeKind::Struct: return type->structure->isAbstract;
    case TypeKind::Enum: return type->enumeration->isAbstract;
    case TypeKind::Array:
    case TypeKind::Vector: return type->length >= UnknownLength || dependsOnParameter(type->element);
    case TypeKind::Optional: return dependsOnParameter(type->element);
    case TypeKind::Result: return dependsOnParameter(type->element) || dependsOnParameter(type->failure);
    default: return false;
    }
}

} // namespace

// ------------------------------------------------------------- where it stops

void Machine::stop(Evaluation::Status status)
{
    outcome.status = status;
    throw Stop();
}

void Machine::fail(std::string problem)
{
    outcome.problem = std::move(problem);
    int count = 0;
    // The first frame is the expression itself.
    for (const Frame& frame : frames | std::views::drop(1) | std::views::reverse)
    {
        const Function* function = frame.code->graph->function;
        if (function == nullptr)
        {
            continue;
        }
        if (++count > 8)
        {
            outcome.trace += ", and so on";
            break;
        }
        const LineColumn place = function->file->lineColumn(frame.here.begin);
        outcome.trace += std::format(
            "{}{}:{}:{} in '{}'", count == 1 ? "this happens at " : ", called at ", function->file->path(), place.line, place.column, function->name);
    }
    stop(Evaluation::Status::Failed);
}

void Machine::require(bool isGood, std::string_view problem)
{
    if (!isGood)
    {
        fail(std::string(problem));
    }
}

void Machine::step(uint64_t count)
{
    steps += count;
    if (steps > stepLimit)
    {
        fail("it takes too many steps. Write '@stepLimit(...)' before the function to allow more");
    }
}

uint8_t* Machine::at(Address address, uint64_t size, bool isWritten)
{
    if (uint8_t* found = memory.at(address, size, isWritten))
    {
        return found;
    }
    switch (memory.problem)
    {
    case Memory::Problem::Null: fail("the pointer is null");
    case Memory::Problem::Gone: fail("the pointer points to a value that no longer exists");
    case Memory::Problem::PastEnd: fail("the pointer points past the end of its memory");
    case Memory::Problem::ReadOnly: fail("this memory cannot be changed");
    case Memory::Problem::Changing:
    {
        uint64_t offset = 0;
        const Global& global = *memory.find(address, offset)->global;
        fail(std::format("'{}' {}", global.name,
            global.isExtern ? "belongs to C, whose values are not known while compiling"
                            : "can change while the program runs. Declare it without 'var'"));
    }
    default: fail("the pointer points to nothing that is known while compiling");
    }
}

// ----------------------------------------------------------------------- types

Layout Machine::layoutOf(const Type* type)
{
    if (const auto found = setup.known.find(type); found != setup.known.end())
    {
        return found->second;
    }
    if (dependsOnParameter(type))
    {
        stop(Evaluation::Status::Unknown);
    }
    setup.layouts.sawUnfinished = false;
    const Layout layout = setup.layouts.of(type);
    if (setup.layouts.sawUnfinished)
    {
        fail(std::format("'{}' is not finished yet", toString(type)));
    }
    require(layout.size < LargestHeap, "it needs too much memory");
    return setup.known[type] = layout;
}

const Type* Machine::plain(const Type* type)
{
    return type->is(TypeKind::Enum) && !type->enumeration->hasPayload ? type->enumeration->tag : type;
}

const StructInfo& Machine::classOf(Address object)
{
    const Handle* found = memory.handleAt(wordAt(object));
    require(found != nullptr && found->kind == Handle::Kind::Class, "there is no object at this address");
    return *static_cast<const StructInfo*>(found->what);
}

// ----------------------------------------------------------------------- calls

Machine::Machine(ComptimeSetup& setup)
    : setup(setup), program(setup.program), addressSize(program.types.addressSize()), memory(addressSize), stepLimit(UsualStepLimit)
{
    properties.resolve = setup.layouts.resolve;
}

Code Machine::place(const Graph& graph)
{
    Code code;
    code.graph = &graph;
    for (const Variable& variable : graph.variables)
    {
        const Layout layout = variable.isPlaceOfCaller ? Layout() : layoutOf(variable.type);
        code.size = Layouts::padded(code.size, layout.alignment);
        code.offsets.push_back(code.size);
        code.size += layout.size;
    }
    code.size = Layouts::padded(code.size, 16);
    return code;
}

const Code& Machine::codeOf(const Function& function)
{
    if (const auto found = setup.codes.find(&function); found != setup.codes.end())
    {
        if (found->second.isBroken)
        {
            stop(Evaluation::Status::Broken);
        }
        return found->second;
    }
    if (setup.graphs[&function] == nullptr)
    {
        std::unique_ptr<Graph> made = Builder(program, properties, setup.graphs).build(function);
        setup.graphs[&function] = std::move(made);
    }
    Graph& graph = *setup.graphs[&function];
    // This also writes out which values end where.
    const size_t errorCount = function.module->diagnostics.count();
    checkMoves(program, properties, graph);
    Code code;
    code.isBroken = function.module->diagnostics.count() != errorCount;
    if (code.isBroken)
    {
        setup.codes[&function] = std::move(code);
        stop(Evaluation::Status::Broken);
    }
    code = place(graph);
    return setup.codes[&function] = std::move(code);
}

const Code& Machine::glueOf(GlueKind kind, const Type* type)
{
    const auto [found, isNew] = glues.try_emplace({kind, type});
    if (isNew)
    {
        found->second = place(*glueGraphs.emplace_back(buildGlue(program, properties, kind, type)));
    }
    return found->second;
}

uint64_t Machine::word(const Argument& argument)
{
    return argument.address != 0 || argument.from.type == nullptr ? argument.address : wordAt(argument.from.address);
}

double Machine::real(const Argument& argument)
{
    const Type* type = argument.from.type;
    APFloat number = loadReal(at(argument.from.address, sizeOf(type), false), type);
    bool isInexact = false;
    number.convert(APFloat::IEEEdouble(), APFloat::rmNearestTiesToEven, &isInexact);
    return number.convertToDouble();
}

void Machine::enter(const Code& code, const std::vector<Argument>& arguments, const Spot& result, Address released)
{
    step(1 + code.size / 64);
    Frame frame;
    frame.code = &code;
    frame.base = Layouts::padded(memory.stackTop(), 64);
    frame.result = result;
    frame.released = released;
    if (frames.size() > MostFrames || !memory.reserve(frame.base + code.size))
    {
        fail("the calls are nested too deeply. Check that the recursion ends");
    }
    memory.setStackTop(frame.base + code.size);
    const Graph& graph = *code.graph;
    for (size_t i = 0; i < std::min(arguments.size(), graph.parameters.size()); ++i)
    {
        const uint32_t parameter = graph.parameters[i];
        const Variable& variable = graph.variables[parameter];
        const Address place = frame.base + code.offsets[parameter];
        if (variable.isPlaceOfCaller)
        {
            frame.object = word(arguments[i]);
        }
        else if (arguments[i].from.type == nullptr)
        {
            putWord(place, arguments[i].address);
        }
        else
        {
            copy({.address = place, .type = variable.type}, arguments[i].from);
        }
    }
    frames.push_back(frame);
}

void Machine::call(const Function& function, std::vector<Argument> arguments, const Spot& result, Address released)
{
    // What builds a type can often tell its shape without real arguments.
    const bool buildsType = function.success != nullptr && function.success->is(TypeKind::Type);
    if (function.isAbstract && !(buildsType && setup.prepare(const_cast<Function&>(function)) && !function.isUncertain))
    {
        stop(Evaluation::Status::Unknown);
    }
    if (callKnown(function, arguments, result))
    {
        return;
    }
    if (function.isExtern)
    {
        fail(std::format("'{}' belongs to C, which cannot run while compiling", function.name));
    }
    if (program.stackStart - stackAddress() > program.stackSize)
    {
        fail("the calls are nested too deeply. Check that the recursion ends");
    }
    if (!setup.prepare(const_cast<Function&>(function)))
    {
        if (function.check == State::Busy)
        {
            fail(std::format("'{}' is needed to check itself", function.name));
        }
        stop(Evaluation::Status::Broken);
    }
    stepLimit = std::max(stepLimit, function.stepLimit);
    const Code& code = codeOf(function);
    enter(code, arguments, result, released);
}

Address Machine::allocate(uint64_t size, uint64_t alignment)
{
    if (size > LargestHeap || memory.heapSize + size > LargestHeap || !memory.hasSpace(size))
    {
        fail("it needs too much memory");
    }
    step(4 + size / 64);
    const Address address = memory.create(size, std::max<uint64_t>(alignment, 16));
    uint64_t offset = 0;
    memory.find(address, offset)->isAllocated = true;
    return address;
}

Address Machine::create(const Layout& layout)
{
    require(memory.hasSpace(layout.size), "it needs too much memory");
    return memory.create(layout.size, layout.alignment, true);
}

void Machine::release(Address address)
{
    require(address == 0 || memory.release(address), "this memory was not allocated, or was released already");
}

bool Machine::callKnown(const Function& function, const std::vector<Argument>& arguments, const Spot& result)
{
    const bool isCore =
        function.module != nullptr && function.module->isLibrary && function.module->name == "core" && function.owner == nullptr;
    std::string_view name = function.name;
    if (isCore && (name == "allocateMemory" || name == "tryAllocateMemory"))
    {
        const uint64_t size = word(arguments[0]);
        const uint64_t alignment = word(arguments[1]);
        const bool isTooLarge = size > static_cast<uint64_t>(llvm::maxIntN(static_cast<int64_t>(addressSize * 8)));
        require(!isTooLarge || name == "tryAllocateMemory", "there is no more memory");
        putWord(result.address, isTooLarge ? 0 : allocate(size, alignment));
        return true;
    }
    if (isCore && name == "releaseMemory")
    {
        release(word(arguments[0]));
        return true;
    }
    if (!function.isExtern)
    {
        return false;
    }
    name = function.linkName;
    const auto give = [&](uint64_t value)
    {
        if (result.type != nullptr)
        {
            putWord(result.address, value);
        }
    };
    if (name == "malloc" || name == "tempraAllocate")
    {
        give(allocate(word(arguments[0]), 16));
        return true;
    }
    if (name == "free" || name == "tempraFree")
    {
        release(word(arguments[0]));
        return true;
    }
    if (name == "memmove" || name == "memcpy")
    {
        const uint64_t size = word(arguments[2]);
        step(size / 64);
        if (size != 0)
        {
            uint8_t* to = at(word(arguments[0]), size, true);
            memory.copy(to, at(word(arguments[1]), size, false), size);
        }
        give(word(arguments[0]));
        return true;
    }
    if (name == "memcmp")
    {
        const uint64_t size = word(arguments[2]);
        step(size / 64);
        give(size == 0 ? 0 : static_cast<uint64_t>(static_cast<int64_t>(std::memcmp(at(word(arguments[0]), size, false), at(word(arguments[1]), size, false), size))));
        return true;
    }
    if (name == "llvm.ctpop.i64" || name == "llvm.ctlz.i64" || name == "llvm.cttz.i64")
    {
        const uint64_t value = word(arguments[0]);
        give(static_cast<uint64_t>(name == "llvm.ctpop.i64" ? std::popcount(value) : name == "llvm.ctlz.i64" ? std::countl_zero(value) : std::countr_zero(value)));
        return true;
    }
    if (name == "realloc" || name == "tempraReallocate")
    {
        const Address before = word(arguments[0]);
        const uint64_t size = word(arguments[1]);
        const Address made = allocate(size, 16);
        uint64_t offset = 0;
        if (const Object* old = before != 0 ? memory.find(before, offset) : nullptr; old != nullptr && old->bytes != nullptr)
        {
            memory.copy(at(made, size, true), old->bytes.get(), std::min(size, old->size));
        }
        release(before);
        give(made);
        return true;
    }
    // The mathematical functions of C, for float64 and with an 'f' for float32.
    using One = double (*)(double);
    using Two = double (*)(double, double);
    static const std::map<std::string_view, One> ones = {{"sqrt", std::sqrt}, {"cbrt", std::cbrt}, {"exp", std::exp}, {"exp2", std::exp2},
        {"log", std::log}, {"log2", std::log2}, {"log10", std::log10}, {"sin", std::sin}, {"cos", std::cos}, {"tan", std::tan},
        {"asin", std::asin}, {"acos", std::acos}, {"atan", std::atan}, {"sinh", std::sinh}, {"cosh", std::cosh}, {"tanh", std::tanh},
        {"floor", std::floor}, {"ceil", std::ceil}, {"trunc", std::trunc}, {"round", std::round}};
    static const std::map<std::string_view, Two> twos = {{"pow", std::pow}, {"atan2", std::atan2}, {"hypot", std::hypot}};
    const bool isMath = result.type != nullptr && result.type->is(TypeKind::Float) && !arguments.empty() &&
        arguments[0].from.type != nullptr && arguments[0].from.type->is(TypeKind::Float);
    if (!isMath)
    {
        return false;
    }
    const std::string_view plainName = result.type->bits == 32 && name.ends_with('f') ? name.substr(0, name.size() - 1) : name;
    double number = 0;
    if (const auto one = ones.find(plainName); one != ones.end() && arguments.size() == 1)
    {
        number = one->second(real(arguments[0]));
    }
    else if (const auto two = twos.find(plainName); two != twos.end() && arguments.size() == 2)
    {
        number = two->second(real(arguments[0]), real(arguments[1]));
    }
    else
    {
        return false;
    }
    APFloat made(number);
    bool isInexact = false;
    made.convert(semanticsOf(result.type), APFloat::rmNearestTiesToEven, &isInexact);
    storeReal(at(result.address, sizeOf(result.type), true), made, result.type);
    return true;
}

void Machine::runAll()
{
    while (true)
    {
        Frame& frame = frames.back();
        const GraphBlock& block = frame.code->graph->blocks[frame.block];
        step();
        if (frame.action < block.actions.size())
        {
            const Action& action = block.actions[frame.action++];
            frame.here = action.range;
            act(action);
            continue;
        }
        frame.here = block.exit.range;
        if (block.exit.kind != ExitKind::Return)
        {
            leave(block.exit);
            continue;
        }
        if (frames.size() == 1)
        {
            return; // The result is still needed.
        }
        const Address released = frame.released;
        const Spot made = spotOf(uint32_t{0});
        if (frame.result.type != nullptr)
        {
            copy(frame.result, made);
        }
        const Address base = frame.base;
        frames.pop_back();
        memory.setStackTop(base);
        if (released != 0)
        {
            release(released);
        }
    }
}

Evaluation Machine::run(Function& function, bool wantsValue, bool owns)
{
    mayOwn = owns;
    range = function.body->range;
    try
    {
        enter(codeOf(function), {}, {});
        runAll();
        if (wantsValue)
        {
            wanted = function.result;
            outcome.value = toExpr(spotOf(uint32_t{0}).address, wanted);
        }
    }
    catch (const Stop&)
    {
        outcome.value = nullptr;
    }
    return std::move(outcome);
}

// ------------------------------------------------------------- what others call

uintptr_t stackAddress()
{
#ifdef _MSC_VER
    return reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
#else
    return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
#endif
}

Evaluation evaluate(ComptimeSetup& setup, Module& module, Expr& expr, bool mayOwn)
{
    Program& program = setup.program;
    Stmt body;
    body.kind = StmtKind::Return;
    body.range = expr.range;
    body.value = &expr;
    Function function;
    function.name = "comptime";
    function.module = &module;
    function.file = module.file.get();
    function.result = function.success = expr.type;
    function.type = program.types.function(expr.type, {}, {});
    function.check = State::Done;
    function.body = &body;
    Evaluation result = Machine(setup).run(function, true, mayOwn);
    setup.graphs.erase(&function);
    setup.codes.erase(&function);
    return result;
}

Evaluation execute(ComptimeSetup& setup, Function& block)
{
    return Machine(setup).run(block, false, false);
}

} // namespace tempra
