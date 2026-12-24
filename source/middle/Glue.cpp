#include "middle/Glue.h"

#include "middle/Writer.h"
#include "semantic/Layout.h"
#include "semantic/Module.h"

#include <algorithm>
#include <bit>

namespace tempra
{

namespace
{

/// Whether the values of a type are the same exactly if their bytes are.
bool hasBytes(const Type* type)
{
    return type->is(TypeKind::Bool) ||
        ((type->is(TypeKind::Integer) || type->is(TypeKind::Character)) && std::has_single_bit(type->bits) && type->bits >= 8);
}

const Function* methodOf(const Type* type, std::string_view name, size_t parameterCount)
{
    const TypeInfo* info = type == nullptr ? nullptr
        : type->is(TypeKind::Struct)       ? static_cast<const TypeInfo*>(type->structure)
        : type->is(TypeKind::Enum)         ? type->enumeration
                                           : nullptr;
    if (info == nullptr || !info->methods.contains(name))
    {
        return nullptr;
    }
    const auto& all = info->methods.at(name);
    const auto method = std::ranges::find_if(all,
        [&](const Function* each)
        {
            return each->parameters.size() == parameterCount && !each->isStatic &&
                (each->declaration == nullptr || each->declaration->generics.empty()) &&
                std::ranges::all_of(each->parameters, [&](const Local* one) { return one->type == type && one->mode == PassMode::Read; });
        });
    return method != all.end() ? *method : nullptr;
}

/// The method that gives the items of a type that can be used like a slice,
/// and has no `==` of its own.
const Function* viewOf(const Type* type)
{
    const bool isSequence = std::ranges::any_of(
        type->structure->interfaces, [](const TypeInfo* one) { return one->name.starts_with("Sequence<") && one->module->name == "core"; });
    return isSequence && equalityOf(type) == nullptr ? methodOf(type, "view", 0) : nullptr;
}

class GlueWriter : Writer
{
public:
    GlueWriter(Program& program, Properties& properties, const Type* type) : Writer(program, properties), type(type) {}

    std::unique_ptr<Graph> drop()
    {
        auto result = start("drop ", program.types.voidType, 1, true);
        dropParts(followed(1));
        finish(ExitKind::Return);
        return result;
    }

    std::unique_ptr<Graph> equal()
    {
        auto result = start("equal ", program.types.boolean, 2, false);
        different = newBlock();
        sameParts(followed(1), followed(2));
        give(true);
        enter(different);
        give(false);
        return result;
    }

    std::unique_ptr<Graph> hash()
    {
        auto result = start("hash ", uint64, 1, false);
        assign(variablePlace(0), value(ValueKind::Use, uint64, {number(0, uint64)}));
        hashParts(followed(1));
        finish(ExitKind::Return);
        return result;
    }

private:
    const Type* type;
    const Type* uint64 = program.types.find("uint64");
    uint32_t different = None; ///< Where it goes when two values are not equal.

    std::unique_ptr<Graph> start(std::string_view name, const Type* result, size_t count, bool isMutable)
    {
        auto made = std::make_unique<Graph>();
        graph = made.get();
        graph->name = std::string(name) + toString(type);
        enter(newBlock());
        declare({.type = result, .range = here, .isMutable = true});
        for (size_t i = 0; i < count; ++i)
        {
            graph->parameters.push_back(
                declare({.type = program.types.pointer(type, isMutable), .range = here, .isParameter = true, .isAddress = true}));
        }
        return made;
    }

    Place followed(uint32_t parameter) { return follow(variablePlace(parameter), graph->variables[parameter].type); }

    void give(bool result)
    {
        assign(variablePlace(0), value(ValueKind::Use, program.types.boolean, {number(result, program.types.boolean)}));
        finish(ExitKind::Return);
    }

    Operand address(const Place& place, bool isMutable)
    {
        const Type* pointer = program.types.pointer(typeOf(place), isMutable);
        const Place result = fresh(pointer);
        Value made = value(ValueKind::AddressOf, pointer);
        made.place = place;
        made.isMutable = isMutable;
        assign(result, std::move(made));
        return move(result, pointer);
    }

    /// Does something for every number below a length.
    template <typename Body>
    void loop(const Operand& length, const Body& body)
    {
        const Type* usize = program.types.usize;
        const Place index = fresh(usize);
        assign(index, value(ValueKind::Use, usize, {number(0, usize)}));
        const uint32_t test = newBlock();
        jump(test);
        enter(test);
        const auto [inside, after] = branch(calculate(BinaryOperator::Less, program.types.boolean, copy(index, usize), length));
        enter(inside);
        body(index.variable);
        Value next = value(ValueKind::Binary, usize, {copy(index, usize), number(1, usize)});
        next.binary = BinaryOperator::WrapAdd;
        assign(index, std::move(next));
        jump(test);
        enter(after);
    }

