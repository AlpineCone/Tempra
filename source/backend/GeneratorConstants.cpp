#include "backend/Generator.h"

#include "semantic/Floats.h"
#include "semantic/Module.h"

#include <algorithm>
#include <bit>
#include <format>

namespace tempra
{

llvm::GlobalVariable* Generator::text(std::string_view bytes)
{
    if (const auto found = strings.find(bytes); found != strings.end())
    {
        return found->second;
    }
    llvm::Constant* data = llvm::ConstantDataArray::getString(context, llvm::StringRef(bytes), true);
    auto* made = new llvm::GlobalVariable(*module, data->getType(), true, llvm::GlobalValue::PrivateLinkage, data, "text");
    made->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    made->setAlignment(llvm::Align(1));
    strings.emplace(bytes, made);
    return made;
}

llvm::Constant* Generator::textSlice(std::string_view bytes)
{
    return llvm::ConstantStruct::get(sliceType, {text(bytes), size(bytes.size())});
}

llvm::Constant* Generator::compose(std::vector<Part> parts, uint64_t size)
{
    std::ranges::stable_sort(parts, {}, &Part::offset);
    std::vector<llvm::Constant*> pieces;
    uint64_t end = 0;
    const auto pad = [&](uint64_t to)
    {
        if (to > end)
        {
            pieces.push_back(llvm::Constant::getNullValue(llvm::ArrayType::get(builder.getInt8Ty(), to - end)));
            end = to;
        }
    };
    for (const Part& part : parts)
    {
        pad(part.offset);
        pieces.push_back(part.value);
        end += layout.getTypeAllocSize(part.value->getType());
    }
    pad(size);
    return llvm::ConstantStruct::getAnon(context, pieces, true);
}

llvm::Function* Generator::doorForWindows(const Function& function)
{
    llvm::Function*& made = doorsForWindows[&function];
    if (made != nullptr)
    {
        return made;
    }
    llvm::Function* const inner = codeOf(function);
    made = makeInternal(inner->getFunctionType(), function.linkName + suffixFor(function) + ".door");
    made->setCallingConv(llvm::CallingConv::X86_StdCall);
    made->setAttributes(attributesInC(signatureOf(function), 0));
    const Aside aside(*this, *made);
    std::vector<Code*> arguments;
    for (llvm::Argument& argument : made->args())
    {
        arguments.push_back(&argument);
    }
    llvm::CallInst* const call = builder.CreateCall(inner, arguments);
    call->setCallingConv(inner->getCallingConv());
    made->getReturnType()->isVoidTy() ? builder.CreateRetVoid() : builder.CreateRet(call);
    return made;
}

llvm::Constant* Generator::functionValue(const Function& function, const Type* type)
{
    if (type->isRaw())
    {
        const bool isOfWindows = function.type != nullptr && function.type->isOfWindows;
        return type->isOfWindows && !isOfWindows ? doorForWindows(function) : addressOf(function);
    }
    return llvm::ConstantStruct::get(pairType, {thunkOf(function), llvm::ConstantPointerNull::get(pointerType)});
}

llvm::Constant* Generator::constant(const Expr& expr)
{
    const Type* type = plain(expr.type);
    switch (expr.kind)
    {
    case ExprKind::Integer: return llvm::ConstantInt::get(lower(type), expr.integer->extOrTrunc(type->bits));
    case ExprKind::Float: return llvm::ConstantFP::get(lower(type), *expr.real);
    case ExprKind::String: return type->is(TypeKind::Slice) ? textSlice(expr.text) : text(expr.text);
    case ExprKind::Function: return functionValue(*expr.function, type);
    case ExprKind::Address: return constantAddress(*expr.a);
    case ExprKind::GlobalAddress:
        return llvm::ConstantExpr::getInBoundsGetElementPtr(builder.getInt8Ty(), globalOf(*expr.a->global), size(expr.index));
    case ExprKind::Table: return expr.table != nullptr ? tableOf(*expr.table) : tableOf(*type->element->structure);
    case ExprKind::ArraySlice: return llvm::ConstantStruct::get(sliceType, {constantAddress(*expr.a), size(expr.a->type->length)});
    case ExprKind::MakeSlice: return llvm::ConstantStruct::get(sliceType, {constant(*expr.a), constant(*expr.b)});
    case ExprKind::Variant: return llvm::ConstantInt::get(lower(type), *expr.type->enumeration->variants[expr.index].value);
    case ExprKind::Array:
    {
        std::vector<llvm::Constant*> elements;
        for (const Expr* item : expr.items)
        {
            elements.push_back(constant(*item));
        }
        return llvm::ConstantVector::get(elements);
    }
    case ExprKind::Fill:
        return llvm::ConstantVector::getSplat(llvm::ElementCount::getFixed(static_cast<unsigned>(type->length)), constant(*expr.a));
    case ExprKind::Convert:
        if (expr.conversion == Conversion::Implement)
        {
            return llvm::ConstantStruct::get(pairType, {constant(*expr.a), tableOf(*expr.table)});
        }
        return constant(*expr.a);
    default: return llvm::Constant::getNullValue(lower(type));
    }
}

llvm::Constant* Generator::storedConstant(llvm::Constant* value, const Type* type)
{
    type = plain(type);
    const Type* lane = laneOf(type);
    const auto widened = [&](llvm::Constant* each) -> llvm::Constant*
    {
        if (lane->is(TypeKind::Float) && !hasFormat(lane))
        {
            return llvm::ConstantInt::get(
                context, packedBits(llvm::cast<llvm::ConstantFP>(each)->getValueAPF(), lane).zext(static_cast<unsigned>(sizeOf(lane) * 8)));
        }
        if (const auto* number = llvm::dyn_cast<llvm::ConstantInt>(each))
        {
            const auto bits = static_cast<unsigned>(sizeOf(lane) * 8);
            return llvm::ConstantInt::get(context, lane->isSigned ? number->getValue().sext(bits) : number->getValue().zext(bits));
        }
        return each;
    };
    if (!type->is(TypeKind::Vector))
    {
        return widened(value);
    }
    std::vector<llvm::Constant*> lanes;
    for (unsigned i = 0; i < type->length; ++i)
    {
        lanes.push_back(widened(value->getAggregateElement(i)));
    }
    return llvm::ConstantVector::get(lanes);
}

llvm::Constant* Generator::structBytes(const Expr& expr)
{
    const uint64_t whole = sizeOf(expr.type); // This also places the fields.
    const List<Field> fields = expr.type->structure->fields;
    std::vector<Part> parts;
    std::map<uint64_t, uint8_t> bytes;
    if (Layouts::hasHeader(*expr.type->structure))
    {
        parts.push_back({0, tableOf(*expr.type->structure)});
    }
    for (size_t i = 0; i < expr.items.size(); ++i)
    {
        const Field& field = fields[i];
        if (expr.items[i] == nullptr)
        {
            continue;
        }
        if (field.bitCount == 0)
        {
            parts.push_back({field.offset, bytesOf(*expr.items[i])});
            continue;
        }
        // Bit-fields can share a byte.
        const APInt number = llvm::cast<llvm::ConstantInt>(constant(*expr.items[i]))->getValue().zextOrTrunc(field.bitCount);
        for (unsigned bit = 0; bit < field.bitCount; ++bit)
        {
            const unsigned position = field.firstBit + bit;
            bytes[field.offset + position / 8] |= static_cast<uint8_t>(number[bit] ? 1u << (position % 8) : 0u);
        }
    }
    for (const auto& [offset, byte] : bytes)
    {
        parts.push_back({offset, builder.getInt8(byte)});
    }
    return compose(std::move(parts), whole);
}

llvm::Constant* Generator::bytesOf(const Expr& expr)
{
    const Type* type = expr.type;
    if (!isInMemory(type))
    {
        return compose({{0, storedConstant(constant(expr), type)}}, sizeOf(type));
    }
    switch (expr.kind)
    {
    case ExprKind::Struct: return structBytes(expr);
    case ExprKind::Variant:
    {
        const EnumInfo& info = *type->enumeration;
        const auto index = static_cast<uint32_t>(expr.index);
        std::vector<Part> parts{{0, storedConstant(llvm::ConstantInt::get(lower(info.tag), *info.variants[index].value), info.tag)}};
        for (uint32_t i = 0; i < expr.items.size(); ++i)
        {
            parts.push_back({layouts.dataOffset(type, index, i), bytesOf(*expr.items[i])});
        }
        return compose(std::move(parts), sizeOf(type));
    }
    case ExprKind::Array:
    {
        std::vector<Part> parts;
        for (size_t i = 0; i < expr.items.size(); ++i)
        {
            parts.push_back({i * sizeOf(type->element), bytesOf(*expr.items[i])});
        }
        const bool isUniform =
            std::ranges::all_of(parts, [&](const Part& part) { return part.value->getType() == parts[0].value->getType(); });
        if (isUniform && !parts.empty())
        {
            std::vector<llvm::Constant*> elements;
            std::ranges::transform(parts, std::back_inserter(elements), &Part::value);
            return llvm::ConstantArray::get(llvm::ArrayType::get(elements[0]->getType(), elements.size()), elements);
        }
        return compose(std::move(parts), sizeOf(type));
    }
    case ExprKind::Bytes:
    {
        std::vector<Part> parts;
        size_t start = 0;
        const auto addBytes = [&](size_t end)
        {
            if (end > start)
            {
                parts.push_back(
                    {start, llvm::ConstantDataArray::getString(context, llvm::StringRef(expr.text.substr(start, end - start)), false)});
            }
        };
        for (size_t i = 0; i < expr.items.size(); i += 2)
        {
            const Expr& item = *expr.items[i + 1];
            const auto offset = static_cast<size_t>(expr.items[i]->integer->getZExtValue());
            addBytes(offset);
            const bool isValue = item.kind == ExprKind::Function && !item.type->isRaw();
            parts.push_back({offset, isValue ? thunkOf(*item.function) : constant(item)});
            start = offset + program.types.addressSize();
        }
        addBytes(expr.text.size());
        return compose(std::move(parts), sizeOf(type));
    }
    case ExprKind::Fill:
    {
        llvm::Constant* value = bytesOf(*expr.a);
        llvm::ArrayType* array = llvm::ArrayType::get(value->getType(), type->length);
        return value->isNullValue()
            ? llvm::Constant::getNullValue(array)
            : llvm::ConstantArray::get(array, std::vector<llvm::Constant*>(static_cast<size_t>(type->length), value));
    }
    case ExprKind::Convert:
        if (expr.conversion == Conversion::Wrap)
        {
            return compose({{0, bytesOf(*expr.a)}, {layouts.flagOffset(type), builder.getInt8(1)}}, sizeOf(type));
        }
        if (expr.conversion == Conversion::Succeed && !isNothing(type->element))
        {
            return compose({{layouts.resultOffset(type, 0), bytesOf(*expr.a)}}, sizeOf(type));
        }
        if (expr.conversion != Conversion::Succeed)
        {
            return bytesOf(*expr.a);
        }
        break;
    default: break;
    }
    return llvm::Constant::getNullValue(llvm::ArrayType::get(builder.getInt8Ty(), sizeOf(type)));
}

llvm::Constant* Generator::constantAddress(const Expr& place)
{
    if (place.kind == ExprKind::Global)
    {
        return globalOf(*place.global);
    }
    if (place.kind != ExprKind::Element && place.kind != ExprKind::Field)
    {
        return placeOf(bytesOf(place), alignmentOf(place.type));
    }
    const Type* type = place.a->type;
    layouts.of(type); // This places the fields.
    const uint64_t offset = place.kind == ExprKind::Element ? place.b->integer->getZExtValue() * sizeOf(type->element)
                                                            : type->structure->fields[place.index].offset;
    return llvm::ConstantExpr::getInBoundsGetElementPtr(builder.getInt8Ty(), constantAddress(*place.a), size(offset));
}

/// Memory with bytes that nobody changes.
llvm::GlobalVariable* Generator::placeOf(llvm::Constant* bytes, llvm::Align alignment)
{
    llvm::GlobalVariable*& made = constantPlaces[bytes];
    if (made == nullptr)
    {
        made = new llvm::GlobalVariable(*module, bytes->getType(), true, llvm::GlobalValue::PrivateLinkage, bytes, "constant");
        made->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
        made->setAlignment(alignment);
    }
    if (made->getAlign().valueOrOne() < alignment)
    {
        made->setAlignment(alignment);
    }
    return made;
}

llvm::GlobalVariable* Generator::globalOf(const Global& global)
{
    if (const auto known = globals.find(&global); known != globals.end())
    {
        return known->second;
    }
    if (global.isExtern)
    {
        llvm::GlobalVariable* outside = module->getNamedGlobal(global.linkName);
        if (outside == nullptr)
        {
            outside = new llvm::GlobalVariable(*module, llvm::ArrayType::get(builder.getInt8Ty(), sizeOf(global.type)),
                !global.isMutable && !mayChangeQuietly(global.type), llvm::GlobalValue::ExternalLinkage, nullptr, global.linkName);
            outside->setAlignment(alignmentOf(global.type));
            outside->setThreadLocal(global.isThreadLocal);
        }
        return globals[&global] = outside;
    }
    // The value can hold the addresses of other globals, which are made first.
    // The checker reports values that depend on themselves.
    llvm::Constant* value = bytesOf(*global.value);
    auto* made = new llvm::GlobalVariable(*module, value->getType(), !global.isMutable && !mayChangeQuietly(global.type),
        llvm::GlobalValue::InternalLinkage, value,
        std::format("{}.{}", global.module != nullptr ? global.module->name : "tempra", global.name));
    homes[made] = {global.module != nullptr ? std::string_view(global.module->name) : "", false};
    made->setAlignment(std::max(alignmentOf(global.type), llvm::Align(std::max<uint64_t>(global.alignment, 1))));
    made->setThreadLocal(global.isThreadLocal);
    if (global.isExported)
    {
        if (llvm::GlobalVariable* known = module->getNamedGlobal(global.linkName))
        {
            known->replaceAllUsesWith(made);
            known->eraseFromParent();
        }
        made->setName(global.linkName);
        made->setLinkage(llvm::GlobalValue::ExternalLinkage);
        giveOut(*made, global.access);
    }
    if (debugUnit != nullptr && global.declaration != nullptr && global.module != nullptr)
    {
        const SourceFile* source = global.module->file.get();
        const uint32_t start = global.module->tree.source.tokens[global.declaration->name.token].range.begin;
        made->addDebugInfo(debug.createGlobalVariableExpression(debugUnit, llvm::StringRef(global.name), "", debugFileOf(source),
            source->lineColumn(start).line, debugType(global.type), !global.isExported));
    }
    if (!global.section.empty())
    {
        made->setSection(global.section);
        placed.push_back(made);
    }
    return globals[&global] = made;
}

} // namespace tempra
