#include "backend/Generator.h"

#include "semantic/LibraryFiles.h"

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>

#include <algorithm>
#include <format>

namespace tempra
{

namespace
{

/// Those that the compiler added have a name with a number.
bool isShown(const Variable& variable)
{
    return variable.local != nullptr && !variable.name.empty() && !variable.name.contains('#');
}

} // namespace

void Generator::startDebugInfo()
{
    if (!options.hasDebugInfo)
    {
        return;
    }
    debugUnit = debug.createCompileUnit(llvm::DISourceLanguageName(llvm::dwarf::DW_LANG_C11), debugFileOf(program.file), "tempra",
        options.optimization != Optimization::None, "", 0);
    module->addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
    if (module->getTargetTriple().isWindowsMSVCEnvironment())
    {
        module->addModuleFlag(llvm::Module::Warning, "CodeView", 1);
    }
    else
    {
        module->addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
    }
}

/// The owner is needed at the first call, if the file belongs to one.
llvm::DIFile* Generator::debugFileOf(const SourceFile* source, const Module* owner)
{
    llvm::DIFile*& result = debugFiles[source];
    if (result == nullptr)
    {
        llvm::SmallString<256> path(owner != nullptr && owner->file.get() == source ? pathOf(*owner) : source->path());
        llvm::sys::fs::make_absolute(path);
        result = debug.createFile(llvm::sys::path::filename(path), llvm::sys::path::parent_path(path));
    }
    return result;
}

void Generator::startDebugScope(const Function& function)
{
    if (debugUnit == nullptr)
    {
        return;
    }
    llvm::DIFile* debugFile = debugFileOf(function.file, function.module);
    const unsigned line = function.file->lineColumn(function.body->range.begin).line;
    const std::string name =
        function.owner != nullptr ? std::format("{}.{}", function.owner->name, function.name) : std::string(function.name);
    auto flags = llvm::DISubprogram::SPFlagDefinition;
    if (options.optimization != Optimization::None)
    {
        flags |= llvm::DISubprogram::SPFlagOptimized;
    }
    llvm::DISubprogram* made = debug.createFunction(
        debugFile, name, "", debugFile, line, debugSignature(function.type), line, llvm::DINode::FlagPrototyped, flags);
    debugScope = made;
    code->setSubprogram(made);
    // Each variable is shown from its declaration to the end of the block that it is in.
    debugBlocks = {{.range = {0, UINT32_MAX}, .variable = 0, .parent = 0, .scope = made}};
    for (uint32_t i = 1; i < graph->variables.size(); ++i)
    {
        const Variable& variable = graph->variables[i];
        if (isShown(variable) && variable.scope.end != 0)
        {
            debugBlocks.push_back({.range = variable.scope, .variable = i, .parent = 0, .scope = nullptr});
        }
    }
    std::ranges::stable_sort(debugBlocks.begin() + 1, debugBlocks.end(), {}, [](const DebugBlock& each) { return each.range.begin; });
    for (uint32_t i = 1; i < debugBlocks.size(); ++i)
    {
        uint32_t parent = i - 1;
        while (debugBlocks[parent].range.end < debugBlocks[i].range.end)
        {
            parent = debugBlocks[parent].parent;
        }
        debugBlocks[i].parent = parent;
    }
}

/// The innermost part that a place in the text belongs to.
llvm::DIScope* Generator::debugScopeAt(uint32_t offset)
{
    const auto after = std::ranges::upper_bound(debugBlocks, offset, {}, [](const DebugBlock& each) { return each.range.begin; });
    auto index = after == debugBlocks.begin() ? 0 : static_cast<uint32_t>(after - debugBlocks.begin() - 1);
    while (index != 0 && offset >= debugBlocks[index].range.end)
    {
        index = debugBlocks[index].parent;
    }
    return debugScopeOf(index);
}

/// The part of the function where a variable is known.
uint32_t Generator::blockOf(uint32_t variable) const
{
    const auto found = std::ranges::find(debugBlocks, variable, &DebugBlock::variable);
    return found == debugBlocks.end() ? 0 : static_cast<uint32_t>(found - debugBlocks.begin());
}

llvm::DIScope* Generator::debugScopeOf(uint32_t index)
{
    DebugBlock& block = debugBlocks[index];
    if (block.scope == nullptr)
    {
        const LineColumn place = file->lineColumn(block.range.begin);
        block.scope = debug.createLexicalBlock(debugScopeOf(block.parent), debugFileOf(file), place.line, place.column);
    }
    return block.scope;
}

void Generator::setLocation(SourceRange range)
{
    here = range;
    if (debugScope != nullptr)
    {
        const LineColumn place = file->lineColumn(range.begin);
        builder.SetCurrentDebugLocation(llvm::DILocation::get(context, place.line, place.column, debugScopeAt(range.begin)));
    }
}

void Generator::showVariable(uint32_t variable)
{
    const Variable& shown = graph->variables[variable];
    if (debugScope == nullptr || !isShown(shown) || places[variable] == nullptr)
    {
        return;
    }
    const Type* type =
        shown.isAddress && shown.type->element != nullptr && shown.type->is(TypeKind::Pointer) ? shown.type->element : shown.type;
    const bool isFollowed = type != shown.type;
    const LineColumn place = file->lineColumn(shown.range.begin);
    llvm::DIFile* debugFile = debugFileOf(file);
    llvm::DIScope* scope = shown.isParameter ? debugScope : debugScopeOf(blockOf(variable));
    unsigned number = 0;
    if (shown.isParameter)
    {
        number = static_cast<unsigned>(std::ranges::find(graph->parameters, variable) - graph->parameters.begin()) + 1;
    }
    llvm::DILocalVariable* made = shown.isParameter
        ? debug.createParameterVariable(scope, shown.name, number, debugFile, place.line, debugType(type), true)
        : debug.createAutoVariable(scope, shown.name, debugFile, place.line, debugType(type), true);
    llvm::DIExpression* way = isFollowed ? debug.createExpression({llvm::dwarf::DW_OP_deref}) : debug.createExpression();
    debug.insertDeclare(
        places[variable], made, way, llvm::DILocation::get(context, place.line, place.column, scope), builder.GetInsertBlock());
}

llvm::DISubroutineType* Generator::debugSignature(const Type* type)
{
    std::vector<llvm::Metadata*> parts{debugType(type->element)};
    for (const Type* parameter : type->parameters)
    {
        parts.push_back(debugType(parameter));
    }
    return debug.createSubroutineType(debug.getOrCreateTypeArray(parts));
}

/// How a debugger shows a type. Null for void.
llvm::DIType* Generator::debugType(const Type* type)
{
    if (const auto known = debugTypes.find(type); known != debugTypes.end())
    {
        return known->second;
    }
    const std::string name = toString(type);
    const auto basic = [&](unsigned encoding) { return debug.createBasicType(name, sizeOf(type) * 8, encoding); };
    llvm::DIType* result = nullptr;
    switch (type->kind)
    {
    case TypeKind::Bool: result = basic(llvm::dwarf::DW_ATE_boolean); break;
    case TypeKind::Integer: result = basic(type->isSigned ? llvm::dwarf::DW_ATE_signed : llvm::dwarf::DW_ATE_unsigned); break;
    case TypeKind::Float: result = basic(llvm::dwarf::DW_ATE_float); break;
    case TypeKind::Character: result = basic(type->bits == 8 ? llvm::dwarf::DW_ATE_unsigned_char : llvm::dwarf::DW_ATE_UTF); break;
    case TypeKind::Pointer:
        // What it points to may lead back here.
        if (type->element->is(TypeKind::Struct) || type->element->is(TypeKind::Enum))
        {
            debugType(type->element);
        }
        result = debug.createPointerType(debugType(type->element), program.types.usize->bits);
        break;
    case TypeKind::Array:
    case TypeKind::Vector:
    {
        const llvm::DINodeArray range = debug.getOrCreateArray({debug.getOrCreateSubrange(0, static_cast<int64_t>(type->length))});
        const auto bits = static_cast<uint32_t>(alignmentOf(type).value() * 8);
        result = type->is(TypeKind::Array) ? debug.createArrayType(sizeOf(type) * 8, bits, debugType(type->element), range)
                                           : debug.createVectorType(sizeOf(type) * 8, bits, debugType(type->element), range);
        break;
    }
    case TypeKind::Enum:
        if (type->enumeration->hasPayload)
        {
            return debugStruct(type);
        }
        result = debugTag(type);
        break;
    case TypeKind::Optional:
        if (!type->isNullable())
        {
            return debugStruct(type);
        }
        result = debugType(type->element);
        break;
    case TypeKind::Function:
        if (!type->isRaw())
        {
            return debugStruct(type);
        }
        result = debug.createPointerType(debugSignature(type), program.types.usize->bits);
        break;
    case TypeKind::Slice:
    case TypeKind::InterfacePointer:
    case TypeKind::Result:
    case TypeKind::Struct: return debugStruct(type);
    default: break;
    }
    return debugTypes[type] = result;
}

/// The names of an enum without its data.
llvm::DIType* Generator::debugTag(const Type* type)
{
    std::vector<llvm::Metadata*> names;
    for (const Variant& variant : type->enumeration->variants)
    {
        names.push_back(debug.createEnumerator(variant.name, llvm::APSInt(*variant.value, !type->enumeration->tag->isSigned)));
    }
    const uint64_t bits = sizeOf(type->enumeration->tag) * 8;
    return debug.createEnumerationType(debugUnit, toString(type), nullptr, 0, bits, static_cast<uint32_t>(bits),
        debug.getOrCreateArray(names), debugType(type->enumeration->tag));
}

/// The types with several parts.
llvm::DIType* Generator::debugStruct(const Type* type)
{
    const std::string name = toString(type);
    const auto bits = static_cast<uint32_t>(alignmentOf(type).value() * 8);
    const auto structOf = [&](const std::string& title, uint64_t bytes)
    { return debug.createStructType(debugUnit, title, nullptr, 0, bytes * 8, bits, llvm::DINode::FlagZero, nullptr, {}); };
    const bool isUnion = type->is(TypeKind::Struct) && type->structure->isUnion;
    llvm::DICompositeType* whole = isUnion
        ? debug.createUnionType(debugUnit, name, nullptr, 0, sizeOf(type) * 8, bits, llvm::DINode::FlagZero, {})
        : structOf(name, sizeOf(type));
    debugTypes[type] = whole; // The parts may lead back here.
    std::vector<llvm::Metadata*> parts;
    const auto member = [&](llvm::DICompositeType* owner, std::string_view title, llvm::DIType* partType, uint64_t bytes, uint64_t offset) {
        return debug.createMemberType(
            owner, llvm::StringRef(title), nullptr, 0, bytes * 8, 0, offset * 8, llvm::DINode::FlagZero, partType);
    };
    const auto add = [&](std::string_view title, llvm::DIType* partType, uint64_t bytes, uint64_t offset)
    { parts.push_back(member(whole, title, partType, bytes, offset)); };
    const uint32_t addressBits = program.types.usize->bits;
    const uint64_t addressSize = program.types.addressSize();
    llvm::DIType* const address = debug.createPointerType(nullptr, addressBits);
    llvm::DIType* const flag = debugType(program.types.boolean);
    switch (type->kind)
    {
    case TypeKind::Slice:
        add("pointer", debug.createPointerType(debugType(type->element), addressBits), addressSize, 0);
        add("length", debugType(program.types.usize), addressSize, addressSize);
        break;
    case TypeKind::Function:
        add("function", address, addressSize, 0);
        add("variables", address, addressSize, addressSize);
        break;
    case TypeKind::InterfacePointer:
        add("value", address, addressSize, 0);
        add("methods", address, addressSize, addressSize);
        break;
    case TypeKind::Optional:
        add("value", debugType(type->element), sizeOf(type->element), 0);
        add("isPresent", flag, 1, layouts.flagOffset(type));
        break;
    case TypeKind::Result:
        if (!isNothing(type->element))
        {
            add("value", debugType(type->element), sizeOf(type->element), layouts.resultOffset(type, 0));
        }
        add("error", debugType(type->failure), sizeOf(type->failure), layouts.resultOffset(type, 1));
        add("hasFailed", flag, 1, layouts.resultOffset(type, 2));
        break;
    case TypeKind::Enum:
    {
        // The debugger sees the data of all variants next to each other.
        add("variant", debugTag(type), sizeOf(type->enumeration->tag), 0);
        const List<Variant> variants = type->enumeration->variants;
        for (uint32_t i = 0; i < variants.size(); ++i)
        {
            if (variants[i].payload.empty())
            {
                continue;
            }
            const uint64_t start = layouts.dataOffset(type, i, 0);
            llvm::DICompositeType* group = structOf(std::format("{}.{}", name, variants[i].name), sizeOf(type) - start);
            std::vector<llvm::Metadata*> items;
            for (uint32_t k = 0; k < variants[i].payload.size(); ++k)
            {
                const Type* item = variants[i].payload[k];
                items.push_back(
                    member(group, std::format("value{}", k), debugType(item), sizeOf(item), layouts.dataOffset(type, i, k) - start));
            }
            debug.replaceArrays(group, debug.getOrCreateArray(items));
            add(variants[i].name, group, sizeOf(type) - start, start);
        }
        break;
    }
    default:
        for (const Field& field : type->structure->fields)
        {
            const uint64_t offset = field.offset;
            if (field.bitCount != 0)
            {
                parts.push_back(debug.createBitFieldMemberType(whole, llvm::StringRef(field.name), nullptr, 0, field.bitCount,
                    offset * 8 + field.firstBit, offset * 8, llvm::DINode::FlagZero, debugType(field.type)));
            }
            else
            {
                add(field.name, debugType(field.type), sizeOf(field.type), offset);
            }
        }
        break;
    }
    debug.replaceArrays(whole, debug.getOrCreateArray(parts));
    return whole;
}

} // namespace tempra