    // ---- the end of a value

    void dropPart(const Place& place)
    {
        if (properties.needsDrop(typeOf(place)))
        {
            add(ActionKind::Drop, place).isCertain = true;
        }
    }

    void dropParts(const Place& whole)
    {
        const Type* usize = program.types.usize;
        switch (type->kind)
        {
        case TypeKind::Pointer:
            dropPart(follow(whole, type));
            add(ActionKind::ReleaseMemory, whole);
            break;
        case TypeKind::Slice:
            if (properties.needsDrop(type->element))
            {
                loop(copy(ask(ValueKind::Length, usize, whole), usize),
                    [&](uint32_t index) { dropPart(with(follow(whole, type), {StepKind::Index, index, 0, type->element})); });
            }
            add(ActionKind::ReleaseMemory, whole);
            break;
        case TypeKind::Array:
            loop(number(type->length, usize), [&](uint32_t index) { dropPart(with(whole, {StepKind::Index, index, 0, type->element})); });
            break;
        case TypeKind::Optional:
        {
            const auto [present, absent] = branch(ask(ValueKind::IsPresent, program.types.boolean, whole));
            enter(present);
            dropPart(with(whole, {StepKind::Some, 0, 0, type->element}));
            jump(absent);
            enter(absent);
            break;
        }
        case TypeKind::Result:
        {
            const auto [bad, good] = branch(ask(ValueKind::IsFailure, program.types.boolean, whole));
            const uint32_t after = newBlock();
            enter(bad);
            dropPart(with(whole, {StepKind::Failure, 0, 0, type->failure}));
            jump(after);
            enter(good);
            if (!type->element->is(TypeKind::Void))
            {
                dropPart(with(whole, {StepKind::Success, 0, 0, type->element}));
            }
            jump(after);
            enter(after);
            break;
        }
        case TypeKind::Struct: dropObject(whole); break;
        case TypeKind::Enum:
            forVariants(copy(ask(ValueKind::Tag, type->enumeration->tag, whole), type->enumeration->tag),
                [&](uint32_t variant, uint32_t index, const Type* data) { dropPart(with(whole, {StepKind::Data, index, variant, data})); });
            break;
        default: break;
        }
    }

    void dropObject(const Place& whole)
    {
        const StructInfo& info = *type->structure;
        if (info.destructor != nullptr)
        {
            Call call;
            call.function = info.destructor;
            call.arguments.push_back(address(whole, true));
            add(ActionKind::Call).call.push_back(std::move(call));
        }
        if (info.isForeign)
        {
            return; // C++ also ends the parts.
        }
        for (size_t i = info.fields.size(); i-- > info.inheritedFields;)
        {
            if (!info.fields[i].isShared)
            {
                dropPart(with(whole, {StepKind::Field, static_cast<uint32_t>(i), 0, info.fields[i].type}));
            }
        }
        if (info.base != nullptr)
        {
            // From here on, it is only what its base class has made.
            const Place base = with(whole, {StepKind::Base, 0, 0, info.base->type});
            add(ActionKind::SetClass, base);
            Call call;
            call.kind = CallKind::Glue;
            call.type = info.base->type;
            call.arguments.push_back(address(base, true));
            add(ActionKind::Call).call.push_back(std::move(call));
        }
    }

    /// Does something for each value in the data of a variant.
    template <typename Body>
    void forVariants(Operand tag, const Body& body)
    {
        const uint32_t start = current;
        const uint32_t after = newBlock();
        std::vector<llvm::APSInt> numbers;
        std::vector<uint32_t> targets;
        const List<Variant> variants = type->enumeration->variants;
        for (uint32_t i = 0; i < variants.size(); ++i)
        {
            if (variants[i].payload.empty())
            {
                continue;
            }
            numbers.push_back(*variants[i].value);
            targets.push_back(newBlock());
            enter(targets.back());
            for (uint32_t k = 0; k < variants[i].payload.size(); ++k)
            {
                body(i, k, variants[i].payload[k]);
            }
            jump(after);
        }
        targets.push_back(after);
        enter(start);
        finish(ExitKind::Switch, std::move(targets), std::move(tag));
        graph->blocks[start].exit.numbers = std::move(numbers);
        enter(after);
    }

    // ---- equal values

    void require(const Place& condition)
    {
        const uint32_t next = newBlock();
        finish(ExitKind::Branch, {next, different}, copy(condition, program.types.boolean));
        enter(next);
    }

