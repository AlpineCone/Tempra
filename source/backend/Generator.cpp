#include "backend/Generator.h"

#include "semantic/Floats.h"
#include "semantic/Module.h"

#include <llvm/ADT/SetVector.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Linker/Linker.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/xxhash.h>
#include <llvm/Transforms/Utils/CallPromotionUtils.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>

#include <algorithm>
#include <format>
#include <unordered_set>

namespace tempra
{

using Code = llvm::Value;

Generator::Generator(
    Program& program, Middle& middle, llvm::LLVMContext& context, llvm::TargetMachine& target, const TargetOptions& options)
    : program(program), middle(middle), context(context), options(options),
      module(std::make_unique<llvm::Module>(program.file->path(), context)), builder(context), layout(target.createDataLayout()),
      debug(*module), pointerType(builder.getPtrTy()), sizeType(builder.getIntNTy(program.types.usize->bits)),
      sliceType(llvm::StructType::get(context, {pointerType, sizeType})),
      pairType(llvm::StructType::get(context, {pointerType, pointerType}))
{
    const llvm::Triple& triple = target.getTargetTriple();
    module->setDataLayout(layout);
    module->setTargetTriple(triple);
    if (!hasNoSystem(triple) && !isWeb(triple))
    {
        module->setPICLevel(llvm::PICLevel::BigPIC);
        if (!triple.isAndroid() && options.kind == OutputKind::Executable)
        {
            // Other code may become part of a shared library.
            module->setPIELevel(llvm::PIELevel::Large);
        }
    }
}

std::unique_ptr<llvm::Module> Generator::run()
{
    startDebugInfo();
    const bool isProgram = (program.main != nullptr || options.runsTests) &&
        (options.kind == OutputKind::Executable || options.kind == OutputKind::Object || options.kind == OutputKind::Assembly ||
            options.kind == OutputKind::Intermediate);
    for (const Function& function : program.functions)
    {
        const bool isReal = !function.isTemplate && !function.isAbstract && (function.body != nullptr);
        if (isReal && (function.isExported || (isProgram && !options.runsTests && &function == program.main)))
        {
            codeOf(function);
        }
    }
    for (const Global& global : program.globals)
    {
        if (global.isExported || (!global.section.empty() && !global.isExtern))
        {
            globalOf(global);
        }
    }
    if (isProgram)
    {
        defineStart();
    }
    // Each body can need more functions.
    while (!pendingFunctions.empty() || !pendingGlues.empty())
    {
        if (!pendingFunctions.empty())
        {
            const Function& function = *pendingFunctions.back();
            pendingFunctions.pop_back();
            if (function.isNaked)
            {
                defineNaked(function);
            }
            else
            {
                define(*middle.graphs.at(&function), *functions.at(&function));
            }
            continue;
        }
        const auto [made, function] = pendingGlues.back();
        pendingGlues.pop_back();
        define(*made, *function);
    }
    if (!placed.empty())
    {
        // The linker script may be the only one that knows them.
        llvm::appendToUsed(*module, placed);
    }
    if (options.optimization == Optimization::More || options.optimization == Optimization::Most)
    {
        guessCalls();
    }
    debug.finalize();
    return std::move(module);
}

// ----------------------------------------------------------------------- types

bool Generator::isInMemory(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Struct:
    case TypeKind::Array:
    case TypeKind::Result: return true;
    case TypeKind::Enum: return type->enumeration->hasPayload;
    case TypeKind::Optional: return !type->isNullable();
    default: return false;
    }
}

const Type* Generator::plain(const Type* type)
{
    if (type->isNullable())
    {
        type = type->element;
    }
    return type->is(TypeKind::Enum) && !type->enumeration->hasPayload ? type->enumeration->tag : type;
}

llvm::Type* Generator::lower(const Type* type)
{
    type = plain(type);
    switch (type->kind)
    {
    case TypeKind::Bool: return builder.getInt1Ty();
    case TypeKind::Integer:
    case TypeKind::Character: return builder.getIntNTy(type->bits);
    case TypeKind::Float: return llvm::Type::getFloatingPointTy(context, semanticsOf(type));
    case TypeKind::Vector: return llvm::FixedVectorType::get(lower(type->element), static_cast<unsigned>(type->length));
    case TypeKind::Slice: return sliceType;
    case TypeKind::InterfacePointer: return pairType;
    case TypeKind::Function: return type->isRaw() ? static_cast<llvm::Type*>(pointerType) : pairType;
    case TypeKind::Void:
    case TypeKind::Never: return builder.getVoidTy();
    default: return pointerType;
    }
}

llvm::Type* Generator::stored(const Type* type)
{
    type = plain(type);
    if (type->is(TypeKind::Vector))
    {
        return llvm::FixedVectorType::get(stored(type->element), static_cast<unsigned>(type->length));
    }
    const bool hasBytes = type->is(TypeKind::Bool) || type->is(TypeKind::Integer) || type->is(TypeKind::Character) ||
        (type->is(TypeKind::Float) && !hasFormat(type));
    return hasBytes ? builder.getIntNTy(static_cast<unsigned>(sizeOf(type) * 8)) : lower(type);
}

llvm::Type* Generator::withLanes(llvm::Type* type, const Code* value)
{
    const auto* vector = llvm::dyn_cast<llvm::FixedVectorType>(value->getType());
    return vector != nullptr ? llvm::FixedVectorType::get(type, vector->getNumElements()) : type;
}

// ------------------------------------------------------------------- functions

