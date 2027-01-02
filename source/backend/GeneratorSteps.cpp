#include "backend/Generator.h"

#include "semantic/Floats.h"

#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/Transforms/Utils/BasicBlockUtils.h>

#include <algorithm>
#include <bit>
#include <format>

namespace tempra
{

using Code = llvm::Value;

// ---------------------------------------------------------------- one function

void Generator::begin(llvm::Function& function)
{
    code = &function;
    graph = nullptr;
    file = nullptr;
    debugScope = nullptr;
    places.clear();
    blocks.clear();
    builder.SetInsertPoint(BasicBlock::Create(context, "entry", code));
    builder.SetCurrentDebugLocation(llvm::DebugLoc());
    // A marker that is removed at the end.
    allocations = builder.CreateAlloca(builder.getInt1Ty());
}

void Generator::finishFunction()
{
    allocations->eraseFromParent();
    llvm::EliminateUnreachableBlocks(*code);
    // Without a jump at the start, debuggers know where the parameters are stored and stop behind that.
    llvm::BasicBlock* first = code->getEntryBlock().getSingleSuccessor();
    if (first != nullptr)
    {
        llvm::MergeBlockIntoPredecessor(first); // Only if nothing else jumps to it.
    }
}

void Generator::define(const Graph& made, llvm::Function& function)
{
    begin(function);
    graph = &made;
    if (made.function != nullptr)
    {
        file = made.function->file;
        startDebugScope(*made.function);
    }
    makeVariables(); // Without a place in the text, so that debuggers stop behind it.
    if (made.function != nullptr && defineAtomic(*made.function))
    {
        setLocation(made.function->body->range);
        Exit exit;
        exit.kind = ExitKind::Return;
        leave(exit);
        finishFunction();
        return;
    }
    for (size_t i = 0; i < made.blocks.size(); ++i)
    {
        blocks.push_back(block("block"));
    }
    builder.CreateBr(blocks[0]);
    for (size_t i = 0; i < made.blocks.size(); ++i)
    {
        builder.SetInsertPoint(blocks[i]);
        for (const Action& action : made.blocks[i].actions)
        {
            setLocation(action.range);
            act(action);
        }
        setLocation(made.blocks[i].exit.range);
        leave(made.blocks[i].exit);
    }
    finishFunction();
}

void Generator::makeVariables()
{
    places.resize(graph->variables.size());
    llvm::Function::arg_iterator argument = code->arg_begin();
    const Type* result = graph->variables[0].type;
    const bool isInC = graph->function != nullptr && graph->function->isExported;
    if (isIndirect(result, isInC))
    {
        places[0] = argument++;
    }
    for (const uint32_t parameter : graph->parameters)
    {
        const Variable& variable = graph->variables[parameter];
        argument->setName(variable.name);
        if (variable.isPlaceOfCaller || isIndirect(variable.type, isInC))
        {
            places[parameter] = argument++;
            continue;
        }
        places[parameter] = allocate(sizeOf(variable.type), alignmentOf(variable.type), variable.name);
        receive(argument++, spotOf(parameter));
    }
    for (uint32_t i = 0; i < places.size(); ++i)
    {
        const Variable& variable = graph->variables[i];
        if (places[i] == nullptr && !isNothing(variable.type))
        {
            places[i] = allocate(sizeOf(variable.type), alignmentOf(variable.type), variable.name);
        }
    }
    for (uint32_t i = 1; i < places.size(); ++i)
    {
        showVariable(i);
    }
}

Code* Generator::allocate(uint64_t bytes, llvm::Align alignment, const llvm::Twine& name)
{
    llvm::IRBuilder<> start(allocations);
    llvm::AllocaInst* made = start.CreateAlloca(llvm::ArrayType::get(builder.getInt8Ty(), bytes), nullptr, name);
    made->setAlignment(alignment);
    return made;
}

Generator::Spot Generator::slotFor(const Type* type)
{
    return {allocate(sizeOf(type), alignmentOf(type)), type, alignmentOf(type)};
}

// ---------------------------------------------------------------------- places

Code* Generator::moved(Code* address, uint64_t offset)
{
    return offset == 0 ? address : builder.CreateConstInBoundsGEP1_64(builder.getInt8Ty(), address, offset);
}

Generator::Spot Generator::spotOf(uint32_t variable)
{
    const Type* type = graph->variables[variable].type;
    return {places[variable], type, isNothing(type) ? llvm::Align() : alignmentOf(type)};
}

Generator::Spot Generator::at(Spot base, uint64_t offset, const Type* type)
{
    return {moved(base.address, offset), type, llvm::commonAlignment(base.alignment, offset)};
}

Generator::Spot Generator::spotOf(const Place& place)
{
    Spot result;
    if (place.global != nullptr)
    {
        llvm::GlobalVariable* global = globalOf(*place.global);
        Code* address = global->isThreadLocal() ? static_cast<Code*>(builder.CreateThreadLocalAddress(global)) : global;
        result = {address, place.global->type, alignmentOf(place.global->type)};
    }
    else
    {
        result = spotOf(place.variable);
    }
    for (const Step& step : place.steps)
    {
        result = next(result, step);
    }
    return result;
}

Generator::Spot Generator::next(const Spot& base, const Step& step)
{
    switch (step.kind)
    {
    case StepKind::Follow:
    {
        Code* reference = load(base);
        const Type* type = plain(base.type);
        Spot result{
            reference, step.type, step.type->is(TypeKind::Interface) || isNothing(step.type) ? llvm::Align() : alignmentOf(step.type)};
        if (type->is(TypeKind::Slice))
        {
            result.length = builder.CreateExtractValue(reference, 1);
            result.address = builder.CreateExtractValue(reference, 0);
        }
        else if (type->is(TypeKind::InterfacePointer))
        {
            result.address = builder.CreateExtractValue(reference, 0);
        }
        return result;
    }
    case StepKind::Field:
    {
        const Field& field = base.type->structure->fields[step.index];
        if (field.bitCount != 0)
        {
            Spot result = base;
            result.type = field.type;
            result.bits = &field;
            return result;
        }
        return at(base, field.offset, step.type);
    }
    case StepKind::Element: return elementOf(base, size(step.index), step.type);
    case StepKind::Index:
    {
        const Spot index = spotOf(step.index);
        Code* length = base.length != nullptr ? base.length : size(base.type->length);
        return elementOf(base, position(load(index), index.type, length), step.type);
    }
    case StepKind::Data: return at(base, layouts.dataOffset(base.type, step.variant, step.index), step.type);
    case StepKind::Success: return at(base, layouts.resultOffset(base.type, 0), step.type);
    case StepKind::Failure: return at(base, layouts.resultOffset(base.type, 1), step.type);
    case StepKind::Some:
    case StepKind::Base: return at(base, 0, step.type);
    }
    return base;
}

/// `index` was checked already, unless it is a constant.
Generator::Spot Generator::elementOf(const Spot& base, Code* index, const Type* type)
{
    if (llvm::isa<llvm::ConstantInt>(index))
    {
        require(builder.CreateICmpULT(index, base.length != nullptr ? base.length : size(base.type->length)), "the index is out of range");
    }
    const uint64_t bytes = sizeOf(type);
    Code* offset = builder.CreateMul(index, size(bytes), "", true, true);
    return {builder.CreateInBoundsGEP(builder.getInt8Ty(), base.address, offset), type,
        std::min(alignmentOf(type), llvm::commonAlignment(base.alignment, bytes))};
}

Code* Generator::position(Code* index, const Type* type, Code* length, bool isEnd)
{
    const unsigned width = std::max(index->getType()->getIntegerBitWidth(), 64u);
    llvm::Type* wide = builder.getIntNTy(width);
    // A negative number turns into a very large one here.
    index = builder.CreateIntCast(index, wide, type->isSigned);
    Code* end = builder.CreateZExt(length, wide);
    require(isEnd ? builder.CreateICmpULE(index, end) : builder.CreateICmpULT(index, end),
        isEnd ? "the end of the slice is out of range" : "the index is out of range",
        {.firstName = isEnd ? "end" : "index", .first = index, .isSigned = type->isSigned, .secondName = "length", .second = end});
    return builder.CreateTrunc(index, sizeType);
}

Code* Generator::load(const Spot& from)
{
    if (from.bits != nullptr)
    {
        return loadBits(from);
    }
    const Type* type = plain(from.type);
    const Type* lane = laneOf(type);
    Code* found = builder.CreateAlignedLoad(stored(type), from.address, from.alignment);
    if (lane->is(TypeKind::Float) && !hasFormat(lane))
    {
        return unpacked(found, lane);
    }
    llvm::Type* wanted = lower(type);
    return found->getType() == wanted ? found : builder.CreateTrunc(found, wanted);
}

void Generator::store(Code* value, const Spot& to)
{
    if (to.bits != nullptr)
    {
        storeBits(value, to);
        return;
    }
    const Type* type = plain(to.type);
    const Type* lane = laneOf(type);
    llvm::Type* wanted = stored(type);
    if (lane->is(TypeKind::Float) && !hasFormat(lane))
    {
        value = packed(value, lane);
    }
    else if (value->getType() != wanted)
    {
        value = builder.CreateIntCast(value, wanted, lane->isSigned);
    }
    builder.CreateAlignedStore(value, to.address, to.alignment);
}

void Generator::copy(const Spot& to, const Spot& from)
{
    if (const uint64_t bytes = sizeOf(to.type); bytes != 0)
    {
        builder.CreateMemCpy(to.address, to.alignment, from.address, from.alignment, bytes);
    }
}

void Generator::clear(const Spot& place)
{
    if (place.bits != nullptr)
    {
        storeBits(llvm::ConstantInt::get(lower(place.type), 0), place);
        return;
    }
    if (const uint64_t bytes = sizeOf(place.type); bytes != 0)
    {
        builder.CreateMemSet(place.address, builder.getInt8(0), bytes, place.alignment);
    }
}

namespace
{

/// How many bytes a bit-field touches.
unsigned bytesOfBits(const Field& field)
{
    return (field.firstBit + field.bitCount + 7) / 8;
}

} // namespace

Code* Generator::loadBits(const Spot& from)
{
    const Field& field = *from.bits;
    Code* whole = builder.CreateAlignedLoad(builder.getIntNTy(bytesOfBits(field) * 8), moved(from.address, field.offset), llvm::Align(1));
    Code* bits = builder.CreateTrunc(builder.CreateLShr(whole, field.firstBit), builder.getIntNTy(field.bitCount));
    return builder.CreateIntCast(bits, lower(field.type), plain(field.type)->isSigned);
}

void Generator::storeBits(Code* value, const Spot& to)
{
    const Field& field = *to.bits;
    llvm::IntegerType* whole = builder.getIntNTy(bytesOfBits(field) * 8);
    Code* place = moved(to.address, field.offset);
    Code* bits = builder.CreateIntCast(value, builder.getIntNTy(field.bitCount), false);
    if (value->getType()->getIntegerBitWidth() > field.bitCount)
    {
        require(builder.CreateICmpEQ(builder.CreateIntCast(bits, value->getType(), plain(field.type)->isSigned), value),
            std::format("the value does not fit in the {} bits of '{}'", field.bitCount, field.name));
    }
    const APInt mask = APInt::getBitsSet(whole->getBitWidth(), field.firstBit, field.firstBit + field.bitCount);
    Code* others = builder.CreateAnd(builder.CreateAlignedLoad(whole, place, llvm::Align(1)), llvm::ConstantInt::get(context, ~mask));
    Code* changed = builder.CreateShl(builder.CreateZExt(bits, whole), field.firstBit);
    builder.CreateAlignedStore(builder.CreateOr(others, changed), place, llvm::Align(1));
}

// -------------------------------------------------------------------- operands

Code* Generator::read(const Operand& operand)
{
    if (operand.kind != Operand::Kind::Constant)
    {
        return load(spotOf(operand.place));
    }
    return operand.constant != nullptr ? constant(*operand.constant) : llvm::Constant::getNullValue(lower(operand.type));
}

Generator::Spot Generator::spotOf(const Operand& operand)
{
    if (operand.kind != Operand::Kind::Constant)
    {
        return spotOf(operand.place);
    }
    llvm::Constant* bytes = operand.constant != nullptr
        ? bytesOf(*operand.constant)
        : llvm::Constant::getNullValue(llvm::ArrayType::get(builder.getInt8Ty(), sizeOf(operand.type)));
    return {placeOf(bytes, alignmentOf(operand.type)), operand.type, alignmentOf(operand.type)};
}

void Generator::write(const Operand& operand, const Spot& to)
{
    if (isNothing(to.type))
    {
        return;
    }
    const bool isZero =
        operand.kind == Operand::Kind::Constant && (operand.constant == nullptr || operand.constant->kind == ExprKind::Null);
    if (isZero)
    {
        clear(to);
    }
    else if (isInMemory(to.type))
    {
        copy(to, spotOf(operand));
    }
    else
    {
        store(read(operand), to);
    }
}

Code* Generator::carry(const Spot& from)
{
    if (!isInMemory(from.type))
    {
        return load(from);
    }
    llvm::Type* type = carrier(from.type);
    return type != nullptr ? builder.CreateAlignedLoad(type, from.address, from.alignment) : from.address;
}

void Generator::receive(Code* carried, const Spot& to)
{
    if (!isInMemory(to.type))
    {
        store(carried, to);
        return;
    }
    builder.CreateAlignedStore(carried, to.address, to.alignment);
}

Code* Generator::passed(const Operand& operand, const Type* type, bool isInC)
{
    const bool isByAddress = type != nullptr && isIndirect(type, isInC);
    if (type == nullptr || !isInMemory(type))
    {
        Code* value = read(operand);
        if (!isByAddress)
        {
            return value;
        }
        const Spot kept = slotFor(type);
        store(value, kept);
        return kept.address;
    }
    if (!isByAddress)
    {
        return carry(spotOf(operand));
    }
    // The function may do with it what it wants.
    Spot from = spotOf(operand);
    if (operand.kind != Operand::Kind::Move || operand.isUnchecked || from.alignment < alignmentOf(type))
    {
        const Spot kept = slotFor(type);
        copy(kept, from);
        from = kept;
    }
    return from.address;
}

// ----------------------------------------------------------------------- steps

void Generator::act(const Action& action)
{
    switch (action.kind)
    {
    case ActionKind::Assign:
    {
        const bool hasPlace = action.place.variable != None || action.place.global != nullptr;
        if (hasPlace && !isNothing(typeOf(*graph, action.place)))
        {
            assign(spotOf(action.place), action.value);
        }
        break;
    }
    case ActionKind::Call: call(action.call[0], action); break;
    case ActionKind::Begin:
    case ActionKind::End:
    {
        Code* place = places[action.place.variable];
        const bool isUseful = options.optimization != Optimization::None && place != nullptr && llvm::isa<llvm::AllocaInst>(place) &&
            !graph->variables[action.place.variable].isParameter;
        if (isUseful && action.kind == ActionKind::Begin)
        {
            builder.CreateLifetimeStart(place);
        }
        else if (isUseful)
        {
            builder.CreateLifetimeEnd(place);
        }
        break;
    }
    case ActionKind::Drop: drop(action); break;
    case ActionKind::SetClass:
    {
        const Spot object = spotOf(action.place);
        if (Layouts::hasHeader(*object.type->structure))
        {
            builder.CreateAlignedStore(tableOf(*object.type->structure), object.address, object.alignment);
        }
        break;
    }
    case ActionKind::VolatileWrite:
    {
        const Type* type = action.operands[0].type->element;
        Code* target = read(action.operands[0]);
        builder.CreateAlignedStore(
            builder.CreateIntCast(read(action.operands[1]), stored(type), plain(type)->isSigned), target, alignmentOf(type), true);
        break;
    }
    case ActionKind::Assembly: assembly(*action.assembly, action.operands, action.places); break;
    case ActionKind::ReleaseMemory:
    {
        const Spot reference = spotOf(action.place);
        Code* address = load(reference);
        if (reference.type->is(TypeKind::Slice))
        {
            address = builder.CreateExtractValue(address, 0);
        }
        releaseMemory(address, reference.type->element);
        break;
    }
    case ActionKind::Forget:
    case ActionKind::Initialize:
    case ActionKind::Require:
    case ActionKind::Disarm: break; // Only for the checks.
    }
}

/// Ends the variables of an owned function value, if it has any.
void Generator::openEnd(Code* closure)
{
    Code* variables = builder.CreateExtractValue(closure, 1);
    BasicBlock* some = block("variables");
    BasicBlock* after = block("after");
    builder.CreateCondBr(builder.CreateIsNotNull(variables), some, after);
    builder.SetInsertPoint(some);
    const uint64_t before = 0 - uint64_t{program.types.addressSize()};
    Code* ender = builder.CreateLoad(pointerType, builder.CreateConstInBoundsGEP1_64(builder.getInt8Ty(), variables, before));
    builder.CreateCall(llvm::FunctionType::get(builder.getVoidTy(), {pointerType}, false), ender, {variables});
    builder.CreateBr(after);
    builder.SetInsertPoint(after);
}

void Generator::drop(const Action& action)
{
    const Spot place = spotOf(action.place);
    const Type* type = place.type;
    llvm::FunctionType* ender = llvm::FunctionType::get(builder.getVoidTy(), {pointerType}, false);
    if (type->is(TypeKind::Interface))
    {
        // In place, through the pointer that leads there.
        Place pointer = action.place;
        pointer.steps.pop_back();
        Code* reference = load(spotOf(pointer));
        builder.CreateCall(ender, fromTable(builder.CreateExtractValue(reference, 1), dropSlot), {place.address});
        return;
    }
    const bool isObject = type->is(TypeKind::Struct) && Layouts::hasHeader(*type->structure);
    if (isObject && !action.place.steps.empty() && action.place.steps.back().kind == StepKind::Follow)
    {
        builder.CreateCall(ender, fromTable(builder.CreateLoad(pointerType, place.address), dropSlot), {place.address});
        return;
    }
    if (!isEndedByTable(type))
    {
        builder.CreateCall(glueOf(GlueKind::Drop, type), {place.address});
        return;
    }
    Code* reference = load(place);
    if (type->is(TypeKind::Function))
    {
        openEnd(reference);
        return;
    }
    const bool isPair = type->is(TypeKind::InterfacePointer);
    Code* object = isPair ? builder.CreateExtractValue(reference, 0) : reference;
    Code* table = isPair ? builder.CreateExtractValue(reference, 1) : builder.CreateLoad(pointerType, object);
    builder.CreateCall(ender, fromTable(table, endSlot), {object});
}

void Generator::call(const Call& call, const Action& action)
{
    const bool hasPlace = action.place.variable != None || action.place.global != nullptr;
    Signature signature;
    llvm::FunctionCallee target;
    std::vector<Code*> arguments;
    const Type* typeInC = nullptr; ///< Of a function that may need help from Clang.
    switch (call.kind)
    {
    case CallKind::Glue:
    {
        for (const Operand& operand : call.arguments)
        {
            arguments.push_back(read(operand));
        }
        const bool isDrop = call.glue == GlueKind::Drop;
        Code* result = builder.CreateCall(glueOf(call.glue, call.type), arguments);
        if (!isDrop)
        {
            store(result, spotOf(action.place));
        }
        return;
    }
    case CallKind::Direct:
        signature = signatureOf(*call.function);
        // Two functions with the same name in C can have different parameters, as with 'objc_msgSend'.
        target = {lower(signature), codeOf(*call.function)};
        typeInC = call.function->isExtern && !call.function->isBridge ? call.function->type : nullptr;
        break;
    case CallKind::Pointer:
    {
        signature = signatureOf(plain(call.callee.type));
        Code* callee = read(call.callee);
        if (!plain(call.callee.type)->isRaw())
        {
            arguments.push_back(builder.CreateExtractValue(callee, 1));
            callee = builder.CreateExtractValue(callee, 0);
        }
        else
        {
            typeInC = plain(call.callee.type);
        }
        target = {lower(signature), callee};
        break;
    }
    case CallKind::Interface:
    {
        signature = signatureOf(*call.function);
        signature.parameters[0] = nullptr; // Only the address of the object.
        Code* reference = read(call.arguments[0]);
        arguments.push_back(builder.CreateExtractValue(reference, 0));
        target = {lower(signature), fromTable(builder.CreateExtractValue(reference, 1), methodSlots + call.slot)};
        break;
    }
    case CallKind::Virtual:
    {
        signature = signatureOf(*call.function);
        arguments.push_back(read(call.arguments[0]));
        target = {lower(signature), fromTable(builder.CreateLoad(pointerType, arguments[0]), methodSlots + call.slot)};
        break;
    }
    }
    std::vector<const Type*> more; ///< What goes in place of '...'.
    const size_t offset = call.kind == CallKind::Pointer ? arguments.size() : 0;
    for (size_t i = arguments.size() - offset; i < call.arguments.size(); ++i)
    {
        const size_t position = i + offset;
        const Type* type = position < signature.parameters.size() ? signature.parameters[position] : call.arguments[i].type;
        arguments.push_back(passed(call.arguments[i], type, signature.isInC));
        if (position >= signature.parameters.size())
        {
            more.push_back(type);
        }
    }
    Code* helped = nullptr;
    if (typeInC != nullptr && (needsClang(typeInC) || std::ranges::any_of(more, hasRulesInC)))
    {
        helped = target.getCallee();
        target = callerOf(typeInC, signature, more);
    }
    std::optional<Spot> to;
    if (hasPlace)
    {
        to = spotOf(action.place);
    }
    else if (!isNothing(signature.result))
    {
        to = slotFor(signature.result);
    }
    llvm::CallInst* made = callFunction(target, signature, std::move(arguments), to ? &*to : nullptr, helped);
    if (call.kind == CallKind::Interface || call.kind == CallKind::Virtual)
    {
        openCalls.push_back({made, call.function, call.slot});
    }
}

llvm::CallInst* Generator::callFunction(
    llvm::FunctionCallee target, const Signature& signature, std::vector<Code*> arguments, const Spot* to, Code* helped)
{
    const bool isLarge = isIndirect(signature.result, signature.isInC);
    std::optional<Spot> kept;
    if (isLarge)
    {
        if (to->alignment < alignmentOf(signature.result))
        {
            kept = slotFor(signature.result);
        }
        arguments.insert(arguments.begin(), kept ? kept->address : to->address);
    }
    if (helped != nullptr)
    {
        arguments.insert(arguments.begin(), helped);
    }
    llvm::CallInst* result = builder.CreateCall(target, arguments);
    result->setAttributes(attributesInC(signature, (isLarge ? 1 : 0) + (helped != nullptr ? 1 : 0)));
    result->setCallingConv(signature.isOfWindows && helped == nullptr ? llvm::CallingConv::X86_StdCall : llvm::CallingConv::C);
    if (signature.result->is(TypeKind::Never))
    {
        result->setDoesNotReturn();
    }
    if (kept)
    {
        copy(*to, *kept);
    }
    else if (!isLarge && !isNothing(signature.result))
    {
        receive(result, *to);
    }
    return result;
}

void Generator::leave(const Exit& exit)
{
    const auto target = [&](size_t i) { return blocks[exit.targets[i]]; };
    switch (exit.kind)
    {
    case ExitKind::Goto: builder.CreateBr(target(0)); break;
    case ExitKind::Branch: builder.CreateCondBr(read(exit.operand), target(0), target(1)); break;
    case ExitKind::Switch:
    {
        Code* number = read(exit.operand);
        llvm::SwitchInst* made = builder.CreateSwitch(number, target(exit.numbers.size()), static_cast<unsigned>(exit.numbers.size()));
        for (size_t i = 0; i < exit.numbers.size(); ++i)
        {
            made->addCase(llvm::ConstantInt::get(context, exit.numbers[i].extOrTrunc(number->getType()->getIntegerBitWidth())), target(i));
        }
        break;
    }
    case ExitKind::Return:
        if (code->getReturnType()->isVoidTy())
        {
            builder.CreateRetVoid();
        }
        else
        {
            builder.CreateRet(carry(spotOf(uint32_t{0})));
        }
        break;
    case ExitKind::Unreachable: builder.CreateUnreachable(); break;
    case ExitKind::Panic: panic(read(exit.operand)); break;
    }
}

// ---------------------------------------------------------------------- values

template <typename Body>
void Generator::repeat(uint64_t count, const Body& body)
{
    if (count == 0)
    {
        return;
    }
    BasicBlock* before = builder.GetInsertBlock();
    BasicBlock* loop = block("loop");
    BasicBlock* after = block("after");
    builder.CreateBr(loop);
    builder.SetInsertPoint(loop);
    llvm::PHINode* index = builder.CreatePHI(sizeType, 2);
    index->addIncoming(size(0), before);
    body(index);
    Code* following = builder.CreateAdd(index, size(1), "", true, true);
    index->addIncoming(following, builder.GetInsertBlock());
    builder.CreateCondBr(builder.CreateICmpEQ(following, size(count)), after, loop);
    builder.SetInsertPoint(after);
}

void Generator::fill(const Spot& to, const Operand& operand)
{
    const Type* element = to.type->element;
    if (!to.type->is(TypeKind::Array))
    {
        store(builder.CreateVectorSplat(static_cast<unsigned>(to.type->length), read(operand)), to);
        return;
    }
    const bool isZero = operand.kind == Operand::Kind::Constant && bytesOf(*operand.constant)->isNullValue();
    if (isZero)
    {
        clear(to);
        return;
    }
    if (isInMemory(element))
    {
        const Spot from = spotOf(operand);
        repeat(to.type->length, [&](Code* index) { copy(elementOf(to, index, element), from); });
        return;
    }
    Code* value = read(operand);
    repeat(to.type->length, [&](Code* index) { store(value, elementOf(to, index, element)); });
}

void Generator::variant(const Spot& to, const Value& value)
{
    const EnumInfo& info = *to.type->enumeration;
    for (uint32_t i = 0; i < value.operands.size(); ++i)
    {
        write(value.operands[i], at(to, layouts.dataOffset(to.type, value.index, i), info.variants[value.index].payload[i]));
    }
    store(llvm::ConstantInt::get(context, *info.variants[value.index].value), at(to, 0, info.tag));
}

/// Makes a result with an error. A set of errors has the variants of several
/// enums, so the error may need another number.
void Generator::fail(const Spot& to, const Value& value)
{
    const Type* failure = to.type->failure;
    const Spot error = at(to, layouts.resultOffset(to.type, 1), failure);
    const Operand& operand = value.operands[0];
    const Type* from = operand.type;
    if (from == failure)
    {
        write(operand, error);
    }
    else
    {
        const auto sourceOf = [](const Type* type, uint32_t i)
        {
            const Variant& variant = type->enumeration->variants[i];
            return variant.origin != nullptr ? std::pair(variant.origin, variant.originIndex) : std::pair(type, i);
        };
        const Type* tag = from->enumeration->tag;
        const Spot source = isInMemory(from) ? spotOf(operand) : Spot();
        Code* number = isInMemory(from) ? load(at(source, 0, tag)) : read(operand);
        const List<Variant> variants = from->enumeration->variants;
        BasicBlock* after = block("after");
        BasicBlock* never = block("never");
        llvm::SwitchInst* choice = builder.CreateSwitch(number, never, static_cast<unsigned>(variants.size()));
        builder.SetInsertPoint(never);
        builder.CreateUnreachable();
        for (uint32_t i = 0; i < variants.size(); ++i)
        {
            const auto origin = sourceOf(from, i);
            uint32_t found = 0;
            while (sourceOf(failure, found) != origin)
            {
                ++found;
            }
            BasicBlock* chosen = block("error");
            choice->addCase(llvm::ConstantInt::get(context, *variants[i].value), chosen);
            builder.SetInsertPoint(chosen);
            for (uint32_t k = 0; k < variants[i].payload.size(); ++k)
            {
                const Type* data = variants[i].payload[k];
                copy(at(error, layouts.dataOffset(failure, found, k), data), at(source, layouts.dataOffset(from, i, k), data));
            }
            const Variant& made = failure->enumeration->variants[found];
            store(llvm::ConstantInt::get(context, *made.value), at(error, 0, failure->enumeration->tag));
            builder.CreateBr(after);
        }
        builder.SetInsertPoint(after);
    }
    store(builder.getTrue(), at(to, layouts.resultOffset(to.type, 2), program.types.boolean));
}

Code* Generator::pair(llvm::StructType* type, Code* first, Code* second)
{
    return builder.CreateInsertValue(builder.CreateInsertValue(llvm::PoisonValue::get(type), first, 0), second, 1);
}

void Generator::closure(const Spot& to, const Value& value)
{
    llvm::Function* function = codeOf(*value.function);
    if (value.operands.empty())
    {
        store(pair(pairType, function, spotOf(value.place).address), to);
        return;
    }
    // In front of the variables is the function that ends them.
    const Operand& operand = value.operands[0];
    const Type* captures = operand.type;
    const uint64_t addressSize = program.types.addressSize();
    const uint64_t alignment = std::max<uint64_t>(alignmentOf(captures).value(), addressSize);
    Code* memory = builder.CreateCall(coreFunction("allocateMemory"), {size(alignment + sizeOf(captures)), size(alignment)});
    Code* variables = moved(memory, alignment);
    builder.CreateAlignedStore(closureEnder(captures), moved(memory, alignment - addressSize), llvm::Align(addressSize));
    write(operand, {variables, captures, llvm::Align(alignment)});
    store(pair(pairType, function, variables), to);
}

void Generator::allocateMemory(const Spot& to, const Value& value)
{
    const Type* type = plain(value.type);
    const Type* element = type->element;
    llvm::Function* allocator = coreFunction(value.isChecked ? "tryAllocateMemory" : "allocateMemory");
    if (value.operands.empty())
    {
        store(builder.CreateCall(allocator, {size(sizeOf(element)), size(alignmentOf(element).value())}), to);
        return;
    }
    const Operand& operand = value.operands[0];
    const unsigned width = std::max<unsigned>(plain(operand.type)->bits, 64u);
    llvm::Type* wide = builder.getIntNTy(width);
    Code* count = builder.CreateIntCast(read(operand), wide, plain(operand.type)->isSigned);
    // No memory is that large, also if the count is negative.
    const uint64_t bytes = std::max<uint64_t>(sizeOf(element), 1);
    const uint64_t most = llvm::maxIntN(program.types.usize->bits);
    Code* isTooLarge = builder.CreateICmpUGT(count, llvm::ConstantInt::get(wide, most / bytes));
    count = builder.CreateTrunc(count, sizeType);
    Code* total = builder.CreateSelect(isTooLarge, size(most), builder.CreateMul(count, size(sizeOf(element))));
    Code* memory = builder.CreateCall(allocator, {total, size(alignmentOf(element).value())});
    store(pair(sliceType, memory, count), to);
}

Code* Generator::slice(const Value& value)
{
    Code* whole = read(value.operands[0]);
    Code* length = builder.CreateExtractValue(whole, 1);
    Code* end = length;
    if (value.operands.size() == 3)
    {
        end = position(read(value.operands[2]), value.operands[2].type, length, true);
    }
    Code* start = read(value.operands[1]);
    if (const auto* known = llvm::dyn_cast<llvm::ConstantInt>(start); known != nullptr && known->isZero())
    {
        return pair(sliceType, builder.CreateExtractValue(whole, 0), end);
    }
    start = builder.CreateIntCast(
        start, builder.getIntNTy(std::max(start->getType()->getIntegerBitWidth(), 64u)), value.operands[1].type->isSigned);
    require(builder.CreateICmpULE(start, builder.CreateZExt(end, start->getType())), "the start of the slice is out of range",
        {.firstName = "start", .first = start, .isSigned = value.operands[1].type->isSigned, .secondName = "end", .second = end});
    start = builder.CreateTrunc(start, sizeType);
    Code* offset = builder.CreateMul(start, size(sizeOf(value.type->element)), "", true, true);
    return pair(sliceType, builder.CreateInBoundsGEP(builder.getInt8Ty(), builder.CreateExtractValue(whole, 0), offset),
        builder.CreateSub(end, start, "", true));
}

void Generator::assign(const Spot& to, const Value& value)
{
    if (Code* made = compute(value))
    {
        store(made, to);
        return;
    }
    switch (value.kind)
    {
    case ValueKind::Use: write(value.operands[0], to); break;
    case ValueKind::Convert: convert(to, value); break;
    case ValueKind::Fail: fail(to, value); break;
    case ValueKind::Struct:
    {
        const StructInfo& info = *to.type->structure;
        if (info.isUnion)
        {
            clear(to);
        }
        for (uint32_t i = 0; i < value.operands.size(); ++i)
        {
            const Operand& operand = value.operands[i];
            const bool isLeftOut = operand.kind == Operand::Kind::Constant && operand.constant == nullptr;
            if (!info.isUnion || !isLeftOut)
            {
                write(operand, next(to, {StepKind::Field, i, 0, info.fields[i].type}));
            }
        }
        break;
    }
    case ValueKind::Array:
        for (uint32_t i = 0; i < value.operands.size(); ++i)
        {
            write(value.operands[i], at(to, i * sizeOf(to.type->element), to.type->element));
        }
        break;
    case ValueKind::Fill: fill(to, value.operands[0]); break;
    case ValueKind::Variant: variant(to, value); break;
    case ValueKind::Closure: closure(to, value); break;
    case ValueKind::Allocate: allocateMemory(to, value); break;
    case ValueKind::VolatileRead:
    {
        // Only numbers are read in this way.
        const Type* type = plain(to.type);
        Code* found = builder.CreateAlignedLoad(stored(type), read(value.operands[0]), alignmentOf(type), true);
        builder.CreateAlignedStore(found, to.address, to.alignment);
        break;
    }
    default: break; // Uninitialized
    }
}

Code* Generator::compute(const Value& value)
{
    const auto numberType = [&] { return plain(value.operands[0].type); };
    switch (value.kind)
    {
    case ValueKind::AddressOf:
    {
        const Spot place = spotOf(value.place);
        return value.type->is(TypeKind::Slice) && place.type->isRow() ? pair(sliceType, place.address, size(place.type->length))
                                                                      : place.address;
    }
    case ValueKind::Reborrow: return load(spotOf(value.place));
    case ValueKind::Unary: return unary(value.unary, numberType(), read(value.operands[0]));
    case ValueKind::Binary:
    {
        Code* left = read(value.operands[0]);
        Code* right = read(value.operands[1]);
        return binary(value.binary, value.operands[0].type, value.operands[1].type, left, right);
    }
    case ValueKind::Convert: return isInMemory(value.type) || isInMemory(value.operands[0].type) ? nullptr : converted(value);
    case ValueKind::Array:
    {
        if (!value.type->is(TypeKind::Vector))
        {
            return nullptr;
        }
        Code* result = llvm::PoisonValue::get(lower(value.type));
        for (size_t i = 0; i < value.operands.size(); ++i)
        {
            result = builder.CreateInsertElement(result, read(value.operands[i]), i);
        }
        return result;
    }
    case ValueKind::Variant:
        return isInMemory(value.type) ? nullptr : llvm::ConstantInt::get(context, *value.type->enumeration->variants[value.index].value);
    case ValueKind::Slice: return slice(value);
    case ValueKind::Length: return builder.CreateExtractValue(load(spotOf(value.place)), 1);
    case ValueKind::Data: return builder.CreateExtractValue(load(spotOf(value.place)), 0);
    case ValueKind::Tag: return load(at(spotOf(value.place), 0, value.type));
    case ValueKind::IsPresent:
    {
        const Spot place = spotOf(value.place);
        if (place.type->isNullable())
        {
            return builder.CreateIsNotNull(builder.CreateAlignedLoad(pointerType, place.address, place.alignment));
        }
        return load(at(place, layouts.flagOffset(place.type), program.types.boolean));
    }
    case ValueKind::IsFailure:
    {
        const Spot place = spotOf(value.place);
        return load(at(place, layouts.resultOffset(place.type, 2), program.types.boolean));
    }
    case ValueKind::Offset:
    {
        Code* start = read(value.operands[0]);
        Code* count = builder.CreateIntCast(read(value.operands[1]), sizeType, value.operands[1].type->isSigned);
        return builder.CreateGEP(builder.getInt8Ty(), start, builder.CreateMul(count, size(sizeOf(value.type->element))));
    }
    case ValueKind::MakeSlice:
    {
        Code* start = read(value.operands[0]);
        return pair(sliceType, start, builder.CreateIntCast(read(value.operands[1]), sizeType, value.operands[1].type->isSigned));
    }
    case ValueKind::SameElements:
    {
        Code* left = read(value.operands[0]);
        Code* right = read(value.operands[1]);
        const llvm::FunctionCallee compare = module->getOrInsertFunction(
            "memcmp", llvm::FunctionType::get(builder.getInt32Ty(), {pointerType, pointerType, sizeType}, false));
        Code* bytes = builder.CreateMul(builder.CreateExtractValue(left, 1), size(sizeOf(value.operands[0].type->element)), "", true, true);
        return builder.CreateIsNull(
            builder.CreateCall(compare, {builder.CreateExtractValue(left, 0), builder.CreateExtractValue(right, 0), bytes}));
    }
    default: return nullptr;
    }
}

void Generator::convert(const Spot& to, const Value& value)
{
    const Type* type = to.type;
    switch (value.conversion)
    {
    case Conversion::Wrap:
        write(value.operands[0], at(to, 0, type->element));
        store(builder.getTrue(), at(to, layouts.flagOffset(type), program.types.boolean));
        break;
    case Conversion::Succeed:
        if (!value.operands.empty())
        {
            write(value.operands[0], at(to, layouts.resultOffset(type, 0), type->element));
        }
        store(builder.getFalse(), at(to, layouts.resultOffset(type, 2), program.types.boolean));
        break;
    default:
    {
        // The same bytes as another type.
        const Type* from = value.operands[0].type;
        const Spot slot{allocate(sizeOf(from), std::max(alignmentOf(from), alignmentOf(type))), from, alignmentOf(from)};
        write(value.operands[0], slot);
        copy(to, {slot.address, type, alignmentOf(type)});
        break;
    }
    }
}

Code* Generator::converted(const Value& value)
{
    const Type* from = plain(value.operands[0].type);
    const Type* to = plain(value.type);
    Code* made = read(value.operands[0]);
    switch (value.conversion)
    {
    case Conversion::Widen: return widen(made, from, to);
    case Conversion::Cast: return cast(made, from, value.type);
    case Conversion::Truncate: return builder.CreateTrunc(made, lower(to));
    case Conversion::Implement: return pair(pairType, made, tableOf(*value.table));
    case Conversion::Relax:
        // An array that was made with a fixed length.
        return from->is(TypeKind::Pointer) && to->is(TypeKind::Slice) ? pair(sliceType, made, size(from->element->length)) : made;
    case Conversion::Reinterpret:
    {
        const Spot slot{
            allocate(std::max(sizeOf(from), sizeOf(to)), std::max(alignmentOf(from), alignmentOf(to))), from, alignmentOf(from)};
        store(made, slot);
        return load({slot.address, value.type, alignmentOf(to)});
    }
    default: return made;
    }
}

// ----------------------------------------------------------------------- traps

void Generator::require(Code* good, std::string_view message, const TrapNumbers& numbers)
{
    if (good->getType()->isVectorTy())
    {
        good = builder.CreateAndReduce(good); // Of a vector, all must be.
    }
    if (const auto* known = llvm::dyn_cast<llvm::ConstantInt>(good); known != nullptr && known->isOne())
    {
        return;
    }
    BasicBlock* bad = block("trap");
    BasicBlock* after = block("ok");
    builder.CreateCondBr(good, after, bad, llvm::MDBuilder(context).createLikelyBranchWeights());
    builder.SetInsertPoint(bad);
    trap(message, numbers);
    builder.SetInsertPoint(after);
}

void Generator::trap(std::string_view what, const TrapNumbers& numbers)
{
    const std::string message = sentence(what);
    const LineColumn place = file != nullptr ? file->lineColumn(here.begin) : LineColumn();
    const std::string path = file != nullptr ? file->path() : "";
    if (const Function* handler = program.trapHandler)
    {
        const Type* type = handler->parameters[0]->type;
        const uint64_t bytes = sizeOf(type); // This also places the fields.
        const List<Field> fields = type->structure->fields;
        const Type* number = fields[2].type;
        llvm::Constant* value = compose({{fields[0].offset, textSlice(message)}, {fields[1].offset, textSlice(path)},
                                            {fields[2].offset, llvm::ConstantInt::get(lower(number), place.line)},
                                            {fields[3].offset, llvm::ConstantInt::get(lower(number), place.column)}},
            bytes);
        builder.CreateCall(codeOf(*handler), {placeOf(value, alignmentOf(type))})->setDoesNotReturn();
        builder.CreateUnreachable();
        return;
    }
    // To keep the numbers for this can cost optimized code some of its speed.
    if (numbers.first != nullptr && file != nullptr && options.optimization == Optimization::None)
    {
        const std::string start = std::format("{}:{}:{}: The program stopped: {} ({} ", path, place.line, place.column,
            std::string_view(message).substr(0, message.size() - 1), numbers.firstName);
        const std::string between = std::format(", {} ", numbers.secondName);
        llvm::Type* wide = builder.getInt64Ty();
        builder
            .CreateCall(numbersHandler(),
                {text(start), size(start.size()), builder.CreateTrunc(numbers.first, wide), builder.getInt1(numbers.isSigned),
                    text(between), size(between.size()), builder.CreateZExtOrTrunc(numbers.second, wide)})
            ->setDoesNotReturn();
        builder.CreateUnreachable();
        return;
    }
    const std::string line = file != nullptr ? std::format("{}:{}:{}: The program stopped: {}\n", path, place.line, place.column, message)
                                             : std::format("The program stopped: {}\n", message);
    builder.CreateCall(trapHandler(), {text(line), size(line.size())})->setDoesNotReturn();
    builder.CreateUnreachable();
}

void Generator::panic(Code* message)
{
    const LineColumn place = file->lineColumn(here.begin);
    if (const Function* handler = program.trapHandler)
    {
        const Type* type = handler->parameters[0]->type;
        const Spot information = slotFor(type);
        const List<Field> fields = type->structure->fields;
        store(message, at(information, fields[0].offset, fields[0].type));
        store(textSlice(file->path()), at(information, fields[1].offset, fields[1].type));
        store(builder.getInt32(place.line), at(information, fields[2].offset, fields[2].type));
        store(builder.getInt32(place.column), at(information, fields[3].offset, fields[3].type));
        builder.CreateCall(codeOf(*handler), {information.address})->setDoesNotReturn();
        builder.CreateUnreachable();
        return;
    }
    const std::string start = std::format("{}:{}:{}: The program stopped: ", file->path(), place.line, place.column);
    builder
        .CreateCall(panicHandler(),
            {text(start), size(start.size()), builder.CreateExtractValue(message, 0), builder.CreateExtractValue(message, 1)})
        ->setDoesNotReturn();
    builder.CreateUnreachable();
}

/// Writes a message to the error output and stops.
llvm::Function* Generator::trapHandler()
{
    if (trapFunction == nullptr)
    {
        trapFunction = makeInternal(llvm::FunctionType::get(builder.getVoidTy(), {pointerType, sizeType}, false), "tempra.trap");
        trapFunction->setDoesNotReturn();
        trapFunction->addFnAttr(llvm::Attribute::Cold);
        trapFunction->addFnAttr(llvm::Attribute::NoInline);
        const Aside aside(*this, *trapFunction);
        llvm::FunctionCallee write = writeFunction();
        llvm::FunctionCallee abort = module->getOrInsertFunction("abort", llvm::FunctionType::get(builder.getVoidTy(), false));
        Code* count = builder.CreateZExtOrTrunc(trapFunction->getArg(1), write.getFunctionType()->getParamType(2));
        builder.CreateCall(write, {builder.getInt32(2), trapFunction->getArg(0), count});
        builder.CreateCall(abort)->setDoesNotReturn();
        builder.CreateUnreachable();
    }
    return trapFunction;
}

/// The same for a message in two parts.
llvm::Function* Generator::panicHandler()
{
    if (panicFunction == nullptr)
    {
        panicFunction = makeInternal(
            llvm::FunctionType::get(builder.getVoidTy(), {pointerType, sizeType, pointerType, sizeType}, false), "tempra.panic");
        panicFunction->setDoesNotReturn();
        panicFunction->addFnAttr(llvm::Attribute::Cold);
        panicFunction->addFnAttr(llvm::Attribute::NoInline);
        llvm::Function* last = trapHandler();
        const Aside aside(*this, *panicFunction);
        llvm::FunctionCallee write = writeFunction();
        for (const unsigned part : {0u, 2u})
        {
            Code* count = builder.CreateZExtOrTrunc(panicFunction->getArg(part + 1), write.getFunctionType()->getParamType(2));
            builder.CreateCall(write, {builder.getInt32(2), panicFunction->getArg(part), count});
        }
        builder.CreateCall(last, {text("\n"), size(1)})->setDoesNotReturn();
        builder.CreateUnreachable();
    }
    return panicFunction;
}

llvm::Function* Generator::numbersHandler()
{
    if (numbersFunction == nullptr)
    {
        llvm::Type* wide = builder.getInt64Ty();
        numbersFunction = makeInternal(llvm::FunctionType::get(builder.getVoidTy(),
                                           {pointerType, sizeType, wide, builder.getInt1Ty(), pointerType, sizeType, wide}, false),
            "tempra.trapNumbers");
        numbersFunction->setDoesNotReturn();
        numbersFunction->addFnAttr(llvm::Attribute::Cold);
        numbersFunction->addFnAttr(llvm::Attribute::NoInline);
        llvm::Function* last = trapHandler();
        llvm::Function* writeNumber = numberWriter();
        const Aside aside(*this, *numbersFunction);
        llvm::FunctionCallee write = writeFunction();
        const auto writeText = [&](unsigned part)
        {
            Code* count = builder.CreateZExtOrTrunc(numbersFunction->getArg(part + 1), write.getFunctionType()->getParamType(2));
            builder.CreateCall(write, {builder.getInt32(2), numbersFunction->getArg(part), count});
        };
        writeText(0);
        builder.CreateCall(writeNumber, {numbersFunction->getArg(2), numbersFunction->getArg(3)});
        writeText(4);
        builder.CreateCall(writeNumber, {numbersFunction->getArg(6), builder.getFalse()});
        builder.CreateCall(last, {text(").\n"), size(3)})->setDoesNotReturn();
        builder.CreateUnreachable();
    }
    return numbersFunction;
}

/// Writes a number in decimal digits to the error output. Nothing here may need the library.
llvm::Function* Generator::numberWriter()
{
    if (numberWriterFunction == nullptr)
    {
        llvm::Type* wide = builder.getInt64Ty();
        numberWriterFunction =
            makeInternal(llvm::FunctionType::get(builder.getVoidTy(), {wide, builder.getInt1Ty()}, false), "tempra.writeNumber");
        numberWriterFunction->addFnAttr(llvm::Attribute::Cold);
        numberWriterFunction->addFnAttr(llvm::Attribute::NoInline);
        const Aside aside(*this, *numberWriterFunction);
        constexpr uint64_t Longest = 20; // A sign and 19 digits, or 20 digits.
        Code* digits = builder.CreateAlloca(llvm::ArrayType::get(builder.getInt8Ty(), Longest));
        Code* number = numberWriterFunction->getArg(0);
        Code* isNegative = builder.CreateAnd(numberWriterFunction->getArg(1), builder.CreateICmpSLT(number, builder.getInt64(0)));
        Code* size = builder.CreateSelect(isNegative, builder.CreateNeg(number), number);
        BasicBlock* entry = builder.GetInsertBlock();
        BasicBlock* loop = BasicBlock::Create(context, "digit", numberWriterFunction);
        BasicBlock* sign = BasicBlock::Create(context, "sign", numberWriterFunction);
        BasicBlock* end = BasicBlock::Create(context, "end", numberWriterFunction);
        builder.CreateBr(loop);
        builder.SetInsertPoint(loop);
        llvm::PHINode* rest = builder.CreatePHI(wide, 2);
        llvm::PHINode* place = builder.CreatePHI(wide, 2);
        rest->addIncoming(size, entry);
        place->addIncoming(builder.getInt64(Longest), entry);
        Code* before = builder.CreateSub(place, builder.getInt64(1));
        Code* digit = builder.CreateTrunc(builder.CreateURem(rest, builder.getInt64(10)), builder.getInt8Ty());
        builder.CreateStore(builder.CreateAdd(digit, builder.getInt8('0')), builder.CreateInBoundsGEP(builder.getInt8Ty(), digits, before));
        Code* next = builder.CreateUDiv(rest, builder.getInt64(10));
        rest->addIncoming(next, loop);
        place->addIncoming(before, loop);
        builder.CreateCondBr(builder.CreateICmpEQ(next, builder.getInt64(0)), sign, loop);
        builder.SetInsertPoint(sign);
        Code* withSign = builder.CreateSub(before, builder.getInt64(1));
        BasicBlock* negative = BasicBlock::Create(context, "negative", numberWriterFunction, end);
        builder.CreateCondBr(isNegative, negative, end);
        builder.SetInsertPoint(negative);
        builder.CreateStore(builder.getInt8('-'), builder.CreateInBoundsGEP(builder.getInt8Ty(), digits, withSign));
        builder.CreateBr(end);
        builder.SetInsertPoint(end);
        llvm::PHINode* start = builder.CreatePHI(wide, 2);
        start->addIncoming(before, sign);
        start->addIncoming(withSign, negative);
        llvm::FunctionCallee write = writeFunction();
        Code* count =
            builder.CreateZExtOrTrunc(builder.CreateSub(builder.getInt64(Longest), start), write.getFunctionType()->getParamType(2));
        builder.CreateCall(write, {builder.getInt32(2), builder.CreateInBoundsGEP(builder.getInt8Ty(), digits, start), count});
        builder.CreateRetVoid();
    }
    return numberWriterFunction;
}

} // namespace tempra