    /// Goes on only if two parts are equal.
    void samePart(const Place& left, const Place& right)
    {
        const Type* part = typeOf(left);
        if (isCompared(part))
        {
            require(calculate(BinaryOperator::Equal, program.types.boolean, copy(left, part), copy(right, part)));
            return;
        }
        const Place result = fresh(program.types.boolean);
        Call call;
        call.function = equalityOf(part);
        call.kind = call.function != nullptr ? CallKind::Direct : CallKind::Glue;
        call.glue = GlueKind::Equal;
        call.type = part;
        call.arguments = {address(left, false), address(right, false)};
        add(ActionKind::Call, result).call.push_back(std::move(call));
        require(result);
    }

    void sameParts(const Place& left, const Place& right)
    {
        const Type* boolean = program.types.boolean;
        const Type* usize = program.types.usize;
        switch (type->kind)
        {
        case TypeKind::Slice:
        {
            const Place length = ask(ValueKind::Length, usize, left);
            require(calculate(BinaryOperator::Equal, boolean, copy(length, usize), copy(ask(ValueKind::Length, usize, right), usize)));
            const Type* element = type->element;
            if (hasBytes(element))
            {
                const Place same = fresh(boolean);
                assign(same, value(ValueKind::SameElements, boolean, {copy(left, type), copy(right, type)}));
                require(same);
                break;
            }
            loop(copy(length, usize),
                [&](uint32_t index)
                {
                    const Step step{StepKind::Index, index, 0, element};
                    samePart(with(follow(left, type), step), with(follow(right, type), step));
                });
            break;
        }
        case TypeKind::Array:
            loop(number(type->length, usize),
                [&](uint32_t index)
                {
                    const Step step{StepKind::Index, index, 0, type->element};
                    samePart(with(left, step), with(right, step));
                });
            break;
        case TypeKind::Optional:
        {
            const Place isLeft = ask(ValueKind::IsPresent, boolean, left);
            const Place isRight = ask(ValueKind::IsPresent, boolean, right);
            require(calculate(BinaryOperator::Equal, boolean, copy(isLeft, boolean), copy(isRight, boolean)));
            const auto [present, absent] = branch(isLeft);
            enter(present);
            const Step step{StepKind::Some, 0, 0, type->element};
            samePart(with(left, step), with(right, step));
            jump(absent);
            enter(absent);
            break;
        }
        case TypeKind::Struct:
        {
            if (const Function* view = viewOf(type))
            {
                samePart(viewed(*view, left), viewed(*view, right));
                break;
            }
            const List<Field> fields = type->structure->fields;
            for (uint32_t i = 0; i < fields.size(); ++i)
            {
                const Step step{StepKind::Field, i, 0, fields[i].type};
                samePart(with(left, step), with(right, step));
            }
            break;
        }
        case TypeKind::Enum:
        {
            const Type* tag = type->enumeration->tag;
            const Place found = ask(ValueKind::Tag, tag, left);
            require(calculate(BinaryOperator::Equal, boolean, copy(found, tag), copy(ask(ValueKind::Tag, tag, right), tag)));
            forVariants(copy(found, tag),
                [&](uint32_t variant, uint32_t index, const Type* data)
                {
                    const Step step{StepKind::Data, index, variant, data};
                    samePart(with(left, step), with(right, step));
                });
            break;
        }
        default: break;
        }
    }

    /// The items of an object that can be used like a slice.
    Place viewed(const Function& view, const Place& whole)
    {
        const Place result = fresh(view.result);
        Call call;
        call.function = &view;
        call.arguments.push_back(address(whole, false));
        add(ActionKind::Call, result).call.push_back(std::move(call));
        return result;
    }

    // ---- a number for a value

    /// Puts another number into the result.
    void mix(Operand number)
    {
        const Place result = variablePlace(0);
        Call call;
        call.function = &program.coreFunction("mixHash");
        call.arguments = {copy(result, uint64), std::move(number)};
        add(ActionKind::Call, result).call.push_back(std::move(call));
    }

    Place converted(const Place& from, const Type* fromType, Conversion conversion, const Type* toType)
    {
        Value made = value(ValueKind::Convert, toType, {copy(from, fromType)});
        made.conversion = conversion;
        const Place result = fresh(toType);
        assign(result, std::move(made));
        return result;
    }

    void mixInteger(const Place& place, const Type* integer)
    {
        if (integer->bits <= 64)
        {
            const Type* wide = program.types.find("int128");
            mix(copy(converted(converted(place, integer, Conversion::Widen, wide), wide, Conversion::Truncate, uint64), uint64));
            return;
        }
        for (uint32_t start = 0; start < integer->bits; start += 64)
        {
            const Place moved = calculate(BinaryOperator::ShiftRight, integer, copy(place, integer), number(start, integer));
            mix(copy(converted(moved, integer, Conversion::Truncate, uint64), uint64));
        }
    }