const Type* Generator::onlyFloat(const Type* type)
{
    if (type->is(TypeKind::Float))
    {
        return type->bits == 32 || type->bits == 64 ? type : nullptr;
    }
    if (type->isRow())
    {
        return type->length != 0 ? onlyFloat(type->element) : nullptr;
    }
    if (!type->is(TypeKind::Struct) || type->structure->isUnion || type->structure->isClass)
    {
        return nullptr;
    }
    const Type* result = nullptr;
    uint64_t bytes = 0;
    for (const Field& field : type->structure->fields)
    {
        const Type* lane = onlyFloat(field.type);
        if (lane == nullptr || (result != nullptr && lane != result))
        {
            return nullptr;
        }
        result = lane;
        bytes += sizeOf(field.type);
    }
    return bytes == sizeOf(type) ? result : nullptr;
}

llvm::Type* Generator::carrier(const Type* type, bool isInC)
{
    if (isInC && hasRulesInC(type))
    {
        return nullptr;
    }
    if (!isInMemory(type))
    {
        return lower(type);
    }
    const uint64_t bytes = sizeOf(type);
    if (bytes == 0 || bytes > 16)
    {
        return nullptr;
    }
    // As numbers of the wrong kind, floats would go through other registers.
    if (const Type* lane = onlyFloat(type))
    {
        llvm::Type* one = lower(lane);
        llvm::Type* pair = lane->bits == 32 ? llvm::FixedVectorType::get(one, 2) : one;
        const uint64_t rest = bytes % 8;
        std::vector<llvm::Type*> parts(bytes / 8, pair);
        if (rest != 0)
        {
            parts.push_back(one);
        }
        return parts.size() == 1 ? parts.front() : llvm::StructType::get(context, parts);
    }
    if (bytes <= 8)
    {
        return builder.getIntNTy(static_cast<unsigned>(bytes * 8));
    }
    return llvm::StructType::get(context, {builder.getInt64Ty(), builder.getIntNTy(static_cast<unsigned>((bytes - 8) * 8))});
}

Generator::Signature Generator::signatureOf(const Function& function)
{
    const bool isInC = function.isExtern || function.isExported;
    Signature result{function.result, {}, function.isVariadic, isInC, function.type != nullptr && function.type->isOfWindows};
    if (!function.captures.empty())
    {
        result.parameters.push_back(nullptr);
    }
    if (function.made != nullptr)
    {
        result.parameters.push_back(nullptr); // Where the object goes.
    }
    if (function.self != nullptr)
    {
        const Local& self = *function.self;
        const bool isObject = self.type->is(TypeKind::Struct) && self.type->structure->isClass;
        const bool isTaken = self.mode == PassMode::Take && !isObject && function.kind != FunctionKind::Constructor;
        const bool isPair = self.type->is(TypeKind::Interface);
        result.parameters.push_back(isTaken ? self.type : isPair ? program.types.interfacePointer(self.type, false) : nullptr);
    }
    for (const Local* parameter : function.parameters)
    {
        const bool isByAddress =
            Properties::isByAddress(parameter->type, parameter->mode) && (!isInC || parameter->mode == PassMode::Change);
        result.parameters.push_back(isByAddress ? nullptr : parameter->type);
    }
    return result;
}

Generator::Signature Generator::signatureOf(const Type* function)
{
    Signature result{function->element, {}, false, function->isRaw(), function->isRaw() && function->isOfWindows};
    if (!function->isRaw())
    {
        result.parameters.push_back(nullptr);
    }
    for (size_t i = 0; i < function->parameters.size(); ++i)
    {
        const Type* type = function->parameters[i];
        const bool isByAddress =
            Properties::isByAddress(type, function->modes[i]) && (!function->isRaw() || function->modes[i] == PassMode::Change);
        result.parameters.push_back(isByAddress ? nullptr : type);
    }
    return result;
}

llvm::FunctionType* Generator::lower(const Signature& signature)
{
    std::vector<llvm::Type*> parameters;
    const bool isLarge = isIndirect(signature.result, signature.isInC);
    if (isLarge)
    {
        parameters.push_back(pointerType);
    }
    for (const Type* parameter : signature.parameters)
    {
        llvm::Type* carried = parameter != nullptr ? carrier(parameter, signature.isInC) : nullptr;
        parameters.push_back(carried != nullptr ? carried : pointerType);
    }
    return llvm::FunctionType::get(isLarge ? builder.getVoidTy() : carrier(signature.result), parameters, signature.isVariadic);
}

/// Whether C leaves it to the caller to widen a small number to an int. On the
/// other systems nothing is known about the bits above it.
std::optional<llvm::Attribute::AttrKind> Generator::extension(const Type* type) const
{
    if (type == nullptr)
    {
        return std::nullopt;
    }
    type = plain(type);
    const llvm::Triple& triple = module->getTargetTriple();
    if ((triple.isAArch64() && !triple.isOSDarwin()) || (triple.isOSWindows() && !type->is(TypeKind::Bool)))
    {
        return std::nullopt;
    }
    if (type->is(TypeKind::Bool) || ((type->is(TypeKind::Integer) || type->is(TypeKind::Character)) && type->bits < 32))
    {
        return type->isSigned ? llvm::Attribute::SExt : llvm::Attribute::ZExt;
    }
    return std::nullopt;
}

llvm::AttributeList Generator::attributesInC(const Signature& signature, unsigned extra)
{
    llvm::AttributeList list;
    if (const auto widening = extension(signature.result))
    {
        list = list.addRetAttribute(context, *widening);
    }
    for (unsigned i = 0; i < signature.parameters.size(); ++i)
    {
        if (const auto widening = extension(signature.parameters[i]))
        {
            list = list.addParamAttribute(context, i + extra, *widening);
        }
    }
    return list;
}

