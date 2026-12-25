#include "comptime/Machine.h"

#include "middle/Glue.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <utility>

namespace tempra
{

namespace
{

constexpr std::string_view OutOfRange = "the index is out of range";

bool hasPlace(const Action& action)
{
    return action.place.variable != None || action.place.global != nullptr;
}

} // namespace

// ---------------------------------------------------------------------- memory

uint64_t Machine::wordAt(Address address)
{
    uint64_t result = 0;
    std::memcpy(&result, at(address, addressSize, false), addressSize);
    return result;
}

void Machine::putWord(Address address, uint64_t value)
{
    storeWord(at(address, addressSize, true), value);
}

void Machine::storeWord(uint8_t* to, uint64_t value)
{
    std::memcpy(to, &value, addressSize);
    memory.forget(to, addressSize);
    memory.note(to, value);
}

void Machine::putPair(const Spot& to, uint64_t first, uint64_t second)
{
    putWord(to.address, first);
    putWord(to.address + addressSize, second);
}

bool Machine::readBool(Address address)
{
    return (*at(address, 1, false) & 1) != 0;
}

void Machine::putBool(const Spot& to, bool value)
{
    putNumber(to, APInt(1, value));
}

void Machine::putNumber(const Spot& to, const APInt& number)
{
    const Type* type = plain(to.type);
    if (to.bits == nullptr)
    {
        storeNumber(at(to.address, sizeOf(type), true), number, type);
        return;
    }
    std::vector<uint8_t> bytes(sizeOf(type));
    storeNumber(bytes.data(), number, type);
    put(to, bytes.data());
}

const uint8_t* Machine::look(const Spot& spot, std::vector<uint8_t>& scratch)
{
    if (spot.bits == nullptr)
    {
        const uint64_t size = sizeOf(spot.type);
        scratch.assign(1, 0);
        return size == 0 ? scratch.data() : at(spot.address, size, false);
    }
    const Field& field = *spot.bits;
    const Type* type = plain(field.type);
    const uint8_t* bytes = at(spot.address + field.offset, (field.firstBit + field.bitCount + 7) / 8, false);
    APInt number(field.bitCount, 0);
    for (unsigned i = 0; i < field.bitCount; ++i)
    {
        const unsigned position = field.firstBit + i;
        number.setBitVal(i, (bytes[position / 8] >> (position % 8) & 1) != 0);
    }
    scratch.resize(sizeOf(type));
    storeNumber(scratch.data(), type->isSigned ? number.sextOrTrunc(bitsOf(type)) : number.zextOrTrunc(bitsOf(type)), type);
    return scratch.data();
}

void Machine::put(const Spot& spot, const uint8_t* bytes)
{
    if (spot.bits == nullptr)
    {
        const uint64_t size = sizeOf(spot.type);
        if (size != 0)
        {
            memory.copy(at(spot.address, size, true), bytes, size);
        }
        return;
    }
    const Field& field = *spot.bits;
    const APSInt number = loadNumber(bytes, plain(field.type));
    if (!fitsBits(number, field))
    {
        fail(std::format("the value does not fit in the {} bits of '{}'", field.bitCount, field.name));
    }
    uint8_t* to = at(spot.address + field.offset, (field.firstBit + field.bitCount + 7) / 8, true);
    for (unsigned i = 0; i < field.bitCount; ++i)
    {
        const unsigned position = field.firstBit + i;
        const auto bit = static_cast<uint8_t>(1u << (position % 8));
        const bool isSet = i < number.getBitWidth() && number[i];
        to[position / 8] = static_cast<uint8_t>(isSet ? to[position / 8] | bit : to[position / 8] & ~bit);
    }
}

void Machine::copy(const Spot& to, const Spot& from)
{
    step(sizeOf(to.type) / 64);
    std::vector<uint8_t> scratch;
    put(to, look(from, scratch));
}

// ---------------------------------------------------------------------- places

Machine::Spot Machine::spotOf(uint32_t variable)
{
    const Frame& frame = frames.back();
    const Variable& found = frame.code->graph->variables[variable];
    return {.address = found.isPlaceOfCaller ? frame.object : frame.base + frame.code->offsets[variable], .type = found.type};
}

Machine::Spot Machine::spotOf(const Place& place)
{
    Spot result = place.global != nullptr ? Spot{.address = addressOf(*place.global), .type = place.global->type} : spotOf(place.variable);
    for (const Step& each : place.steps)
    {
        result = next(result, each);
    }
    return result;
}

Machine::Spot Machine::spotOf(const Operand& operand)
{
    if (operand.kind != Operand::Kind::Constant)
    {
        return spotOf(operand.place);
    }
    return {.address = operand.constant != nullptr ? addressOf(*operand.constant) : zeroOf(operand.type), .type = operand.type};
}

Machine::Spot Machine::next(const Spot& base, const Step& step)
{
    const auto part = [&](uint64_t offset) { return Spot{.address = base.address + offset, .type = step.type}; };
    switch (step.kind)
    {
    case StepKind::Follow:
    {
        const Type* type = base.type->isNullable() ? base.type->element : base.type;
        Spot result{.address = wordAt(base.address), .type = step.type};
        if (type->is(TypeKind::Slice))
        {
            result.isRun = true;
            result.length = wordAt(base.address + addressSize);
        }
        return result;
    }
    case StepKind::Field:
    {
        layoutOf(base.type); // This places the fields.
        const Field& field = base.type->structure->fields[step.index];
        if (field.bitCount != 0)
        {
            return {.address = base.address, .type = field.type, .bits = &field};
        }
        return part(field.offset);
    }
    case StepKind::Element: return elementOf(base, step.index, step.type);
    case StepKind::Index:
    {
        const Spot index = spotOf(step.index);
        const Type* type = plain(index.type);
        const APSInt number = loadNumber(at(index.address, sizeOf(type), false), type);
        return elementOf(base, position(number, base.isRun ? base.length : base.type->length, OutOfRange), step.type);
    }
    case StepKind::Data: return part(setup.layouts.dataOffset(base.type, step.variant, step.index));
    case StepKind::Success: return part(setup.layouts.resultOffset(base.type, 0));
    case StepKind::Failure: return part(setup.layouts.resultOffset(base.type, 1));
    case StepKind::Some:
    case StepKind::Base: return part(0);
    }
    return base;
}

Machine::Spot Machine::elementOf(const Spot& base, uint64_t index, const Type* type)
{
    require(index < (base.isRun ? base.length : base.type->length), OutOfRange);
    return {.address = base.address + index * sizeOf(type), .type = type};
}

uint64_t Machine::position(const APSInt& index, uint64_t length, std::string_view problem)
{
    require(!index.isNegative() && index.getActiveBits() <= 64 && index.getZExtValue() < length, problem);
    return index.getZExtValue();
}

llvm::APSInt Machine::numberIn(const Operand& operand)
{
    const Type* type = plain(operand.type);
    if (operand.kind == Operand::Kind::Constant && operand.constant != nullptr && operand.constant->kind == ExprKind::Integer)
    {
        return APSInt(operand.constant->integer->extOrTrunc(bitsOf(type)), !type->isSigned);
    }
    std::vector<uint8_t> scratch;
    return loadNumber(look(spotOf(operand), scratch), type);
}

std::string Machine::textIn(const Operand& operand)
{
    const Spot text = spotOf(operand);
    const uint64_t length = wordAt(text.address + addressSize);
    if (length == 0)
    {
        return {};
    }
    return {reinterpret_cast<const char*>(at(wordAt(text.address), length, false)), length};
}

// ----------------------------------------------------------------------- steps

void Machine::act(const Action& action)
{
    switch (action.kind)
    {
    case ActionKind::Assign:
        if (hasPlace(action))
        {
            if (const Spot to = spotOf(action.place); sizeOf(to.type) != 0)
            {
                assign(to, action.value);
            }
        }
        break;
    case ActionKind::Call: callFrom(action); break;
    case ActionKind::Drop: drop(action); break;
    case ActionKind::SetClass:
    {
        const Spot object = spotOf(action.place);
        const StructInfo& info = *object.type->structure;
        if (Layouts::hasHeader(info))
        {
            putWord(object.address, memory.handle(Handle::Kind::Class, &info));
        }
        break;
    }
    case ActionKind::ReleaseMemory: release(wordAt(spotOf(action.place).address)); break;
    case ActionKind::VolatileWrite: fail("volatile memory exists only when the program runs");
    case ActionKind::Assembly: fail("assembly cannot run while compiling");
    case ActionKind::Begin:
    case ActionKind::End:
    case ActionKind::Forget:
    case ActionKind::Initialize:
    case ActionKind::Require:
    case ActionKind::Disarm: break;
    }
}

void Machine::leave(const Exit& exit)
{
    Frame& frame = frames.back();
    uint32_t target = 0;
    switch (exit.kind)
    {
    case ExitKind::Branch: target = readBool(spotOf(exit.operand).address) ? 0 : 1; break;
    case ExitKind::Switch:
    {
        const APSInt number = numberIn(exit.operand);
        const auto isWanted = [&](const APSInt& each) { return each.extOrTrunc(number.getBitWidth()) == number; };
        target = static_cast<uint32_t>(std::ranges::find_if(exit.numbers, isWanted) - exit.numbers.begin());
        break;
    }
    case ExitKind::Panic: fail(textIn(exit.operand));
    case ExitKind::Unreachable: fail("it gets to code that cannot be reached");
    default: break;
    }
    frame.block = exit.targets[target];
    frame.action = 0;
}

// ------------------------------------------------------------------------ ends

void Machine::dropExactly(const Type* type, Address object, Address released)
{
    if (properties.needsDrop(type))
    {
        enter(glueOf(GlueKind::Drop, type), {{.address = object}}, {}, released);
    }
    else if (released != 0)
    {
        release(released);
    }
}

void Machine::drop(const Action& action)
{
    const Spot place = spotOf(action.place);
    const Type* type = place.type;
    // What is known when the program runs, instead of the type of the pointer.
    const auto exactly = [&](const Type* known, Address object)
    { return known->is(TypeKind::Struct) && Layouts::hasHeader(*known->structure) ? classOf(object).type : known; };
    const auto tableAt = [&](Address pointer)
    {
        const Handle* found = memory.handleAt(wordAt(pointer + addressSize));
        require(found != nullptr && found->kind == Handle::Kind::Table, "this pointer to an interface has no methods");
        return static_cast<const MethodTable*>(found->what)->type;
    };
    if (type->is(TypeKind::Interface))
    {
        // In place, through the pointer that leads there.
        Place pointer = action.place;
        pointer.steps.pop_back();
        dropExactly(exactly(tableAt(spotOf(pointer).address), place.address), place.address, 0);
        return;
    }
    if (type->is(TypeKind::Struct) && !action.place.steps.empty() && action.place.steps.back().kind == StepKind::Follow)
    {
        dropExactly(exactly(type, place.address), place.address, 0);
        return;
    }
    if (!isEndedByTable(type))
    {
        dropExactly(type, place.address, 0);
        return;
    }
    if (!type->is(TypeKind::Function))
    {
        const Address object = wordAt(place.address);
        const Type* known = type->is(TypeKind::InterfacePointer) ? tableAt(place.address) : type->element;
        dropExactly(exactly(known, object), object, object);
        return;
    }
    if (const Address variables = wordAt(place.address + addressSize); variables != 0)
    {
        uint64_t offset = 0;
        const Object* object = memory.find(variables, offset);
        require(object != nullptr && object->captures != nullptr, "the variables of this function are gone");
        dropExactly(object->captures, variables, variables);
    }
}

// ----------------------------------------------------------------------- calls

void Machine::callFrom(const Action& action)
{
    const Call& call = action.call[0];
    Spot to;
    if (hasPlace(action))
    {
        to = spotOf(action.place);
    }
    std::vector<Argument> arguments;
    for (const Operand& operand : call.arguments)
    {
        arguments.push_back({.from = spotOf(operand)});
    }
    switch (call.kind)
    {
    case CallKind::Glue:
        if (call.glue == GlueKind::Drop && !properties.needsDrop(call.type))
        {
            return;
        }
        enter(glueOf(call.glue, call.type), arguments, to);
        return;
    case CallKind::Direct: this->call(*call.function, std::move(arguments), to); return;
    case CallKind::Pointer:
    {
        const Spot callee = spotOf(call.callee);
        const Handle* found = memory.handleAt(wordAt(callee.address));
        require(found != nullptr && (found->kind == Handle::Kind::Function || found->kind == Handle::Kind::Value),
            "there is no function at this address");
        const auto& function = *static_cast<const Function*>(found->what);
        if (!function.captures.empty())
        {
            arguments.insert(arguments.begin(), {.address = wordAt(callee.address + addressSize)});
        }
        this->call(function, std::move(arguments), to);
        return;
    }
    case CallKind::Interface:
    case CallKind::Virtual: break;
    }
    // The object decides which method it is.
    const Address object = wordAt(arguments[0].from.address);
    const Function* method = nullptr;
    if (call.kind == CallKind::Interface)
    {
        const Handle* found = memory.handleAt(wordAt(arguments[0].from.address + addressSize));
        require(found != nullptr && found->kind == Handle::Kind::Table, "this pointer to an interface has no methods");
        method = static_cast<const MethodTable*>(found->what)->methods[call.slot];
        if (method != nullptr && method->isVirtual)
        {
            method = classOf(object).slots[method->slot];
        }
    }
    else
    {
        method = classOf(object).slots[call.slot];
    }
    require(method != nullptr, "this method cannot be called through an interface");
    arguments[0] = {.address = object};
    Address released = 0;
    const Type* type = method->owner->type;
    if (method->self->mode == PassMode::Take && !(type->is(TypeKind::Struct) && type->structure->isClass))
    {
        // It takes the value, and nobody needs the memory where it was.
        arguments[0] = {.from = {.address = object, .type = type}};
        released = object;
    }
    this->call(*method, std::move(arguments), to, released);
}

// ---------------------------------------------------------------------- values

void Machine::assign(const Spot& to, const Value& value)
{
    const auto operand = [&](size_t i) -> const Operand& { return value.operands[i]; };
    const auto part = [&](uint64_t offset, const Type* type) { return Spot{.address = to.address + offset, .type = type}; };
    switch (value.kind)
    {
    case ValueKind::Use: copy(to, spotOf(operand(0))); break;
    case ValueKind::AddressOf:
    {
        const Spot place = spotOf(value.place);
        if (value.type->is(TypeKind::Slice) && place.type->isRow())
        {
            putPair(to, place.address, place.type->length);
        }
        else
        {
            putWord(to.address, place.address);
        }
        break;
    }
    case ValueKind::Reborrow: copy(to, spotOf(value.place)); break;
    case ValueKind::Unary: unary(to, value); break;
    case ValueKind::Binary: binary(to, value); break;
    case ValueKind::Convert: convert(to, value); break;
    case ValueKind::Fail: fail(to, value); break;
    case ValueKind::Struct:
        layoutOf(to.type); // This places the fields.
        for (uint32_t i = 0; i < value.operands.size(); ++i)
        {
            const Field& field = to.type->structure->fields[i];
            const bool isLeftOut = operand(i).kind == Operand::Kind::Constant && operand(i).constant == nullptr;
            if (!isLeftOut || !to.type->structure->isUnion)
            {
                copy(next(to, {StepKind::Field, i, 0, field.type}), spotOf(operand(i)));
            }
        }
        break;
    case ValueKind::Array:
        for (size_t i = 0; i < value.operands.size(); ++i)
        {
            copy(part(i * sizeOf(to.type->element), to.type->element), spotOf(operand(i)));
        }
        break;
    case ValueKind::Fill:
    {
        const uint64_t size = sizeOf(to.type->element);
        const Spot from = spotOf(operand(0));
        step(to.type->length * size / 64);
        for (uint64_t i = 0; i < to.type->length && size != 0; ++i)
        {
            uint8_t* target = at(to.address + i * size, size, true);
            memory.copy(target, at(from.address, size, false), size);
        }
        break;
    }
    case ValueKind::Variant:
    {
        const EnumInfo& info = *to.type->enumeration;
        const Variant& variant = info.variants[value.index];
        for (uint32_t i = 0; i < value.operands.size(); ++i)
        {
            copy(part(setup.layouts.dataOffset(to.type, value.index, i), variant.payload[i]), spotOf(operand(i)));
        }
        putNumber({.address = to.address, .type = info.tag, .bits = to.bits}, *variant.value);
        break;
    }
    case ValueKind::Closure:
    {
        const Address function = memory.handle(Handle::Kind::Value, value.function);
        if (value.operands.empty())
        {
            putPair(to, function, spotOf(value.place).address);
            break;
        }
        const Spot from = spotOf(operand(0));
        const Layout layout = layoutOf(from.type);
        const Address variables = allocate(layout.size, layout.alignment);
        uint64_t offset = 0;
        memory.find(variables, offset)->captures = from.type;
        copy({.address = variables, .type = from.type}, from);
        putPair(to, function, variables);
        break;
    }
    case ValueKind::Slice: slice(to, value); break;
    case ValueKind::Length: putWord(to.address, wordAt(spotOf(value.place).address + addressSize)); break;
    case ValueKind::Data: putWord(to.address, wordAt(spotOf(value.place).address)); break;
    case ValueKind::Tag:
    {
        std::vector<uint8_t> scratch;
        Spot place = spotOf(value.place);
        place.type = value.type;
        put(to, look(place, scratch));
        break;
    }
    case ValueKind::IsPresent:
    {
        const Spot place = spotOf(value.place);
        putBool(to, place.type->isNullable() ? wordAt(place.address) != 0 : readBool(place.address + setup.layouts.flagOffset(place.type)));
        break;
    }
    case ValueKind::IsFailure:
    {
        const Spot place = spotOf(value.place);
        putBool(to, readBool(place.address + setup.layouts.resultOffset(place.type, 2)));
        break;
    }
    case ValueKind::Offset:
    {
        const uint64_t count = numberIn(operand(1)).extOrTrunc(64).getZExtValue();
        putWord(to.address, wordAt(spotOf(operand(0)).address) + count * sizeOf(value.type->element));
        break;
    }
    case ValueKind::MakeSlice: putPair(to, wordAt(spotOf(operand(0)).address), numberIn(operand(1)).extOrTrunc(64).getZExtValue()); break;
    case ValueKind::SameElements:
    {
        const Spot left = spotOf(operand(0));
        const Spot right = spotOf(operand(1));
        const uint64_t size = wordAt(left.address + addressSize) * sizeOf(operand(0).type->element);
        step(size / 64);
        putBool(to, size == 0 || std::memcmp(at(wordAt(left.address), size, false), at(wordAt(right.address), size, false), size) == 0);
        break;
    }
    case ValueKind::Allocate: allocateFor(to, value); break;
    case ValueKind::VolatileRead: fail("volatile memory exists only when the program runs");
    case ValueKind::Uninitialized: break;
    }
}

void Machine::convert(const Spot& to, const Value& value)
{
    const Type* type = to.type;
    const auto part = [&](uint64_t offset, const Type* which) { return Spot{.address = to.address + offset, .type = which}; };
    switch (value.conversion)
    {
    case Conversion::Widen:
    case Conversion::Cast:
    case Conversion::Truncate: convertNumbers(to, value); return;
    case Conversion::Wrap:
        if (type->isNullable())
        {
            break;
        }
        copy(part(0, type->element), spotOf(value.operands[0]));
        putBool(part(setup.layouts.flagOffset(type), program.types.boolean), true);
        return;
    case Conversion::Succeed:
        if (!value.operands.empty())
        {
            copy(part(setup.layouts.resultOffset(type, 0), type->element), spotOf(value.operands[0]));
        }
        putBool(part(setup.layouts.resultOffset(type, 2), program.types.boolean), false);
        return;
    case Conversion::Implement:
        putPair(to, wordAt(spotOf(value.operands[0]).address), memory.handle(Handle::Kind::Table, value.table));
        return;
    case Conversion::Relax:
    {
        const Type* from = value.operands[0].type;
        if (from->is(TypeKind::Pointer) && type->is(TypeKind::Slice))
        {
            putPair(to, wordAt(spotOf(value.operands[0]).address), from->element->length);
            return;
        }
        break;
    }
    default: break;
    }
    Spot from = spotOf(value.operands[0]);
    from.type = type; // The same bytes.
    copy(to, from);
}

/// Makes a result with an error. A set of errors has the variants of several
/// enums, so the error may need another number.
void Machine::fail(const Spot& to, const Value& value)
{
    const Type* failure = to.type->failure;
    const Address error = to.address + setup.layouts.resultOffset(to.type, 1);
    const Type* from = value.operands[0].type;
    const Spot source = spotOf(value.operands[0]);
    if (from == failure)
    {
        copy({.address = error, .type = failure}, source);
    }
    else
    {
        const auto sourceOf = [](const Type* type, uint32_t i)
        {
            const Variant& variant = type->enumeration->variants[i];
            return variant.origin != nullptr ? std::pair(variant.origin, variant.originIndex) : std::pair(type, i);
        };
        const Type* tag = from->enumeration->tag;
        const APSInt number = loadNumber(at(source.address, sizeOf(tag), false), tag);
        const List<Variant> variants = from->enumeration->variants;
        const auto isIt = [&](const Variant& each) { return each.value->extOrTrunc(number.getBitWidth()) == number; };
        const auto i = static_cast<uint32_t>(std::ranges::find_if(variants, isIt) - variants.begin());
        require(i < variants.size(), "this error is not a value of its enum");
        uint32_t found = 0;
        while (sourceOf(failure, found) != sourceOf(from, i))
        {
            ++found;
        }
        for (uint32_t k = 0; k < variants[i].payload.size(); ++k)
        {
            const Type* data = variants[i].payload[k];
            copy({.address = error + setup.layouts.dataOffset(failure, found, k), .type = data},
                {.address = source.address + setup.layouts.dataOffset(from, i, k), .type = data});
        }
        putNumber({.address = error, .type = failure->enumeration->tag}, *failure->enumeration->variants[found].value);
    }
    putBool({.address = to.address + setup.layouts.resultOffset(to.type, 2), .type = program.types.boolean}, true);
}

void Machine::allocateFor(const Spot& to, const Value& value)
{
    const Type* type = value.type->is(TypeKind::Optional) ? value.type->element : value.type;
    const Layout element = layoutOf(type->element);
    if (value.operands.empty())
    {
        putWord(to.address, allocate(element.size, element.alignment));
        return;
    }
    const APSInt count = numberIn(value.operands[0]);
    const uint64_t most = llvm::maxIntN(static_cast<int64_t>(addressSize * 8)) / std::max<uint64_t>(element.size, 1);
    if (count.isNegative() || count.getActiveBits() > 63 || count.getZExtValue() > most)
    {
        require(value.isChecked, "there is no more memory");
        putPair(to, 0, 0);
        return;
    }
    putPair(to, allocate(count.getZExtValue() * element.size, element.alignment), count.getZExtValue());
}

void Machine::slice(const Spot& to, const Value& value)
{
    const Spot whole = spotOf(value.operands[0]);
    const Address data = wordAt(whole.address);
    uint64_t end = wordAt(whole.address + addressSize);
    const auto upTo = [&](uint64_t length) { return length == UINT64_MAX ? length : length + 1; };
    if (value.operands.size() == 3)
    {
        end = position(numberIn(value.operands[2]), upTo(end), "the end of the slice is out of range");
    }
    const uint64_t start = position(numberIn(value.operands[1]), upTo(end), "the start of the slice is out of range");
    putPair(to, data + start * sizeOf(value.type->element), end - start);
}

} // namespace tempra