    void hashPart(const Place& place)
    {
        const Type* part = typeOf(place);
        switch (part->kind)
        {
        case TypeKind::Integer: mixInteger(place, part); return;
        case TypeKind::Bool:
        case TypeKind::Character: mix(copy(converted(place, part, Conversion::Cast, uint64), uint64)); return;
        case TypeKind::Pointer:
        {
            const Type* usize = program.types.usize;
            mixInteger(converted(place, part, Conversion::Reinterpret, usize), usize);
            return;
        }
        default: break;
        }
        const Place result = fresh(uint64);
        Call call;
        call.function = methodOf(type == part ? nullptr : part, "hash", 0);
        call.kind = call.function != nullptr ? CallKind::Direct : CallKind::Glue;
        call.glue = GlueKind::Hash;
        call.type = part;
        call.arguments.push_back(address(place, false));
        add(ActionKind::Call, result).call.push_back(std::move(call));
        mix(copy(result, uint64));
    }

    void hashParts(const Place& whole)
    {
        const Type* usize = program.types.usize;
        switch (type->kind)
        {
        case TypeKind::Slice:
        {
            const Place length = ask(ValueKind::Length, usize, whole);
            if (hasBytes(type->element))
            {
                const Type* pointer = program.types.pointer(type->element, false, Ownership::Raw);
                Call call;
                call.function = &program.coreFunction("hashBytes");
                const Type* anything = call.function->parameters[0]->type;
                const Place start = ask(ValueKind::Data, pointer, whole);
                const Place size =
                    calculate(BinaryOperator::WrapMultiply, usize, copy(length, usize), number(type->element->bits / 8, usize));
                call.arguments = {copy(converted(start, pointer, Conversion::Relax, anything), anything), copy(size, usize)};
                add(ActionKind::Call, variablePlace(0)).call.push_back(std::move(call));
                break;
            }
            mixInteger(length, usize);
            loop(copy(length, usize),
                [&](uint32_t index) { hashPart(with(follow(whole, type), {StepKind::Index, index, 0, type->element})); });
            break;
        }
        case TypeKind::Array:
            loop(number(type->length, usize), [&](uint32_t index) { hashPart(with(whole, {StepKind::Index, index, 0, type->element})); });
            break;
        case TypeKind::Optional:
        {
            const Place isPresent = ask(ValueKind::IsPresent, program.types.boolean, whole);
            hashPart(isPresent);
            const auto [present, absent] = branch(isPresent);
            enter(present);
            hashPart(with(whole, {StepKind::Some, 0, 0, type->element}));
            jump(absent);
            enter(absent);
            break;
        }
        case TypeKind::Struct:
        {
            const Function* own = methodOf(type, "hash", 0);
            const Function* view = own != nullptr ? nullptr : viewOf(type);
            if (own != nullptr)
            {
                Call call;
                call.function = own;
                call.arguments.push_back(address(whole, false));
                add(ActionKind::Call, variablePlace(0)).call.push_back(std::move(call));
                break;
            }
            if (view != nullptr)
            {
                hashPart(viewed(*view, whole));
                break;
            }
            const List<Field> fields = type->structure->fields;
            for (uint32_t i = 0; i < fields.size(); ++i)
            {
                hashPart(with(whole, {StepKind::Field, i, 0, fields[i].type}));
            }
            break;
        }
        case TypeKind::Enum:
        {
            const Type* tag = type->enumeration->tag;
            const Place found = ask(ValueKind::Tag, tag, whole);
            hashPart(found);
            forVariants(copy(found, tag),
                [&](uint32_t variant, uint32_t index, const Type* data) { hashPart(with(whole, {StepKind::Data, index, variant, data})); });
            break;
        }
        default: hashPart(whole); break;
        }
    }
};

} // namespace

bool isCompared(const Type* type)
{
    const bool isPlainEnum = type->is(TypeKind::Enum) && !type->enumeration->hasPayload;
    return Properties::isScalar(type) || isPlainEnum || type->is(TypeKind::Vector) || type->is(TypeKind::Pointer) ||
        (type->is(TypeKind::Function) && type->isRaw());
}

bool isEndedByTable(const Type* type)
{
    if (type->is(TypeKind::InterfacePointer) || type->is(TypeKind::Function))
    {
        return true;
    }
    return type->is(TypeKind::Pointer) && type->element->is(TypeKind::Struct) && Layouts::hasHeader(*type->element->structure);
}

const Function* equalityOf(const Type* type)
{
    return methodOf(type, "==", 1);
}

std::unique_ptr<Graph> buildGlue(Program& program, Properties& properties, GlueKind kind, const Type* type)
{
    GlueWriter writer(program, properties, type);
    return kind == GlueKind::Drop ? writer.drop() : kind == GlueKind::Equal ? writer.equal() : writer.hash();
}

} // namespace tempra