llvm::Function* Generator::codeOf(const Function& function)
{
    if (const auto known = functions.find(&function); known != functions.end())
    {
        return known->second;
    }
    llvm::Function* made = declare(function);
    functions[&function] = made;
    if (function.body != nullptr && function.module != nullptr)
    {
        bool isGeneric = false;
        for (const Function* each = &function; each != nullptr; each = each->outer)
        {
            isGeneric |= !each->arguments.empty() || (each->owner != nullptr && !each->owner->arguments.empty());
        }
        homes[made] = {function.module->name, isGeneric && !function.isExported};
    }
    if (function.body != nullptr)
    {
        pendingFunctions.push_back(&function);
    }
    return made;
}

llvm::Function* Generator::declare(const Function& function)
{
    const Signature signature = signatureOf(function);
    const bool isInC = function.isExtern || function.isExported;
    const bool isHelped = function.isExported && needsClang(function.type);
    llvm::Function* known = isInC && !isHelped ? module->getFunction(function.linkName) : nullptr;
    if (known != nullptr && function.isExtern)
    {
        return known;
    }
    llvm::Function* made =
        llvm::Function::Create(lower(signature), isInC ? llvm::GlobalValue::ExternalLinkage : llvm::GlobalValue::InternalLinkage,
            known != nullptr ? ""
                : isHelped   ? nameForClang("function", function.linkName)
                : isInC      ? function.linkName
                             : function.linkName + suffixFor(function),
            *module);
    if (known != nullptr)
    {
        // Another module knows it as a function of C.
        known->replaceAllUsesWith(made);
        made->takeName(known);
        known->eraseFromParent();
    }
    if (isInC)
    {
        made->setAttributes(attributesInC(signature, isIndirect(signature.result, true) ? 1 : 0));
        made->setCallingConv(signature.isOfWindows ? llvm::CallingConv::X86_StdCall : llvm::CallingConv::C);
    }
    if (function.result->is(TypeKind::Never))
    {
        made->setDoesNotReturn();
    }
    if (isHelped)
    {
        const std::string name = nameForClang("door", function.linkName);
        calls.addFunction(name, function.type, made->getName());
        // Only its address matters.
        doors[&function] =
            llvm::Function::Create(llvm::FunctionType::get(builder.getVoidTy(), false), llvm::GlobalValue::ExternalLinkage, name, *module);
    }
    else if (function.isExported)
    {
        giveOut(*made, function.access);
    }
    if (function.body == nullptr)
    {
        return made;
    }
    prepare(*made);
    if (!isInC)
    {
        addPromises(*made, function);
    }
    if (!function.section.empty())
    {
        made->setSection(function.section);
        placed.push_back(made);
    }
    if (function.isNaked)
    {
        made->removeFnAttr("frame-pointer");
        made->removeFnAttr("probe-stack");
        made->addFnAttr(llvm::Attribute::Naked);
        made->addFnAttr(llvm::Attribute::NoInline);
    }
    return made;
}

/// Tells types apart, also those with the same name in different modules, and is the same in
/// each program.
uint64_t Generator::meaningOf(const Type* type)
{
    if (const auto known = meanings.find(type); known != meanings.end())
    {
        return known->second;
    }
    std::string text = toString(type);
    const auto add = [&](const Type* part)
    {
        if (part != nullptr)
        {
            text += std::format(" {:x}", meaningOf(part));
        }
    };
    add(type->element);
    add(type->failure);
    std::ranges::for_each(type->parameters, add);
    const TypeInfo* info = type->structure != nullptr ? static_cast<const TypeInfo*>(type->structure)
        : type->enumeration != nullptr                ? type->enumeration
                                                      : type->info;
    if (info != nullptr)
    {
        text += std::format(" {}", info->module != nullptr ? std::string_view(info->module->name) : "");
        for (const GenericArgument& argument : info->arguments)
        {
            add(argument.type);
        }
    }
    if (type->is(TypeKind::Enum))
    {
        std::ranges::for_each(type->enumeration->members, add);
    }
    return meanings[type] = llvm::xxh3_64bits(llvm::StringRef(text));
}

/// What stands behind the name of a function that is made for this type.
std::string Generator::suffixFor(const Type* type)
{
    return std::format("~{:x}", meaningOf(type) & 0xFFFFFF);
}

/// The same for a function whose parameters are filled in.
std::string Generator::suffixFor(const Function& function)
{
    std::string meaning;
    const auto add = [&](const GenericArguments& arguments)
    {
        for (const GenericArgument& argument : arguments)
        {
            meaning += argument.type != nullptr ? std::format("{:x} ", meaningOf(argument.type)) : "";
        }
    };
    for (const Function* each = &function; each != nullptr; each = each->outer)
    {
        add(each->arguments);
        add(each->owner != nullptr ? each->owner->arguments : GenericArguments());
    }
    return meaning.empty() ? "" : std::format("~{:x}", llvm::xxh3_64bits(llvm::StringRef(meaning)) & 0xFFFFFF);
}

/// A name for C that says as little as possible about the rest of the program, so that the same
/// code comes out when only others change.
std::string Generator::nameForClang(std::string_view kind, std::string_view meaning)
{
    std::string name = std::format("{}{}{:x}", BridgePrefix, kind, llvm::xxh3_64bits(llvm::StringRef(meaning)));
    while (!namesForClang.insert(name).second)
    {
        name += "_"; // Types can have the same name in different modules.
    }
    return name;
}

llvm::Function* Generator::addressOf(const Function& function)
{
    llvm::Function* made = codeOf(function);
    const auto door = doors.find(&function);
    return door != doors.end() ? door->second : made;
}

