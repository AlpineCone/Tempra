#include "comptime/Machine.h"

#include "semantic/Floats.h"
#include "semantic/Module.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace tempra
{

using llvm::APInt;
using llvm::APSInt;

// ------------------------------------------------- from the program into memory

Address Machine::addressOf(const Expr& constant)
{
    if (const auto found = constants.find(&constant); found != constants.end())
    {
        return found->second;
    }
    const Layout layout = layoutOf(constant.type);
    const Address made = create(layout);
    uint64_t offset = 0;
    uint8_t* bytes = memory.find(made, offset)->bytes.get(); // These stay where they are.
    constants[&constant] = made;
    writeConstant(constant, bytes);
    return made;
}

Address Machine::zeroOf(const Type* type)
{
    const auto [found, isNew] = zeros.try_emplace(type);
    if (isNew)
    {
        const Layout layout = layoutOf(type);
        found->second = create(layout);
    }
    return found->second;
}

Address Machine::addressOf(const Global& global)
{
    if (const auto found = globals.find(&global); found != globals.end())
    {
        return found->second;
    }
    const bool isKnown = !global.isMutable && !global.isExtern && !global.isThreadLocal;
    if (isKnown && (global.value == nullptr || global.value->kind == ExprKind::Error))
    {
        stop(Evaluation::Status::Broken);
    }
    const Layout layout = layoutOf(global.type);
    const Address made = create(layout);
    globals[&global] = made;
    uint64_t offset = 0;
    Object& object = *memory.find(made, offset);
    object.global = &global;
    if (isKnown)
    {
        writeConstant(*global.value, object.bytes.get());
    }
    else
    {
        object.bytes = nullptr;
    }
    return made;
}

Address Machine::addressOfText(std::string_view text)
{
    const auto [found, isNew] = texts.try_emplace(text);
    if (isNew)
    {
        // C needs a zero at the end.
        found->second = create({text.size() + 1, 1});
        uint64_t offset = 0;
        std::ranges::copy(text, memory.find(found->second, offset)->bytes.get());
    }
    return found->second;
}

Address Machine::addressOfPlace(const Expr& place)
{
    switch (place.kind)
    {
    case ExprKind::Global: return addressOf(*place.global);
    case ExprKind::Field:
        layoutOf(place.a->type); // This places the fields.
        return addressOfPlace(*place.a) + place.a->type->structure->fields[place.index].offset;
    case ExprKind::Element: return addressOfPlace(*place.a) + place.b->integer->getZExtValue() * sizeOf(place.type);
    default: return addressOf(place);
    }
}

void Machine::writeConstant(const Expr& expr, uint8_t* to)
{
    step();
    const Type* type = expr.type;
    const auto putWords = [&](uint64_t first, uint64_t second)
    {
        storeWord(to, first);
        if (sizeOf(type) > addressSize)
        {
            storeWord(to + addressSize, second);
        }
    };
    const auto wordOf = [&](const Expr& other) { return wordAt(addressOf(other)); };
    switch (expr.kind)
    {
    case ExprKind::Integer: storeNumber(to, expr.integer->extOrTrunc(bitsOf(plain(type))), plain(type)); break;
    case ExprKind::Float: storeReal(to, *expr.real, type); break;
    case ExprKind::String: putWords(addressOfText(expr.text), expr.text.size()); break;
    case ExprKind::Function: putWords(memory.handle(type->isRaw() ? Handle::Kind::Function : Handle::Kind::Value, expr.function), 0); break;
    case ExprKind::Type: putWords(memory.handle(Handle::Kind::Type, expr.made), 0); break;
    case ExprKind::Address: putWords(addressOfPlace(*expr.a), 0); break;
    case ExprKind::GlobalAddress: putWords(addressOf(*expr.a->global) + expr.index, 0); break;
    case ExprKind::ArraySlice: putWords(addressOfPlace(*expr.a), expr.a->type->length); break;
    case ExprKind::MakeSlice: putWords(wordOf(*expr.a), wordOf(*expr.b)); break;
    case ExprKind::Table:
        putWords(expr.table != nullptr ? memory.handle(Handle::Kind::Table, expr.table)
                                       : memory.handle(Handle::Kind::Class, expr.type->element->structure),
            0);
        break;
    case ExprKind::Null: break;
    case ExprKind::Unknown: stop(Evaluation::Status::Unknown);
    case ExprKind::Error: stop(Evaluation::Status::Broken);
    case ExprKind::Struct:
    {
        sizeOf(type); // This places the fields.
        if (Layouts::hasHeader(*type->structure))
        {
            storeWord(to, memory.handle(Handle::Kind::Class, type->structure));
        }
        for (size_t i = 0; i < expr.items.size(); ++i)
        {
            const Field& field = type->structure->fields[i];
            if (expr.items[i] == nullptr)
            {
                continue;
            }
            if (field.bitCount == 0)
            {
                writeConstant(*expr.items[i], to + field.offset);
                continue;
            }
            const APInt number = expr.items[i]->integer->zextOrTrunc(field.bitCount);
            for (unsigned bit = 0; bit < field.bitCount; ++bit)
            {
                const unsigned position = field.firstBit + bit;
                to[field.offset + position / 8] |= static_cast<uint8_t>(number[bit] ? 1u << (position % 8) : 0u);
            }
        }
        break;
    }
    case ExprKind::Variant:
    {
        const EnumInfo& info = *type->enumeration;
        sizeOf(type);
        storeNumber(to, *info.variants[expr.index].value, info.tag);
        for (uint32_t i = 0; i < expr.items.size(); ++i)
        {
            writeConstant(*expr.items[i], to + setup.layouts.dataOffset(type, static_cast<uint32_t>(expr.index), i));
        }
        break;
    }
    case ExprKind::Array:
    {
        const uint64_t size = sizeOf(type->element);
        for (size_t i = 0; i < expr.items.size(); ++i)
        {
            writeConstant(*expr.items[i], to + i * size);
        }
        break;
    }
    case ExprKind::Fill:
    {
        const uint64_t size = sizeOf(type->element);
        step(size * type->length / 64);
        for (uint64_t i = 0; i < type->length; ++i)
        {
            if (i == 0)
            {
                writeConstant(*expr.a, to);
            }
            else
            {
                memory.copy(to + i * size, to, size);
            }
        }
        break;
    }
    case ExprKind::Bytes:
        std::ranges::copy(expr.text, to);
        for (size_t i = 0; i < expr.items.size(); i += 2)
        {
            writeConstant(*expr.items[i + 1], to + expr.items[i]->integer->getZExtValue());
        }
        break;
    case ExprKind::Convert:
        switch (expr.conversion)
        {
        case Conversion::Implement: putWords(wordOf(*expr.a), memory.handle(Handle::Kind::Table, expr.table)); break;
        case Conversion::Wrap:
            writeConstant(*expr.a, to);
            if (!type->isNullable())
            {
                to[setup.layouts.flagOffset(type)] = 1;
            }
            break;
        case Conversion::Succeed:
            if (sizeOf(type->element) != 0)
            {
                writeConstant(*expr.a, to + setup.layouts.resultOffset(type, 0));
            }
            break;
        case Conversion::Relax:
            if (expr.a->type->is(TypeKind::Pointer) && type->is(TypeKind::Slice))
            {
                putWords(wordOf(*expr.a), expr.a->type->element->length);
                break;
            }
            [[fallthrough]];
        default: writeConstant(*expr.a, to); break;
        }
        break;
    default: fail("this is not a constant");
    }
}

// ------------------------------------------------- from memory into the program

Expr* Machine::make(ExprKind kind, const Type* type)
{
    Expr* expr = program.arena.create<Expr>();
    expr->kind = kind;
    expr->type = type;
    expr->range = range;
    return expr;
}

Expr* Machine::numberExpr(const APSInt& number, const Type* type)
{
    Expr* expr = make(ExprKind::Integer, type);
    expr->integer = &program.integers.emplace_back(number);
    return expr;
}

Expr* Machine::sizeExpr(uint64_t number)
{
    return numberExpr(APSInt(APInt(64, number), true), program.types.usize);
}

Expr* Machine::toExpr(Address from, const Type* type)
{
    step();
    const uint64_t size = sizeOf(type);
    switch (type->kind)
    {
    case TypeKind::Bool:
    case TypeKind::Integer:
    case TypeKind::Character: return numberExpr(loadNumber(at(from, size, false), type), type);
    case TypeKind::Float:
    {
        Expr* expr = make(ExprKind::Float, type);
        expr->real = &program.reals.emplace_back(loadReal(at(from, size, false), type));
        return expr;
    }
    case TypeKind::Type:
    {
        const Handle* found = memory.handleAt(wordAt(from));
        require(found != nullptr && found->kind == Handle::Kind::Type, "the result is not a type");
        Expr* expr = make(ExprKind::Type, type);
        expr->made = static_cast<const Type*>(found->what);
        return expr;
    }
    case TypeKind::Enum: return enumExpr(from, type);
    case TypeKind::Struct: return structExpr(from, type);
    case TypeKind::Vector:
    case TypeKind::Array: return rowExpr(from, type);
    case TypeKind::Slice: return sliceExpr(from, type);
    case TypeKind::Pointer: return pointerExpr(wordAt(from), type, 1);
    case TypeKind::Function: return functionExpr(from, type);
    case TypeKind::Optional:
    {
        const bool isPresent = type->isNullable() ? wordAt(from) != 0 : readBool(from + setup.layouts.flagOffset(type));
        if (!isPresent)
        {
            return make(ExprKind::Null, type);
        }
        Expr* expr = make(ExprKind::Convert, type);
        expr->conversion = Conversion::Wrap;
        expr->a = toExpr(from, type->element);
        return expr;
    }
    case TypeKind::InterfacePointer:
    {
        const Handle* found = memory.handleAt(wordAt(from + addressSize));
        require(found != nullptr && found->kind == Handle::Kind::Table, "this pointer to an interface has no methods");
        const auto* table = static_cast<const MethodTable*>(found->what);
        Expr* expr = make(ExprKind::Convert, type);
        expr->conversion = Conversion::Implement;
        expr->table = table;
        expr->a = pointerExpr(wordAt(from), program.types.pointer(table->type, type->isMutable, type->ownership), 1);
        return expr;
    }
    case TypeKind::Void: return make(ExprKind::Null, type);
    case TypeKind::Result: fail("the result can be an error, so it needs 'catch'");
    default: fail("a value of this type cannot stay in the program");
    }
}

Expr* Machine::enumExpr(Address from, const Type* type)
{
    const EnumInfo& info = *type->enumeration;
    const APSInt number = loadNumber(at(from, sizeOf(info.tag), false), info.tag);
    const auto isIt = [&](const Variant& each) { return each.value->extOrTrunc(number.getBitWidth()) == number; };
    const auto index = static_cast<uint32_t>(std::ranges::find_if(info.variants, isIt) - info.variants.begin());
    require(index < info.variants.size(), "the result is not a value of its enum");
    Expr* expr = make(ExprKind::Variant, type);
    expr->index = index;
    std::vector<Expr*> items;
    for (uint32_t i = 0; i < info.variants[index].payload.size(); ++i)
    {
        items.push_back(toExpr(from + setup.layouts.dataOffset(type, index, i), info.variants[index].payload[i]));
    }
    expr->items = program.arena.copy(items);
    return expr;
}

Expr* Machine::structExpr(Address from, const Type* type)
{
    const StructInfo& info = *type->structure;
    const uint64_t size = sizeOf(type); // This also places the fields.
    const bool isString = info.name == "string" && info.module != nullptr && info.module->isLibrary && info.module->name == "core";
    std::vector<Expr*> items;
    Expr* expr = make(ExprKind::Struct, type);
    if (isString)
    {
        // As if it had been written as a literal, which needs no memory of its own.
        const uint64_t length = wordAt(from + info.fields[1].offset);
        const Address data = wordAt(from + info.fields[0].offset);
        Expr* text = make(ExprKind::String, info.fields[0].type);
        const char* bytes = length != 0 ? reinterpret_cast<const char*>(at(data, length, false)) : "";
        text->text = program.texts.emplace_back(bytes, length);
        items = {text, sizeExpr(length), sizeExpr(0)};
        expr->items = program.arena.copy(items);
        return expr;
    }
    const bool isPlain = !info.isForeign && !Layouts::hasHeader(info) &&
        std::ranges::none_of(info.fields, [](const Field& field) { return field.isShared || field.bitCount != 0; });
    if (!isPlain)
    {
        return bytesExpr(from, size, type);
    }
    for (const Field& field : info.fields)
    {
        items.push_back(toExpr(from + field.offset, field.type));
    }
    expr->items = program.arena.copy(items);
    return expr;
}

Expr* Machine::rowExpr(Address from, const Type* type)
{
    const uint64_t size = sizeOf(type->element);
    constexpr uint64_t many = 64;
    if (type->length > many && size != 0)
    {
        // Large arrays are often the same all over.
        const uint8_t* bytes = at(from, size * type->length, false);
        if (std::memcmp(bytes, bytes + size, size * (type->length - 1)) == 0)
        {
            Expr* expr = make(ExprKind::Fill, type);
            expr->a = toExpr(from, type->element);
            return expr;
        }
    }
    std::vector<Expr*> items;
    for (uint64_t i = 0; i < type->length; ++i)
    {
        items.push_back(toExpr(from + i * size, type->element));
    }
    Expr* expr = make(ExprKind::Array, type);
    expr->items = program.arena.copy(items);
    return expr;
}

Expr* Machine::sliceExpr(Address from, const Type* type)
{
    const Address data = wordAt(from);
    const uint64_t length = wordAt(from + addressSize);
    const Type* element = type->element;
    const bool isText = element->is(TypeKind::Character) && element->bits == 8;
    if (isText && !type->isMutable && !type->isOwned())
    {
        Expr* expr = make(ExprKind::String, type);
        const char* bytes = length != 0 ? reinterpret_cast<const char*>(at(data, length, false)) : "";
        expr->text = program.texts.emplace_back(bytes, length);
        return expr;
    }
    Expr* expr = make(ExprKind::MakeSlice, type);
    expr->a = pointerExpr(data, program.types.pointer(element, type->isMutable, type->ownership), length);
    expr->b = sizeExpr(length);
    return expr;
}

Expr* Machine::functionExpr(Address from, const Type* type)
{
    const Handle* found = memory.handleAt(wordAt(from));
    require(
        found != nullptr && (found->kind == Handle::Kind::Function || found->kind == Handle::Kind::Value), "the result is not a function");
    const auto* function = static_cast<const Function*>(found->what);
    require(function->captures.empty(), "a function that uses variables around it exists only while compiling");
    Expr* expr = make(ExprKind::Function, type);
    expr->function = const_cast<Function*>(function);
    return expr;
}

Expr* Machine::globalExpr(const Global& global, uint64_t offset, const Type* type)
{
    Expr* expr = make(ExprKind::GlobalAddress, type);
    expr->a = make(ExprKind::Global, global.type);
    expr->a->global = const_cast<Global*>(&global);
    expr->index = offset;
    return expr;
}

Global& Machine::newGlobal(const Type* type, uint64_t alignment)
{
    Global& global = program.globals.emplace_back();
    global.name = "memory";
    global.type = type;
    global.alignment = alignment;
    global.state = State::Done;
    return global;
}

Expr* Machine::pointerExpr(Address address, const Type* type, uint64_t length)
{
    const Type* element = type->element;
    if (type->isRaw() && !memory.isAddress(address))
    {
        // Only a number, as in a list without memory.
        Expr* expr = make(ExprKind::Bytes, type);
        std::string text(addressSize, '\0');
        std::memcpy(text.data(), &address, addressSize);
        expr->text = program.texts.emplace_back(std::move(text));
        return expr;
    }
    uint64_t offset = 0;
    const bool isOnStack = memory.isOnStack(address);
    const Object* object = isOnStack ? nullptr : memory.find(address, offset);
    if (object != nullptr && object->global != nullptr)
    {
        return globalExpr(*object->global, offset, type);
    }
    require(isOnStack || object != nullptr, "the result points to a value that is gone");
    const bool isBorrowed = type->ownership == Ownership::Borrowed;
    require(!isBorrowed || !type->isMutable, "the result points to memory that exists only while compiling");
    const bool isObject = element->is(TypeKind::Struct) && Layouts::hasHeader(*element->structure);
    if (isBorrowed && !element->is(TypeKind::Void) && !isObject)
    {
        // Nobody can change the values, so new ones will do.
        const Type* whole = program.types.array(element, length);
        Expr* value = toExpr(address, whole);
        Global& global = newGlobal(whole, 0);
        global.value = value;
        return globalExpr(global, 0, type);
    }
    require(!isOnStack, "the result points to a variable that is gone");
    return globalExpr(*keep(address - offset, *object), offset, type);
}

const Global* Machine::keep(Address start, const Object& object)
{
    const auto [found, isNew] = kept.try_emplace(start, nullptr);
    if (!isNew)
    {
        require(found->second != nullptr, "the result has memory that points to itself");
        return found->second;
    }
    if (object.isAllocated && !mayOwn && properties.needsDrop(wanted))
    {
        fail("the result owns memory, which only a global or a 'comptime val' can keep");
    }
    require(object.captures == nullptr, "a function that uses variables around it exists only while compiling");
    const Type* type = program.types.array(program.types.integer(8, false), object.size);
    Expr* value = bytesExpr(start, object.size, type);
    Global& global = newGlobal(type, object.alignment);
    global.value = value;
    kept[start] = &global;
    return &global;
}

Expr* Machine::bytesExpr(Address from, uint64_t size, const Type* type)
{
    step(size / addressSize);
    Expr* expr = make(ExprKind::Bytes, type);
    if (size == 0)
    {
        return expr;
    }
    const uint8_t* bytes = at(from, size, false);
    std::string text(reinterpret_cast<const char*>(bytes), size);
    std::vector<Expr*> items;
    for (uint64_t offset = 0; offset + addressSize <= size; ++offset)
    {
        uint64_t number = 0;
        std::memcpy(&number, text.data() + offset, addressSize);
        if (!memory.isAddress(number) || !memory.holdsAddress(bytes + offset))
        {
            continue;
        }
        const Type* pointer = program.types.pointer(program.types.voidType, false, Ownership::Raw);
        Expr* target = nullptr;
        if (const Handle* handle = memory.handleAt(number))
        {
            switch (handle->kind)
            {
            case Handle::Kind::Function:
            case Handle::Kind::Value:
            {
                const auto* function = static_cast<const Function*>(handle->what);
                const bool isRaw = handle->kind == Handle::Kind::Function;
                target = make(ExprKind::Function, isRaw ? program.types.withOwnership(function->type, Ownership::Raw) : function->type);
                target->function = const_cast<Function*>(function);
                break;
            }
            case Handle::Kind::Table:
                target = make(ExprKind::Table, pointer);
                target->table = static_cast<const MethodTable*>(handle->what);
                break;
            case Handle::Kind::Class:
                target =
                    make(ExprKind::Table, program.types.pointer(static_cast<const StructInfo*>(handle->what)->type, false, Ownership::Raw));
                break;
            case Handle::Kind::Type: fail("a value of this type cannot stay in the program");
            }
        }
        else
        {
            uint64_t inside = 0;
            const Object* object = memory.isOnStack(number) ? nullptr : memory.find(number, inside);
            if (object == nullptr && memory.isNoted)
            {
                continue; // Some other number of the same size.
            }
            require(object != nullptr, "the result points to a value that is gone");
            const Global* global = object->global != nullptr ? object->global : keep(number - inside, *object);
            target = globalExpr(*global, inside, pointer);
        }
        std::memset(text.data() + offset, 0, addressSize);
        items.push_back(sizeExpr(offset));
        items.push_back(target);
        offset += addressSize - 1;
    }
    expr->text = program.texts.emplace_back(std::move(text));
    expr->items = program.arena.copy(items);
    return expr;
}

} // namespace tempra