llvm::FunctionCallee Generator::callerOf(const Type* function, const Signature& signature, const std::vector<const Type*>& more)
{
    std::string& name = callers[{function, signature.isVariadic, more}];
    if (name.empty())
    {
        std::string meaning = std::format("{} {}", meaningOf(function), signature.isVariadic);
        for (const Type* each : more)
        {
            meaning += std::format(" {}", meaningOf(each));
        }
        name = nameForClang("call", meaning);
        calls.addCall(name, function, more, signature.isVariadic);
    }
    std::vector<llvm::Type*> parameters = lower(signature)->params().vec();
    parameters.insert(parameters.begin(), pointerType);
    for (const Type* each : more)
    {
        parameters.push_back(hasRulesInC(each) ? static_cast<llvm::Type*>(pointerType) : lower(each));
    }
    return module->getOrInsertFunction(name, llvm::FunctionType::get(lower(signature)->getReturnType(), parameters, false));
}

void Generator::addBridges(llvm::Module& whole, std::unique_ptr<llvm::Module> bridges)
{
    std::vector<std::string> names;
    for (const llvm::Function& function : *bridges)
    {
        if (function.getName().starts_with(BridgePrefix))
        {
            names.push_back(function.getName().str());
        }
    }
    // Linking replaces the declarations of the doors.
    std::vector<std::pair<const Function*, std::string>> doorNames;
    for (const auto& [function, door] : doors)
    {
        doorNames.emplace_back(function, door->getName().str());
    }
    // Clang writes the same system in another way, such as macosx15 for darwin24.
    bridges->setTargetTriple(whole.getTargetTriple());
    if (llvm::Linker::linkModules(whole, std::move(bridges)))
    {
        problem = "the functions for C could not be added";
        return;
    }
    for (const std::string& name : names)
    {
        llvm::Function* made = whole.getFunction(name);
        if (made != nullptr && !made->isDeclaration())
        {
            made->setVisibility(llvm::GlobalValue::DefaultVisibility);
            made->setLinkage(llvm::GlobalValue::InternalLinkage);
        }
    }
    for (const auto& [function, name] : doorNames)
    {
        llvm::Function* made = whole.getFunction(name);
        // Headers and other modules may know it as well.
        if (llvm::Function* known = whole.getFunction(function->linkName))
        {
            known->replaceAllUsesWith(made);
            known->eraseFromParent();
        }
        made->setName(function->linkName);
        made->setLinkage(llvm::GlobalValue::ExternalLinkage);
        giveOut(*made, function->access);
    }
}

/// Decides who can see something that C can use, when it has its name.
void Generator::giveOut(llvm::GlobalValue& made, Access access) const
{
    if (isWeb(made.getParent()->getTargetTriple()) && llvm::isa<llvm::Function>(made) && access == Access::Public)
    {
        llvm::cast<llvm::Function>(made).addFnAttr("wasm-export-name", made.getName()); // JavaScript can call it.
    }
    if (options.kind == OutputKind::StaticLibrary || options.kind == OutputKind::SharedLibrary)
    {
        if (access != Access::Public)
        {
            made.setVisibility(llvm::GlobalValue::HiddenVisibility);
        }
        else if (options.kind == OutputKind::SharedLibrary && made.getParent()->getTargetTriple().isOSWindows())
        {
            made.setDLLStorageClass(llvm::GlobalValue::DLLExportStorageClass);
        }
    }
}

/// Whether a value can change while others only look at it, or whether this is
/// not known.
bool mayChangeQuietly(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Array:
    case TypeKind::Optional: return mayChangeQuietly(type->element);
    case TypeKind::Result: return mayChangeQuietly(type->element) || mayChangeQuietly(type->failure);
    case TypeKind::Interface:
    case TypeKind::Parameter: return true;
    case TypeKind::Struct:
    {
        const StructInfo& info = *type->structure;
        return Layouts::hasHeader(info) || info.isForeign ||
            std::ranges::any_of(
                info.interfaces, [](const TypeInfo* each) { return each->name == "ThreadSafe" && each->module->isLibrary; }) ||
            std::ranges::any_of(info.fields, [](const Field& field) { return mayChangeQuietly(field.type); });
    }
    case TypeKind::Enum:
        return std::ranges::any_of(
            type->enumeration->variants, [](const Variant& variant) { return std::ranges::any_of(variant.payload, mayChangeQuietly); });
    default: return false;
    }
}

/// Tells LLVM what the rules of the language promise about addresses.
void Generator::addPromises(llvm::Function& made, const Function& function)
{
    unsigned index = 0;
    const auto promise = [&](const Type* type, bool isShared)
    {
        made.addParamAttr(index, llvm::Attribute::NonNull);
        made.addParamAttr(index, llvm::Attribute::getWithAlignment(context, alignmentOf(type)));
        if (const uint64_t bytes = sizeOf(type); bytes != 0)
        {
            made.addParamAttr(index, llvm::Attribute::getWithDereferenceableBytes(context, bytes));
        }
        // Nobody else changes it meanwhile.
        if (!mayChangeQuietly(type))
        {
            made.addParamAttr(index, llvm::Attribute::NoAlias);
            if (isShared)
            {
                made.addParamAttr(index, llvm::Attribute::ReadOnly);
            }
        }
    };
    if (isIndirect(function.result))
    {
        promise(function.result, false);
        ++index;
    }
    index += function.captures.empty() ? 0 : 1;
    if (function.self != nullptr)
    {
        const Local& self = *function.self;
        // The memory of an object that is taken over may be released.
        if (!self.type->is(TypeKind::Interface) && self.mode != PassMode::Take)
        {
            promise(self.type, self.mode == PassMode::Read && function.kind != FunctionKind::Constructor);
        }
        ++index;
    }
    for (const Local* parameter : function.parameters)
    {
        if (Properties::isByAddress(parameter->type, parameter->mode))
        {
            promise(parameter->type, parameter->mode == PassMode::Read);
        }
        ++index;
    }
}

llvm::Function* Generator::makeInternal(llvm::FunctionType* type, const std::string& name)
{
    llvm::Function* made = llvm::Function::Create(type, llvm::GlobalValue::InternalLinkage, name, *module);
    prepare(*made);
    homes[made] = {"", true};
    return made;
}

llvm::Function* Generator::thunkOf(const Function& function)
{
    llvm::Function*& made = thunks[&function];
    if (made != nullptr)
    {
        return made;
    }
    const Signature signature = signatureOf(function);
    const Signature outer = signatureOf(program.types.withOwnership(function.type, Ownership::Borrowed));
    const bool isHelped = function.isExtern && !function.isBridge && needsClang(function.type);
    llvm::Function* own = codeOf(function);
    const llvm::FunctionCallee target = isHelped ? callerOf(function.type, signature, {}) : own;
    llvm::Function* const thunk = makeInternal(lower(outer), function.linkName + suffixFor(function) + ".value");
    made = thunk;
    const Aside aside(*this, *thunk);
    const auto slot = [&](const Type* type)
    {
        llvm::AllocaInst* place = builder.CreateAlloca(llvm::ArrayType::get(builder.getInt8Ty(), sizeOf(type)));
        place->setAlignment(alignmentOf(type));
        return Spot{place, type, alignmentOf(type)};
    };
    llvm::Function::arg_iterator argument = thunk->arg_begin();
    const Type* type = function.result;
    std::optional<Spot> to;
    if (isIndirect(type))
    {
        to = Spot{argument++, type, alignmentOf(type)};
    }
    else if (!isNothing(type))
    {
        to = slot(type);
    }
    ++argument; // The variables, which it does not have.
    std::vector<Code*> arguments;
    for (size_t i = 0; i < signature.parameters.size(); ++i)
    {
        Code* given = argument++;
        const Type* wanted = signature.parameters[i];
        if (outer.parameters[i + 1] != nullptr && wanted != nullptr && isIndirect(wanted, signature.isInC) && !isIndirect(wanted))
        {
            const Spot kept = slot(wanted);
            receive(given, kept);
            given = kept.address;
        }
        else if (outer.parameters[i + 1] == nullptr && wanted != nullptr && !isIndirect(wanted, signature.isInC))
        {
            given = carry({given, wanted, alignmentOf(wanted)});
        }
        arguments.push_back(given);
    }
    callFunction(target, signature, std::move(arguments), to ? &*to : nullptr, isHelped ? own : nullptr);
    if (to && !isIndirect(type))
    {
        builder.CreateRet(carry(*to));
    }
    else
    {
        builder.CreateRetVoid();
    }
    return thunk;
}

llvm::Function* Generator::glueOf(GlueKind kind, const Type* type)
{
    llvm::Function*& made = glues[{kind, type}];
    if (made == nullptr)
    {
        const Graph* built = glueGraphs.emplace_back(buildGlue(program, middle.properties, kind, type)).get();
        const std::vector<llvm::Type*> parameters(kind == GlueKind::Equal ? 2 : 1, pointerType);
        llvm::Type* result = kind == GlueKind::Drop ? builder.getVoidTy()
            : kind == GlueKind::Equal               ? builder.getInt1Ty()
                                                    : builder.getInt64Ty();
        made = makeInternal(llvm::FunctionType::get(result, parameters, false), built->name + suffixFor(type));
        pendingGlues.emplace_back(built, made);
    }
    return made;
}

llvm::Function* Generator::coreFunction(std::string_view name)
{
    return codeOf(program.coreFunction(name));
}

/// Attributes of every function whose code is made here.
void Generator::prepare(llvm::Function& function)
{
    function.addFnAttr(llvm::Attribute::NoUnwind);
    const llvm::Triple& triple = module->getTargetTriple();
    if (hasNoSystem(triple))
    {
        // An interrupt uses the stack right below what the function uses.
        function.addFnAttr(llvm::Attribute::NoRedZone);
    }
    else if (!triple.isOSWindows() && (triple.isX86() || triple.isAArch64()))
    {
        // Touches every page of a large frame, so running out of stack always
        // stops the program instead of writing to other memory.
        function.addFnAttr("probe-stack", "inline-asm");
    }
    if (options.optimization == Optimization::None)
    {
        function.addFnAttr("frame-pointer", "all");
    }
    if (options.optimization == Optimization::Small || options.optimization == Optimization::Smallest)
    {
        function.addFnAttr(llvm::Attribute::OptimizeForSize);
    }
    if (options.optimization == Optimization::Smallest)
    {
        function.addFnAttr(llvm::Attribute::MinSize);
    }
    if (options.optimization == Optimization::None || options.hasDebugInfo)
    {
        function.setUWTableKind(llvm::UWTableKind::Async);
    }
}

void Generator::defineNaked(const Function& function)
{
    begin(*functions.at(&function));
    file = function.file;
    const auto define = [&](const auto& again, const Stmt& block) -> void
    {
        for (const Stmt* each : block.statements)
        {
            // What a `comptime if` has chosen is a block.
            each->kind == StmtKind::Block || each->kind == StmtKind::Group ? again(again, *each) : assembly(*each, {}, {});
        }
    };
    define(define, *function.body);
    builder.CreateUnreachable();
    finishFunction();
}

/// The function that the start-up code of C calls.
void Generator::defineStart()
{
    llvm::Function* start = module->getFunction("main");
    if (start != nullptr)
    {
        problem = "a function has the name 'main' in C, which belongs to the start of the program";
        return;
    }
    start = llvm::Function::Create(llvm::FunctionType::get(builder.getInt32Ty(), {builder.getInt32Ty(), pointerType}, false),
        llvm::GlobalValue::ExternalLinkage, "main", *module);
    prepare(*start);
    homes[start] = {"", false};
    begin(*start);
    builder.CreateStore(code->getArg(0), globalOf(program.coreGlobal("startCount")));
    builder.CreateStore(code->getArg(1), globalOf(program.coreGlobal("startValues")));
    if (options.runsTests)
    {
        runTests();
        builder.CreateRet(builder.getInt32(0));
        finishFunction();
        return;
    }
    llvm::Function* main = codeOf(*program.main);
    const Type* type = program.main->result;
    const Signature signature = signatureOf(*program.main);
    std::optional<Spot> to;
    if (!isNothing(type))
    {
        to = slotFor(type);
    }
    std::vector<Code*> arguments;
    if (!program.main->parameters.empty())
    {
        const Function& starter = program.coreFunction("startArguments");
        const Spot list = slotFor(starter.result);
        callFunction(codeOf(starter), signatureOf(starter), {}, &list);
        arguments.push_back(carry(list));
    }
    if (debugUnit != nullptr && !main->hasFnAttribute(llvm::Attribute::AlwaysInline))
    {
        // LLVM forgets the lines of what becomes a part of a function that has none itself, as this one.
        main->addFnAttr(llvm::Attribute::NoInline);
    }
    callFunction(main, signature, std::move(arguments), to ? &*to : nullptr);
    if (type->is(TypeKind::Never))
    {
        builder.CreateUnreachable();
        finishFunction();
        return;
    }
    if (type->is(TypeKind::Result))
    {
        BasicBlock* ended = block("ended");
        printFailure(type, to->address, "error: ", ended);
        builder.CreateRet(builder.getInt32(1));
        builder.SetInsertPoint(ended);
        to = at(*to, layouts.resultOffset(type, 0), type->element);
        type = type->element;
    }
    builder.CreateRet(
        isNothing(type) ? static_cast<Code*>(builder.getInt32(0)) : builder.CreateIntCast(load(*to), builder.getInt32Ty(), type->isSigned));
    finishFunction();
}

void Generator::runTests()
{
    uint64_t number = 0;
    for (const Function* test : program.tests)
    {
        const Spot name = slotFor(program.types.text);
        builder.CreateStore(text(test->name), name.address);
        const Type* usize = program.types.usize;
        builder.CreateStore(size(test->name.size()), at(name, sizeOf(usize), usize).address);
        BasicBlock* chosen = block("chosen");
        BasicBlock* ended = block("ended");
        BasicBlock* next = block("next");
        const Spot isWanted = slotFor(program.types.boolean);
        callFunction(codeOf(*program.startTest), signatureOf(*program.startTest), {size(number++), carry(name)}, &isWanted);
        builder.CreateCondBr(load(isWanted), chosen, next);
        builder.SetInsertPoint(chosen);
        const Spot hasFailed = slotFor(program.types.boolean);
        store(builder.getFalse(), hasFailed);
        const Spot result = slotFor(test->result);
        callFunction(codeOf(*test), signatureOf(*test), {}, &result);
        if (test->result->is(TypeKind::Result))
        {
            printFailure(test->result, result.address, "The test ended with the error ", ended);
            store(builder.getTrue(), hasFailed);
        }
        builder.CreateBr(ended);
        builder.SetInsertPoint(ended);
        callFunction(codeOf(*program.endTest), signatureOf(*program.endTest), {carry(name), load(hasFailed)}, nullptr);
        builder.CreateBr(next);
        builder.SetInsertPoint(next);
    }
}

/// Goes on in `ended` if there was no error. Behind this, the error is printed.
void Generator::printFailure(const Type* type, Code* result, std::string_view before, BasicBlock* ended)
{
    const Type* failure = type->failure;
    const Spot whole{result, type, alignmentOf(type)};
    BasicBlock* failed = block("failed");
    BasicBlock* printed = block("printed");
    builder.CreateCondBr(load(at(whole, layouts.resultOffset(type, 2), program.types.boolean)), failed, ended);
    builder.SetInsertPoint(failed);
    Code* tag = load(at(whole, layouts.resultOffset(type, 1), failure->enumeration->tag));
    for (const Variant& variant : failure->enumeration->variants)
    {
        BasicBlock* match = block("match");
        BasicBlock* other = block("other");
        builder.CreateCondBr(builder.CreateICmpEQ(tag, llvm::ConstantInt::get(context, *variant.value)), match, other);
        builder.SetInsertPoint(match);
        const Type* origin = variant.origin != nullptr ? variant.origin : failure;
        print(std::format("{}{}.{}\n", before, origin->name, variant.name));
        builder.CreateBr(printed);
        builder.SetInsertPoint(other);
    }
    builder.CreateBr(printed);
    builder.SetInsertPoint(printed);
}

/// Writes a text to the error output.
void Generator::print(std::string_view message)
{
    llvm::FunctionCallee write = writeFunction();
    builder.CreateCall(
        write, {builder.getInt32(2), text(message), llvm::ConstantInt::get(write.getFunctionType()->getParamType(2), message.size())});
}

llvm::FunctionCallee Generator::writeFunction()
{
    const bool isWindows = module->getTargetTriple().isOSWindows();
    llvm::Type* countType = isWindows ? builder.getInt32Ty() : sizeType;
    return module->getOrInsertFunction(
        isWindows ? "_write" : "write", llvm::FunctionType::get(countType, {builder.getInt32Ty(), pointerType, countType}, false));
}

// ---------------------------------------------------------------------- tables

llvm::GlobalVariable* Generator::makeTable(const std::string& name, const Type* type, const std::vector<llvm::Constant*>& methods)
{
    std::vector<llvm::Constant*> slots{enderOf(endSlot, type), enderOf(dropSlot, type)};
    slots.insert(slots.end(), methods.begin(), methods.end());
    llvm::Constant* value = llvm::ConstantArray::get(llvm::ArrayType::get(pointerType, slots.size()), slots);
    auto* made = new llvm::GlobalVariable(*module, value->getType(), true, llvm::GlobalValue::InternalLinkage, value, name);
    made->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    return made;
}

llvm::GlobalVariable* Generator::tableOf(const MethodTable& table)
{
    if (const auto known = tables.find(&table); known != tables.end())
    {
        return known->second;
    }
    std::vector<llvm::Constant*> methods;
    for (const Function* method : table.methods)
    {
        methods.push_back(
            method != nullptr ? static_cast<llvm::Constant*>(unpackerOf(*method)) : llvm::ConstantPointerNull::get(pointerType));
    }
    llvm::GlobalVariable* made = makeTable(table.name, table.type, methods);
    madeTables.emplace_back(table.interface, made);
    return tables[&table] = made;
}

llvm::GlobalVariable* Generator::tableOf(const StructInfo& info)
{
    if (const auto known = classTables.find(&info); known != classTables.end())
    {
        return known->second;
    }
    std::vector<llvm::Constant*> methods;
    for (const Function* method : info.slots)
    {
        methods.push_back(
            method->body != nullptr ? static_cast<llvm::Constant*>(codeOf(*method)) : llvm::ConstantPointerNull::get(pointerType));
    }
    std::vector<llvm::Constant*> slots;
    for (const unsigned slot : {endSlot, dropSlot})
    {
        slots.push_back(enderOf(slot + methodSlots, info.type)); // This one is exactly of this class.
    }
    slots.insert(slots.end(), methods.begin(), methods.end());
    llvm::Constant* value = llvm::ConstantArray::get(llvm::ArrayType::get(pointerType, slots.size()), slots);
    auto* made = new llvm::GlobalVariable(
        *module, value->getType(), true, llvm::GlobalValue::InternalLinkage, value, "class " + toString(info.type));
    made->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    madeTables.emplace_back(&info, made);
    return classTables[&info] = made;
}

void Generator::guessCalls()
{
    const auto isMeant = [](const TypeInfo& info, const OpenCall& call)
    {
        if (info.type->is(TypeKind::Interface))
        {
            const std::vector<Function*>& slots = static_cast<const InterfaceInfo&>(info).slots;
            return call.slot < slots.size() && slots[call.slot] == call.method;
        }
        const TypeInfo* each = &info;
        while (each != nullptr && each != call.method->owner)
        {
            each = static_cast<const StructInfo*>(each)->base;
        }
        return each != nullptr;
    };
    // Objects are mostly of classes at the end of the line. The constructors of
    // the others need their tables too.
    std::unordered_set<const TypeInfo*> bases;
    for (const auto& [info, table] : madeTables)
    {
        if (info->type->is(TypeKind::Struct))
        {
            bases.insert(static_cast<const StructInfo*>(info)->base);
        }
    }
    for (const OpenCall& call : openCalls)
    {
        llvm::SmallSetVector<llvm::Function*, 4> found;
        for (const auto& [info, table] : madeTables)
        {
            if (!bases.contains(info) && isMeant(*info, call))
            {
                llvm::Constant* method = table->getInitializer()->getAggregateElement(static_cast<unsigned>(methodSlots + call.slot));
                if (auto* function = llvm::dyn_cast<llvm::Function>(method))
                {
                    found.insert(function);
                }
            }
        }
        if (found.size() > 2)
        {
            continue;
        }
        for (llvm::Function* function : found)
        {
            if (llvm::isLegalToPromote(*call.code, function))
            {
                llvm::promoteCallWithIfThenElse(*call.code, function);
            }
        }
    }
}

Code* Generator::fromTable(Code* table, size_t slot)
{
    llvm::LoadInst* found = builder.CreateLoad(pointerType, builder.CreateConstInBoundsGEP1_64(pointerType, table, slot));
    found->setMetadata(llvm::LLVMContext::MD_invariant_load, llvm::MDNode::get(context, {}));
    return found;
}

llvm::Function* Generator::enderOf(unsigned slot, const Type* type)
{
    llvm::Function*& made = enders[{slot, type}];
    if (made != nullptr)
    {
        return made;
    }
    const bool isExact = slot >= methodSlots;
    const unsigned wanted = isExact ? slot - methodSlots : slot;
    made = makeInternal(llvm::FunctionType::get(builder.getVoidTy(), {pointerType}, false),
        std::format("{} {}{}{}", wanted == endSlot ? "end" : "endInPlace", toString(type), isExact ? " exactly" : "", suffixFor(type)));
    llvm::Function* function = made; // More of them may come up below.
    const Aside aside(*this, *function);
    Code* object = function->getArg(0);
    if (!isExact && type->is(TypeKind::Struct) && Layouts::hasHeader(*type->structure))
    {
        builder.CreateCall(function->getFunctionType(), fromTable(builder.CreateLoad(pointerType, object), wanted), {object});
        builder.CreateRetVoid();
        return function;
    }
    if (middle.properties.needsDrop(type))
    {
        builder.CreateCall(glueOf(GlueKind::Drop, type), {object});
    }
    if (wanted == endSlot)
    {
        releaseMemory(object, type);
    }
    builder.CreateRetVoid();
    return function;
}

llvm::Function* Generator::unpackerOf(const Function& method)
{
    const Type* type = method.owner->type;
    const bool isObject = type->is(TypeKind::Struct) && type->structure->isClass;
    const bool isTaken = method.self->mode == PassMode::Take && !isObject;
    if (!isTaken && (!method.isVirtual || !Layouts::hasHeader(*type->structure)))
    {
        return codeOf(method);
    }
    llvm::Function*& made = unpackers[&method];
    if (made != nullptr)
    {
        return made;
    }
    const Signature signature = signatureOf(method);
    Signature outer = signature;
    outer.parameters[0] = nullptr;
    made = makeInternal(lower(outer), method.linkName + suffixFor(method) + ".onHeap");
    llvm::Function* function = made;
    const Aside aside(*this, *function);
    std::vector<Code*> arguments;
    for (llvm::Argument& argument : function->args())
    {
        arguments.push_back(&argument);
    }
    Code*& self = arguments[isIndirect(signature.result) ? 1 : 0];
    Code* object = self;
    llvm::FunctionCallee target;
    if (isTaken)
    {
        self = carry({object, type, alignmentOf(type)});
        target = codeOf(method);
    }
    else
    {
        target = {lower(signature), fromTable(builder.CreateLoad(pointerType, object), methodSlots + method.slot)};
    }
    llvm::CallInst* result = builder.CreateCall(target, arguments);
    if (isTaken)
    {
        releaseMemory(object, type);
    }
    if (result->getType()->isVoidTy())
    {
        builder.CreateRetVoid();
    }
    else
    {
        builder.CreateRet(result);
    }
    return function;
}

llvm::Function* Generator::closureEnder(const Type* captures)
{
    llvm::Function*& made = enders[{2 * methodSlots, captures}];
    if (made != nullptr)
    {
        return made;
    }
    made =
        makeInternal(llvm::FunctionType::get(builder.getVoidTy(), {pointerType}, false), "end " + toString(captures) + suffixFor(captures));
    llvm::Function* function = made;
    const Aside aside(*this, *function);
    if (middle.properties.needsDrop(captures))
    {
        builder.CreateCall(glueOf(GlueKind::Drop, captures), {function->getArg(0)});
    }
    const uint64_t alignment = std::max<uint64_t>(alignmentOf(captures).value(), program.types.addressSize());
    Code* start = builder.CreateConstInBoundsGEP1_64(builder.getInt8Ty(), function->getArg(0), 0 - alignment);
    builder.CreateCall(coreFunction("releaseMemory"), {start, size(alignment)});
    builder.CreateRetVoid();
    return function;
}

void Generator::releaseMemory(Code* address, const Type* type)
{
    builder.CreateCall(coreFunction("releaseMemory"), {address, size(alignmentOf(type).value())});
}

// --------------------------------------------------------------------- program

namespace
{

/// Decides what `tempraAllocate` and the like are: functions of the runtime, or those of C.
void chooseAllocator(llvm::Module& module, bool isOwn)
{
    constexpr std::pair<const char*, const char*> names[] = {
        {"tempraAllocate", "malloc"}, {"tempraReallocate", "realloc"}, {"tempraFree", "free"}};
    for (const auto& [name, nameInC] : names)
    {
        llvm::Function* function = module.getFunction(name);
        if (function == nullptr)
        {
            continue;
        }
        if (!isOwn)
        {
            if (llvm::Function* known = module.getFunction(nameInC))
            {
                function->replaceAllUsesWith(known);
                function->eraseFromParent();
            }
            else
            {
                function->setName(nameInC);
            }
            continue;
        }
        // LLVM knows this about the functions of C.
        const bool gives = function->getReturnType()->isPointerTy();
        const bool takes = function->arg_begin()->getType()->isPointerTy();
        llvm::AttrBuilder known(module.getContext());
        known.addAttribute(llvm::Attribute::NoUnwind);
        known.addAttribute(llvm::Attribute::WillReturn);
        known.addAttribute(llvm::Attribute::NoCallback);
        known.addAttribute("alloc-family", "tempra");
        known.addMemoryAttr(takes ? llvm::MemoryEffects::inaccessibleOrArgMemOnly() : llvm::MemoryEffects::inaccessibleMemOnly());
        known.addAllocKindAttr(takes && gives ? llvm::AllocFnKind::Realloc
                : takes                       ? llvm::AllocFnKind::Free
                                              : llvm::AllocFnKind::Alloc | llvm::AllocFnKind::Uninitialized);
        if (gives)
        {
            known.addAllocSizeAttr(takes ? 1 : 0, std::nullopt);
            function->addRetAttr(llvm::Attribute::NoAlias);
        }
        function->addFnAttrs(known);
        if (takes)
        {
            function->addParamAttr(0, llvm::Attribute::AllocatedPointer);
            function->addParamAttr(0, llvm::Attribute::getWithCaptureInfo(module.getContext(), llvm::CaptureInfo::none()));
        }
    }
}

} // namespace

std::unique_ptr<llvm::Module> generate(Program& program, Middle& middle, llvm::LLVMContext& context, const MakeBridges& makeBridges,
    llvm::TargetMachine& target, const TargetOptions& options, Homes& homes, std::string& problem)
{
    Generator generator(program, middle, context, target, options);
    std::unique_ptr<llvm::Module> module = generator.run();
    if (!generator.problem.empty())
    {
        problem = generator.problem;
        return nullptr;
    }
    std::string mistakes;
    llvm::raw_string_ostream stream(mistakes);
    if (llvm::verifyModule(*module, &stream))
    {
        problem = "the compiler made code that is not valid\n" + mistakes;
        return nullptr;
    }
    const CallWriter& calls = generator.neededCalls();
    const auto isWanted = [&](const std::string& name) { return module->getFunction(name) != nullptr; };
    for (std::unique_ptr<llvm::Module>& bridges : makeBridges(calls.isEmpty() ? "" : calls.text(), calls.usesHeaders(), isWanted, problem))
    {
        if (problem.empty())
        {
            generator.addBridges(*module, std::move(bridges));
            problem = generator.problem;
        }
    }
    if (!problem.empty())
    {
        return nullptr;
    }
    chooseAllocator(*module, hasOwnAllocator(options, target.getTargetTriple()));
    homes = std::move(generator.homes);
    return module;
}

} // namespace tempra
