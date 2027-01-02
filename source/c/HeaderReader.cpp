#include "c/HeaderReader.h"

#include "c/Cache.h"
#include "c/Calls.h"
#include "text/CommentText.h"

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/ASTContext.h>
#include <clang/AST/Attr.h>
#include <clang/AST/Decl.h>
#include <clang/AST/Expr.h>
#include <clang/AST/RecordLayout.h>
#include <clang/Basic/SourceManager.h>
#include <clang/Basic/TargetInfo.h>
#include <clang/CodeGen/CodeGenAction.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendActions.h>
#include <clang/Frontend/TextDiagnosticPrinter.h>
#include <clang/Lex/HeaderSearchOptions.h>
#include <clang/Lex/PPCallbacks.h>
#include <clang/Lex/Pragma.h>
#include <clang/Lex/Preprocessor.h>
#include <clang/Lex/PreprocessorOptions.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <format>
#include <set>
#include <unordered_map>

namespace tempra
{

namespace
{

using clang::QualType;

/// What the names of the types start with that tell what a macro is.
constexpr std::string_view ProbePrefix = "tempraProbe_";
constexpr const char* ProbePragma = "tempra_probe_macros";

/// The file with an `#include` for each header, which snapshots are made from.
constexpr const char* ImportsName = "imports.cpp";

/// Changes whenever the records next to the snapshots mean something else.
constexpr const char* SnapshotFormat = "1\n";

/// Arithmetic on literals happens in this width.
constexpr unsigned LiteralBits = 256;

} // namespace

std::optional<size_t> HeaderReader::importOf(const clang::SourceManager& manager, clang::SourceLocation place) const
{
    if (place.isInvalid())
    {
        return std::nullopt;
    }
    place = manager.getExpansionLoc(place);
    while (manager.getFileID(place) != manager.getMainFileID())
    {
        place = manager.getIncludeLoc(manager.getFileID(place));
        if (place.isInvalid())
        {
            return std::nullopt;
        }
    }
    const size_t line = manager.getSpellingLineNumber(place) - 1;
    return line < roots.size() ? std::optional(line) : std::nullopt;
}

void HeaderReader::index()
{
    for (clang::Decl* decl : ast().getTranslationUnitDecl()->noload_decls())
    {
        if (auto* tag = llvm::dyn_cast<clang::TagDecl>(decl))
        {
            if (tag->getIdentifier() != nullptr)
            {
                names[view(tag->getName())].tag = tag;
            }
            if (const auto* list = llvm::dyn_cast<clang::EnumDecl>(tag))
            {
                for (clang::EnumConstantDecl* item : list->enumerators())
                {
                    names[view(item->getName())].ordinary = item;
                }
            }
        }
        else if (auto* named = llvm::dyn_cast<clang::NamedDecl>(decl); named != nullptr && named->getIdentifier() != nullptr)
        {
            const std::string_view name = view(named->getName());
            if (name.starts_with(ProbePrefix))
            {
                names[name.substr(ProbePrefix.size())].probe = llvm::dyn_cast<clang::TypedefDecl>(named);
            }
            else
            {
                names[name].ordinary = named;
            }
        }
    }
}

bool HeaderReader::isReachable(const Module& header, clang::SourceLocation place)
{
    const clang::SourceManager& manager = ast().getSourceManager();
    const auto file = manager.getFileEntryRefForID(manager.getFileID(manager.getExpansionLoc(place)));
    if (!file)
    {
        return false;
    }
    auto& all = reachable[&header];
    if (all.empty())
    {
        std::vector<const clang::FileEntry*> pending = {files[&header]};
        while (!pending.empty())
        {
            const clang::FileEntry* next = pending.back();
            pending.pop_back();
            if (all.insert(next).second)
            {
                pending.insert(pending.end(), includes[next].begin(), includes[next].end());
            }
        }
    }
    return all.contains(&file->getFileEntry());
}

bool HeaderReader::isReachable(const Module& header, const clang::Decl* decl)
{
    return decl != nullptr &&
        std::ranges::any_of(decl->redecls(), [&](const clang::Decl* one) { return isReachable(header, one->getLocation()); });
}

const Type* HeaderReader::map(QualType type, std::string& problem)
{
    if (const Type* known = sizeType(type))
    {
        return known;
    }
    // What it leads to or consists of keeps its name, because 'size_t' has a type of its own here.
    const auto* pointer = type->getAs<clang::PointerType>();
    const auto* array = ast().getAsConstantArrayType(type);
    type = type.getCanonicalType().getUnqualifiedType();
    const auto fail = [&](std::string_view reason)
    {
        problem = reason;
        return nullptr;
    };
    if (const auto* builtin = llvm::dyn_cast<clang::BuiltinType>(type))
    {
        return mapBuiltin(*builtin, problem);
    }
    if (pointer != nullptr)
    {
        // Some systems mark the ones that are never null, and others do not. A
        // program has to fit them all.
        const Type* target = mapPointee(pointer->getPointeeType(), problem);
        return target == nullptr ? target : types.optional(target);
    }
    if (array != nullptr)
    {
        const Type* element = map(array->getElementType(), problem);
        return element != nullptr ? types.array(element, array->getZExtSize()) : nullptr;
    }
    if (const auto* list = type->getAs<clang::EnumType>())
    {
        const clang::EnumDecl* decl = list->getDecl()->getDefinitionOrSelf();
        const QualType integer = decl->getIntegerType();
        return integer.isNull() ? types.int32 : map(integer, problem);
    }
    if (const auto* record = type->getAsRecordDecl())
    {
        StructInfo& info = structOf(*record);
        if (info.isOpaque)
        {
            return fail(info.hidden.empty() ? "the header does not say what is in it" : std::string_view(info.hidden.begin()->second));
        }
        return info.type;
    }
    if (type->isArrayType())
    {
        return fail("it is an array of unknown length");
    }
    if (type->isAtomicType())
    {
        return fail("atomic types from C are not supported yet");
    }
    if (const auto* vector = type->getAs<clang::VectorType>())
    {
        const Type* element = map(vector->getElementType(), problem);
        if (element == nullptr)
        {
            return nullptr;
        }
        if (element->isNumber() && vector->getNumElements() <= 256)
        {
            const Type* made = types.vector(element, vector->getNumElements());
            if (std::bit_ceil(element->bits / 8 * made->length) == static_cast<uint64_t>(ast().getTypeSizeInChars(type).getQuantity()))
            {
                return made;
            }
        }
        return fail("Tempra has no vector type like it");
    }
    return fail(std::format("Tempra has no type like '{}'", type.getAsString()));
}

const Type* HeaderReader::sizeType(QualType type)
{
    while (true)
    {
        // Clang has names of its own in functions that it knows, such as `strlen`.
        if (const auto* sugar = type->getAs<clang::PredefinedSugarType>())
        {
            return sugar->getKind() == clang::PredefinedSugarType::Kind::SizeT ? types.usize : types.isize;
        }
        const auto* alias = type->getAs<clang::TypedefType>();
        if (alias == nullptr)
        {
            return nullptr;
        }
        const llvm::StringRef name = alias->getDecl()->getName();
        if (name == "size_t" || name == "uintptr_t")
        {
            return types.usize;
        }
        if (name == "ptrdiff_t" || name == "ssize_t" || name == "intptr_t")
        {
            return types.isize;
        }
        type = alias->getDecl()->getUnderlyingType();
    }
}

const Type* HeaderReader::mapBuiltin(const clang::BuiltinType& type, std::string& problem)
{
    using clang::BuiltinType;
    switch (type.getKind())
    {
    case BuiltinType::Void: return types.voidType;
    case BuiltinType::Bool: return types.boolean;
    case BuiltinType::Char_S:
    case BuiltinType::Char_U:
    case BuiltinType::Char8: return types.char8;
    case BuiltinType::Char16: return types.find("char16");
    case BuiltinType::Char32: return types.char32;
    default: break;
    }
    const uint64_t bits = ast().getTypeSize(&type);
    if (type.isInteger())
    {
        return types.find(std::format("{}int{}", type.isSignedInteger() ? "" : "u", bits));
    }
    if (type.isFloatingPoint())
    {
        const llvm::fltSemantics& semantics = ast().getFloatTypeSemantics(QualType(&type, 0));
        if (&semantics == &llvm::APFloat::IEEEhalf() || &semantics == &llvm::APFloat::IEEEsingle() ||
            &semantics == &llvm::APFloat::IEEEdouble() || &semantics == &llvm::APFloat::IEEEquad())
        {
            return types.find(std::format("float{}", bits));
        }
        problem = "the 'long double' of this system has no type here";
        return nullptr;
    }
    problem = "it has a type that exists only in C";
    return nullptr;
}

const Type* HeaderReader::mapPointee(QualType target, std::string& problem)
{
    if (const auto* function = target->getAs<clang::FunctionType>())
    {
        return mapFunction(*function, problem);
    }
    const bool isMutable = !target.isConstQualified();
    if (const auto* record = target->getAsRecordDecl())
    {
        return types.pointer(structBehind(*record).type, isMutable, Ownership::Raw);
    }
    std::string ignored;
    const Type* element = map(target, ignored);
    // The address of something unknown is still an address.
    return types.pointer(element != nullptr ? element : types.voidType, isMutable, Ownership::Raw);
}

const Type* HeaderReader::mapFunction(const clang::FunctionType& function, std::string& problem)
{
    const Type* result = map(function.getReturnType(), problem);
    std::vector<const Type*> parameters;
    // Without a name for a struct, Clang cannot help with a call.
    const auto isPassed = [](const Type* type) { return type != nullptr && (!isAggregate(type) || existsInC(type)); };
    const bool isOfWindows = function.getCallConv() == clang::CC_X86StdCall;
    bool isPlain = isPassed(result) && (function.getCallConv() == clang::CC_C || isOfWindows);
    if (const auto* full = llvm::dyn_cast<clang::FunctionProtoType>(&function))
    {
        isPlain &= !full->isVariadic();
        for (const QualType parameter : full->getParamTypes())
        {
            const Type* type = isPlain ? map(parameter, problem) : nullptr;
            isPlain &= isPassed(type);
            parameters.push_back(type);
        }
    }
    if (!isPlain)
    {
        problem = "function pointers with '...', unnamed structs or unknown types are not supported yet";
        return nullptr;
    }
    return types.function(result, parameters, std::vector(parameters.size(), PassMode::Read), Ownership::Raw, isOfWindows);
}

StructInfo& HeaderReader::structOf(const clang::RecordDecl& declaration)
{
    const auto* record = llvm::cast<clang::RecordDecl>(declaration.getCanonicalDecl());
    StructInfo*& info = records[record];
    if (info != nullptr)
    {
        return *info;
    }
    info = &program.structs.emplace_back();
    const clang::TypedefNameDecl* alias = declaration.getTypedefNameForAnonDecl();
    info->name = declaration.getIdentifier() != nullptr ? view(declaration.getName())
        : alias != nullptr                              ? view(alias->getName())
        : declaration.isUnion()                         ? "unnamed union"
                                                        : "unnamed struct";
    info->type = types.structure(info->name, info);
    info->module = current;
    info->isForeign = true;
    info->isUnion = declaration.isUnion();
    info->isPlaced = true;
    if (declaration.getIdentifier() != nullptr)
    {
        info->nameInC = std::string(declaration.isUnion() ? "union " : "struct ") + declaration.getName().str();
    }
    else if (alias != nullptr)
    {
        info->nameInC = alias->getName().str();
    }
    info->state = State::Done;
    info->defaults = info->bases = info->conformance = State::Done;
    info->slotsDone = true;
    // Pointers in its fields may lead back here, so the entry comes first.
    StructInfo& result = *info;
    fill(result, *record);
    return result;
}

void HeaderReader::fill(StructInfo& info, const clang::RecordDecl& declaration)
{
    const clang::RecordDecl* record = declaration.getDefinition();
    if (record == nullptr || record->isInvalidDecl())
    {
        info.isOpaque = true;
        return;
    }
    const clang::ASTRecordLayout& layout = ast().getASTRecordLayout(record);
    info.size = static_cast<uint64_t>(layout.getSize().getQuantity());
    info.alignment = static_cast<uint64_t>(layout.getAlignment().getQuantity());
    std::vector<Field> fields;
    addFields(info, *record, 0, false, fields);
    info.fields = program.arena.copy(fields);
}

void HeaderReader::addFields(StructInfo& info, const clang::RecordDecl& record, uint64_t start, bool isShared, std::vector<Field>& fields)
{
    const clang::ASTRecordLayout& layout = ast().getASTRecordLayout(&record);
    const auto members = std::ranges::distance(record.fields());
    isShared |= record.isUnion() && members > 1;
    for (const clang::FieldDecl* member : record.fields())
    {
        const uint64_t bit = layout.getFieldOffset(member->getFieldIndex());
        const uint64_t offset = start + bit / 8;
        if (member->isAnonymousStructOrUnion())
        {
            addFields(info, *member->getType()->getAsRecordDecl(), offset, isShared, fields);
            continue;
        }
        const std::string_view name = member->getIdentifier() != nullptr ? view(member->getName()) : "";
        std::string problem;
        const Type* type = nullptr;
        if (member->isUnnamedBitField())
        {
            continue;
        }
        type = map(member->getType(), problem);
        if (type == nullptr)
        {
            info.hidden[name] = problem;
            info.hidesPointer = true;
            continue;
        }
        Field field{.name = name, .type = type, .access = Access::Public};
        field.offset = offset;
        field.isShared = isShared;
        if (member->isBitField())
        {
            field.bitCount = member->getBitWidthValue();
            field.firstBit = static_cast<unsigned>(bit % 8);
        }
        fields.push_back(field);
    }
}

std::optional<CSymbol> HeaderReader::findDeclared(const Module& header, std::string_view name)
{
    const auto found = names.find(name);
    const Names known = found != names.end() ? found->second : Names{};
    std::optional<CSymbol> result;
    if (isReachable(header, known.ordinary))
    {
        result = symbolOf(*known.ordinary);
    }
    if (isReachable(header, known.tag) && (!result || result->type == nullptr))
    {
        // `struct stat` and the function `stat` go by one name here.
        CSymbol tag = typeSymbol(ast().getCanonicalTagType(known.tag));
        if (!result || !result->problem.empty())
        {
            result = std::move(tag);
        }
        else
        {
            result->type = tag.type;
        }
    }
    return result;
}

std::optional<CSymbol> HeaderReader::find(const Module& header, std::string_view name, int depth)
{
    clang::Preprocessor& preprocessor = compiler->getPreprocessor();
    const clang::MacroInfo* macro = preprocessor.getMacroInfo(preprocessor.getIdentifierInfo(llvm::StringRef(name)));
    if (macro != nullptr && !isReachable(header, macro->getDefinitionLoc()) &&
        !preprocessor.getSourceManager().isWrittenInBuiltinFile(macro->getDefinitionLoc()))
    {
        macro = nullptr;
    }
    if (macro != nullptr && !macro->isFunctionLike())
    {
        const std::string_view other = soleName(*macro);
        // `#define stdout stdout` only tells that the name exists.
        if (std::optional<CSymbol> own = other == name ? findDeclared(header, name) : std::nullopt)
        {
            return own;
        }
        if (!other.empty() && depth < 20)
        {
            if (std::optional<CSymbol> target = find(header, other, depth + 1))
            {
                return target;
            }
        }
        const auto found = names.find(name);
        return macroSymbol(name, found != names.end() ? found->second.probe : nullptr, *macro);
    }
    std::optional<CSymbol> result = findDeclared(header, name);
    if (!result && macro != nullptr)
    {
        return CSymbol{.problem = "it is a macro with parameters, which only C can use"};
    }
    return result;
}

std::string_view HeaderReader::soleName(const clang::MacroInfo& macro)
{
    const clang::IdentifierInfo* name = nullptr;
    for (const clang::Token& token : macro.tokens())
    {
        if (token.is(clang::tok::l_paren) || token.is(clang::tok::r_paren))
        {
            continue;
        }
        if (name != nullptr || token.getIdentifierInfo() == nullptr)
        {
            return {};
        }
        name = token.getIdentifierInfo();
    }
    return name != nullptr ? view(name->getName()) : std::string_view();
}

CSymbol HeaderReader::typeSymbol(QualType type)
{
    CSymbol result;
    // A struct that is only declared is still good for pointers.
    const auto* record = type->getAsRecordDecl();
    result.type = record != nullptr ? structOf(*record).type : map(type, result.problem);
    return result;
}

const CSymbol& HeaderReader::symbolOf(const clang::NamedDecl& declaration)
{
    const auto [entry, isNew] = symbols.try_emplace(declaration.getCanonicalDecl());
    if (isNew)
    {
        CSymbol made = makeSymbol(declaration);
        symbols[declaration.getCanonicalDecl()] = std::move(made);
    }
    return symbols[declaration.getCanonicalDecl()];
}

CSymbol HeaderReader::makeSymbol(const clang::NamedDecl& declaration)
{
    std::string reason;
    if (declaration.getAvailability(&reason) == clang::AR_Unavailable)
    {
        return {.problem = reason.empty() ? "the header marks it as unavailable" : reason};
    }
    if (const auto* alias = llvm::dyn_cast<clang::TypedefNameDecl>(&declaration))
    {
        return typeSymbol(ast().getTypedefType(clang::ElaboratedTypeKeyword::None, std::nullopt, alias));
    }
    if (const auto* item = llvm::dyn_cast<clang::EnumConstantDecl>(&declaration))
    {
        const auto* list = llvm::cast<clang::EnumDecl>(item->getDeclContext());
        const bool isNamed = list->getIdentifier() != nullptr || list->getTypedefNameForAnonDecl() != nullptr;
        std::string ignored;
        return {.value = integer(item->getInitVal(), isNamed ? map(list->getIntegerType(), ignored) : nullptr)};
    }
    if (const auto* variable = llvm::dyn_cast<clang::VarDecl>(&declaration))
    {
        return makeGlobal(*variable);
    }
    if (const auto* function = llvm::dyn_cast<clang::FunctionDecl>(&declaration))
    {
        return makeFunction(*function);
    }
    return {.problem = "it is neither a type, a function, a variable nor a constant"};
}

CSymbol HeaderReader::makeGlobal(const clang::VarDecl& variable)
{
    CSymbol result;
    const Type* type = map(variable.getType(), result.problem);
    if (type == nullptr)
    {
        return result;
    }
    if (!variable.isExternallyVisible() || variable.getAnyInitializer() != nullptr)
    {
        const clang::Expr* value = variable.getAnyInitializer();
        if (value == nullptr || !variable.getType().isConstQualified())
        {
            return {.problem = "every C file has its own copy of this variable"};
        }
        return constant(*value, "its value is not a constant that this compiler understands");
    }
    Global& global = program.globals.emplace_back();
    global.name = view(variable.getName());
    global.type = type;
    global.isMutable = !variable.getType().isConstQualified();
    global.module = current;
    global.access = Access::Public;
    global.state = State::Done;
    global.isExtern = true;
    global.isThreadLocal = variable.getTLSKind() != clang::VarDecl::TLS_None;
    global.linkName = linkName(variable);
    return {.global = &global};
}

std::string HeaderReader::linkName(const clang::NamedDecl& declaration)
{
    // LLVM uses a name after this byte exactly as it is.
    const auto* label = declaration.getAttr<clang::AsmLabelAttr>();
    return label != nullptr ? "\1" + label->getLabel().str() : declaration.getName().str();
}

CSymbol HeaderReader::makeFunction(const clang::FunctionDecl& function)
{
    const llvm::StringRef name = function.getName();
    if (function.hasAttr<clang::ReturnsTwiceAttr>() || name == "setjmp" || name == "_setjmp" || name == "sigsetjmp" || name == "vfork")
    {
        return {.problem = "it returns twice, which works only in C"};
    }
    if (name == "alloca")
    {
        return {.problem = "it reserves memory in the function that calls it, which works only in C"};
    }
    const clang::CallingConv convention = function.getType()->castAs<clang::FunctionType>()->getCallConv();
    if (convention != clang::CC_C && convention != clang::CC_X86StdCall)
    {
        return {.problem = "it has a calling convention that is not supported yet"};
    }
    std::string problem;
    const Type* result = function.isNoReturn() ? types.never : map(function.getReturnType(), problem);
    if (result == nullptr)
    {
        return {.problem = "its result cannot be used: " + problem};
    }
    // A struct without a name can only be passed where the header names it.
    const auto isUnnamed = [](const Type* type) { return isAggregate(type) && !existsInC(type); };
    bool needsBridge = isUnnamed(result) || function.isInlined() || !function.isExternallyVisible();
    bool hasPointer = holdsPointer(result);
    std::vector<Local*> parameters;
    std::vector<const Type*> parameterTypes;
    for (const clang::ParmVarDecl* parameter : function.parameters())
    {
        const Type* type = map(parameter->getType(), problem);
        if (type == nullptr)
        {
            return {.problem = std::format("its parameter {} cannot be used: {}", parameters.size() + 1, problem)};
        }
        needsBridge |= isUnnamed(type);
        hasPointer |= holdsPointer(type);
        Local* local = program.arena.create<Local>();
        local->name = view(parameter->getName());
        local->type = type;
        local->isParameter = true;
        local->mode = PassMode::Read;
        parameters.push_back(local);
        parameterTypes.push_back(type);
    }
    if (needsBridge && function.isVariadic())
    {
        return {.problem = "it takes '...' and also needs help from C, which is not supported yet"};
    }
    Function& made = program.functions.emplace_back();
    made.name = view(name);
    made.module = current;
    made.access = Access::Public;
    made.linkName = linkName(function);
    made.result = made.success = result;
    made.signature = made.check = State::Done;
    made.parameters = std::move(parameters);
    made.defaults.resize(parameterTypes.size());
    made.type = types.function(result, parameterTypes, std::vector(parameterTypes.size(), PassMode::Read), Ownership::Borrowed,
        convention == clang::CC_X86StdCall && !needsBridge);
    made.isExtern = true;
    made.isVariadic = function.isVariadic();
    made.isResultOptional = !function.hasAttr<clang::WarnUnusedResultAttr>();
    // The compiler cannot see what C does with a pointer.
    made.isUnsafe = hasPointer || made.isVariadic;
    if (needsBridge)
    {
        made.linkName = BridgePrefix + name.str();
        made.isBridge = true;
        bridged.push_back(&function);
    }
    return {.functions = {&made}};
}

Expr* HeaderReader::make(ExprKind kind, const Type* type)
{
    Expr* expr = program.arena.create<Expr>();
    expr->kind = kind;
    expr->type = type;
    return expr;
}

Expr* HeaderReader::integer(const llvm::APSInt& value, const Type* natural)
{
    Expr* expr = make(ExprKind::Integer, types.int32);
    expr->integer = &program.integers.emplace_back(value.extend(LiteralBits), false);
    expr->isUntyped = true;
    expr->natural = natural;
    return expr;
}

CSymbol HeaderReader::macroSymbol(std::string_view name, const clang::TypedefDecl* probe, const clang::MacroInfo& macro)
{
    constexpr std::string_view noValue = "this macro has no value";
    if (macro.getNumTokens() == 0)
    {
        return {.problem = "this macro is empty"};
    }
    if (probe == nullptr || probe->isInvalidDecl())
    {
        return {.problem = std::string(noValue)};
    }
    const QualType type = probe->getUnderlyingType();
    if (const auto* expression = llvm::dyn_cast<clang::TypeOfExprType>(type))
    {
        CSymbol result = constant(*expression->getUnderlyingExpr(), noValue);
        return result.value != nullptr ? result : computed(name, *expression->getUnderlyingExpr(), noValue);
    }
    if (const auto* named = llvm::dyn_cast<clang::TypeOfType>(type))
    {
        return typeSymbol(named->getUnmodifiedType());
    }
    return {.problem = std::string(noValue)};
}

CSymbol HeaderReader::computed(std::string_view macro, const clang::Expr& expression, std::string_view otherwise)
{
    const QualType type = expression.getType();
    std::string problem;
    const Type* value =
        expression.containsErrors() || expression.isValueDependent() || type->isFunctionType() ? nullptr : map(type, problem);
    if (value == nullptr || value->is(TypeKind::Void))
    {
        return {.problem = problem.empty() ? std::string(otherwise) : problem};
    }
    const bool isPlace = expression.isLValue() && expression.getObjectKind() == clang::OK_Ordinary;
    const Type* result = isPlace ? types.pointer(value, !type.isConstQualified(), Ownership::Raw) : value;
    if (!isPlace && isAggregate(value))
    {
        return {.problem = std::string(otherwise)};
    }
    Function& made = program.functions.emplace_back();
    made.name = program.texts.emplace_back(macro);
    made.module = current;
    made.access = Access::Public;
    made.linkName = std::format("{}macro_{}", BridgePrefix, macro);
    made.result = made.success = result;
    made.signature = made.check = State::Done;
    made.type = types.function(result, {}, {});
    made.isExtern = made.isBridge = true;
    const std::string head = std::format("__typeof__({}) ", macro);
    macros += isPlace        ? std::format("{}*{}(void) {{ return &({}); }}\n", head, made.linkName, macro)
        : hasRulesInC(value) ? std::format("void {}({}*result) {{ *result = ({}); }}\n", made.linkName, head, macro)
                             : std::format("{}{}(void) {{ return ({}); }}\n", head, made.linkName, macro);
    Expr* call = make(ExprKind::Call, result);
    call->a = make(ExprKind::Function, made.type);
    call->a->function = &made;
    if (!isPlace)
    {
        return {.value = call};
    }
    Expr* place = make(ExprKind::Dereference, value);
    place->a = call;
    // A name for a variable, and not a call that finds the one of this thread like `errno`.
    const clang::Expr* root = expression.IgnoreParenCasts();
    while (llvm::isa<clang::MemberExpr>(root) && !llvm::cast<clang::MemberExpr>(root)->isArrow())
    {
        root = llvm::cast<clang::MemberExpr>(root)->getBase()->IgnoreParenCasts();
    }
    const auto* named = llvm::dyn_cast<clang::DeclRefExpr>(root);
    const auto* variable = named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl()) : nullptr;
    const bool isShared = variable != nullptr && variable->getTLSKind() == clang::VarDecl::TLS_None;
    return {.value = place, .isChangeable = isShared && !type.isConstQualified()};
}

CSymbol HeaderReader::constant(const clang::Expr& expression, std::string_view otherwise)
{
    const clang::Expr* inner = expression.IgnoreParenCasts();
    const QualType type = expression.getType();
    CSymbol result;
    if (const auto* literal = llvm::dyn_cast<clang::StringLiteral>(inner);
        literal != nullptr && literal->getCharByteWidth() == 1 && (type->isPointerType() || type->isArrayType()))
    {
        result.value = make(ExprKind::String, types.text);
        result.value->text = program.texts.emplace_back(literal->getBytes());
        return result;
    }
    clang::Expr::EvalResult evaluated;
    const bool isKnown = !expression.containsErrors() && !expression.isValueDependent() && !type->isArrayType() &&
        expression.EvaluateAsRValue(evaluated, ast()) && !evaluated.HasSideEffects;
    const Type* natural = isKnown ? map(type, result.problem) : nullptr;
    if (natural == nullptr)
    {
        result.problem = result.problem.empty() ? otherwise : result.problem;
        return result;
    }
    const clang::APValue& value = evaluated.Val;
    if (value.isInt())
    {
        result.value = integer(value.getInt(), natural);
        if (natural->is(TypeKind::Bool) || natural->is(TypeKind::Character))
        {
            result.value->type = natural;
            result.value->isUntyped = false;
            result.value->natural = nullptr;
            result.value->integer =
                &program.integers.emplace_back(value.getInt().extOrTrunc(natural->is(TypeKind::Bool) ? 1 : natural->bits), true);
        }
        else if (natural == types.int32)
        {
            result.value->natural = nullptr;
        }
    }
    else if (value.isFloat() && value.getFloat().isFinite())
    {
        llvm::APFloat number = value.getFloat();
        bool isInexact = false;
        number.convert(llvm::APFloat::IEEEquad(), llvm::APFloat::rmNearestTiesToEven, &isInexact);
        result.value = make(ExprKind::Float, types.float64);
        result.value->real = &program.reals.emplace_back(number);
        result.value->isUntyped = true;
        result.value->natural = natural;
    }
    else if (value.isLValue() && value.getLValueBase().isNull() && natural->isNullable())
    {
        const auto address = static_cast<uint64_t>(value.getLValueOffset().getQuantity());
        if (address == 0)
        {
            result.value = make(ExprKind::Null, types.optional(types.voidType));
        }
        else
        {
            // Such as MAP_FAILED, which is -1 as a pointer.
            Expr* number = make(ExprKind::Integer, types.usize);
            number->integer = &program.integers.emplace_back(llvm::APInt(64, address), true);
            result.value = make(ExprKind::Convert, natural);
            result.value->a = number;
            result.value->conversion = Conversion::Reinterpret;
        }
    }
    else
    {
        result.problem = otherwise;
    }
    return result;
}

std::string HeaderReader::bridgeTo(const clang::FunctionDecl& function)
{
    const clang::PrintingPolicy policy(ast().getLangOpts());
    const auto declare = [&](QualType type, std::string name)
    {
        type.getUnqualifiedType().getAsStringInternal(name, policy);
        return name;
    };
    const auto inMemory = [&](QualType type)
    {
        std::string ignored;
        return hasRulesInC(map(type, ignored));
    };
    const std::string name = function.getName().str();
    std::string parameters;
    std::string arguments;
    const QualType result = function.getReturnType();
    if (inMemory(result))
    {
        parameters = declare(result, "*result");
    }
    for (size_t i = 0; i < function.getNumParams(); ++i)
    {
        const QualType type = function.getParamDecl(static_cast<unsigned>(i))->getType();
        const std::string place = std::format("a{}", i);
        parameters += (parameters.empty() ? "" : ", ") + declare(type, inMemory(type) ? "*" + place : place);
        arguments += (i == 0 ? "" : ", ") + (inMemory(type) ? "*" + place : place);
    }
    const std::string head = std::format("{}{}({})", BridgePrefix, name, parameters.empty() ? "void" : parameters);
    const std::string call = std::format("({})({});", name, arguments);
    // Intrinsics are only for processors with certain features.
    const auto* target = function.getAttr<clang::TargetAttr>();
    const std::string features =
        target == nullptr ? "" : std::format("__attribute__((target(\"{}\"))) ", std::string_view(target->getFeaturesStr()));
    return features + (inMemory(result) ? "void " + head : declare(result, head)) + " { " +
        (inMemory(result)              ? "*result = "
                : result->isVoidType() ? ""
                                       : "return ") +
        call + " }\n";
}

// ---------------------------------------------------------------- the parts that Clang calls

/// Keeps the first error of each header. Errors in the probes are expected.
struct HeaderReader::Diagnostics : clang::DiagnosticConsumer
{
    HeaderReader& reader;

    explicit Diagnostics(HeaderReader& reader) : reader(reader) {}

    void HandleDiagnostic(clang::DiagnosticsEngine::Level level, const clang::Diagnostic& diagnostic) override
    {
        if (level < clang::DiagnosticsEngine::Error)
        {
            return;
        }
        llvm::SmallString<128> message;
        diagnostic.FormatDiagnostic(message);
        if (!diagnostic.hasSourceManager() || diagnostic.getLocation().isInvalid())
        {
            reader.problems.try_emplace(nullptr, message.str());
            return;
        }
        const clang::SourceManager& manager = diagnostic.getSourceManager();
        if (const auto line = reader.importOf(manager, diagnostic.getLocation()))
        {
            const clang::PresumedLoc place = manager.getPresumedLoc(diagnostic.getLocation());
            reader.problems.try_emplace(
                reader.roots[*line], std::format("{}:{}: {}", place.getFilename(), place.getLine(), message.c_str()));
        }
    }
};

/// Remembers which file includes which.
struct HeaderReader::Includes : clang::PPCallbacks
{
    HeaderReader& reader;
    const clang::SourceManager& manager;

    Includes(HeaderReader& reader, const clang::SourceManager& manager) : reader(reader), manager(manager) {}

    void InclusionDirective(clang::SourceLocation place, const clang::Token&, llvm::StringRef, bool, clang::CharSourceRange,
        clang::OptionalFileEntryRef file, llvm::StringRef, llvm::StringRef, const clang::Module*, bool,
        clang::SrcMgr::CharacteristicKind) override
    {
        if (!file)
        {
            return;
        }
        const clang::FileID from = manager.getFileID(manager.getExpansionLoc(place));
        if (from == manager.getMainFileID())
        {
            if (const auto line = reader.importOf(manager, place))
            {
                reader.files[reader.roots[*line]] = &file->getFileEntry();
            }
        }
        else if (const auto entry = manager.getFileEntryRefForID(from))
        {
            reader.includes[&entry->getFileEntry()].insert(&file->getFileEntry());
        }
    }
};

/// Runs after all headers. Adds a typedef for each macro that the program may
/// use, because Clang works out what a macro is only where it is used.
struct HeaderReader::Probe : clang::PragmaHandler
{
    HeaderReader& reader;

    explicit Probe(HeaderReader& reader) : PragmaHandler(ProbePragma), reader(reader) {}

    void HandlePragma(clang::Preprocessor& preprocessor, clang::PragmaIntroducer, clang::Token& first) override
    {
        const clang::SourceLocation place = first.getLocation();
        preprocessor.DiscardUntilEndOfDirective();
        std::string text;
        for (const std::string& start : reader.wantedNames)
        {
            // A macro that is just a name leads to the next one.
            std::string name = start;
            for (int steps = 0; steps < 20 && !name.empty(); ++steps)
            {
                const clang::MacroInfo* macro = preprocessor.getMacroInfo(preprocessor.getIdentifierInfo(name));
                if (macro == nullptr || !isExpression(*macro))
                {
                    break;
                }
                text += std::format("typedef __typeof__({}) {}{};\n", name, ProbePrefix, name);
                name = soleName(*macro);
            }
        }
        const clang::FileID file = preprocessor.getSourceManager().createFileID(
            llvm::MemoryBuffer::getMemBufferCopy(text, "<macros>"), clang::SrcMgr::C_User, 0, 0, place);
        preprocessor.EnterSourceFile(file, nullptr, place);
    }

    /// Whether the text of a macro could be a value or a type. It must not be
    /// able to change the meaning of what comes after it.
    static bool isExpression(const clang::MacroInfo& macro)
    {
        if (macro.isFunctionLike() || macro.getNumTokens() == 0)
        {
            return false;
        }
        std::string open;
        for (const clang::Token& token : macro.tokens())
        {
            switch (token.getKind())
            {
            case clang::tok::l_paren: open += ')'; break;
            case clang::tok::l_square: open += ']'; break;
            case clang::tok::l_brace: open += '}'; break;
            case clang::tok::r_paren:
            case clang::tok::r_square:
            case clang::tok::r_brace:
            {
                const char closing = token.is(clang::tok::r_paren) ? ')' : token.is(clang::tok::r_square) ? ']' : '}';
                if (open.empty() || open.back() != closing)
                {
                    return false;
                }
                open.pop_back();
                break;
            }
            case clang::tok::comma:
                if (open.empty())
                {
                    return false;
                }
                break;
            case clang::tok::semi:
            case clang::tok::hash:
            case clang::tok::hashhash: return false;
            default: break;
            }
        }
        return open.empty();
    }
};

struct HeaderReader::Action : clang::ASTFrontendAction
{
    HeaderReader& reader;

    explicit Action(HeaderReader& reader) : reader(reader) {}

    std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(clang::CompilerInstance& compiler, llvm::StringRef) override
    {
        clang::Preprocessor& preprocessor = compiler.getPreprocessor();
        preprocessor.addPPCallbacks(std::make_unique<Includes>(reader, compiler.getSourceManager()));
        preprocessor.AddPragmaHandler(new Probe(reader)); // The preprocessor deletes it.
        return std::make_unique<clang::ASTConsumer>();
    }
};

/// The values between braces in a text are not tokens of the file. A name too
/// many does no harm, so this takes all that follow a dot.
void HeaderReader::addNamesInText(std::string_view text)
{
    const auto isPartOfName = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
    for (size_t dot = text.find('.'); dot != std::string_view::npos; dot = text.find('.', dot + 1))
    {
        const std::string_view rest = text.substr(dot + 1);
        const auto length = static_cast<size_t>(std::ranges::find_if_not(rest, isPartOfName) - rest.begin());
        if (length > 0 && std::isdigit(static_cast<unsigned char>(rest[0])) == 0)
        {
            wantedNames.emplace(rest.substr(0, length));
        }
    }
}

/// Makes a snapshot, and writes down which file includes which.
struct HeaderReader::SnapshotAction : clang::GeneratePCHAction
{
    struct Files : clang::PPCallbacks
    {
        Snapshot& snapshot;
        const clang::SourceManager& manager;

        Files(Snapshot& snapshot, const clang::SourceManager& manager) : snapshot(snapshot), manager(manager) {}

        void InclusionDirective(clang::SourceLocation place, const clang::Token&, llvm::StringRef, bool, clang::CharSourceRange,
            clang::OptionalFileEntryRef file, llvm::StringRef, llvm::StringRef, const clang::Module*, bool,
            clang::SrcMgr::CharacteristicKind) override
        {
            place = manager.getExpansionLoc(place);
            const clang::FileID from = manager.getFileID(place);
            const auto entry = manager.getFileEntryRefForID(from);
            if (file && entry)
            {
                snapshot.files.emplace_back(
                    from == manager.getMainFileID() ? std::to_string(manager.getSpellingLineNumber(place) - 1) : entry->getName().str(),
                    file->getName().str());
            }
        }
    };

    Snapshot& snapshot;

    explicit SnapshotAction(Snapshot& snapshot) : snapshot(snapshot) {}

    std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(clang::CompilerInstance& compiler, llvm::StringRef file) override
    {
        compiler.getPreprocessor().addPPCallbacks(std::make_unique<Files>(snapshot, compiler.getSourceManager()));
        return clang::GeneratePCHAction::CreateASTConsumer(compiler, file);
    }
};

std::string HeaderReader::recordOf(const std::string& level) const
{
    const std::string folder = findCacheFolder("headers");
    if (folder.empty())
    {
        return {};
    }
    std::string key = SnapshotFormat + surroundings();
    for (const std::string& argument : commandFor(ImportsName))
    {
        key += argument + "\n";
    }
    return folder + "/" + hashOf(key + level + "\n" + imports) + ".txt";
}

HeaderReader::Snapshot HeaderReader::keptSnapshot(const std::string& record)
{
    const auto file = llvm::MemoryBuffer::getFile(record, false, false);
    if (!file)
    {
        return {};
    }
    auto [name, rest] = (*file)->getBuffer().split('\n');
    Snapshot result{.path = llvm::sys::path::parent_path(record).str() + "/" + name.str()};
    while (!rest.empty())
    {
        const auto [line, others] = rest.split('\n');
        const auto [from, to] = line.split('\t');
        result.files.emplace_back(from.str(), to.str());
        rest = others;
    }
    markAsUsed(record);
    markAsUsed(result.path);
    return llvm::sys::fs::exists(result.path) ? result : Snapshot{};
}

HeaderReader::Snapshot HeaderReader::makeSnapshot(const std::string& level, const std::string& record) const
{
    if (record.empty())
    {
        return {};
    }
    // Whoever reads the headers without a snapshot gets to see the problems.
    clang::IgnoringDiagConsumer ignored;
    const auto system = createFileSystem(options, {{ImportsName, imports + std::string(addition())}});
    std::vector<std::string> command = commandFor(ImportsName);
    command.insert(command.end() - 1, level);
    std::shared_ptr<clang::CompilerInvocation> invocation = createInvocation(command, system, ignored);
    const std::string folder = llvm::sys::path::parent_path(record).str();
    llvm::SmallString<128> path;
    if (invocation == nullptr || llvm::sys::fs::createUniqueFile(folder + "/%%%%%%%%%%%%%%%%.pch", path))
    {
        return {};
    }
    Snapshot result{.path = std::string(path)};
    invocation->getFrontendOpts().OutputFile = result.path;
    invocation->getFrontendOpts().ProgramAction = clang::frontend::GeneratePCH;
    clang::CompilerInstance maker(std::move(invocation));
    maker.setVirtualFileSystem(system);
    maker.setVerboseOutputStream(std::make_unique<llvm::raw_null_ostream>()); // It would get the number of errors.
    maker.createDiagnostics(&ignored, false);
    SnapshotAction making(result);
    const std::string old = keptSnapshot(record).path;
    // Clang compares times in whole seconds, so it would miss a change that comes right after this.
    const auto start = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    std::string text = llvm::sys::path::filename(path).str() + "\n";
    bool isMade = maker.ExecuteAction(making) && !maker.getDiagnostics().hasErrorOccurred();
    for (const auto& [from, to] : result.files)
    {
        llvm::sys::fs::file_status status;
        isMade &= llvm::StringRef(to).starts_with(VirtualFolder) ||
            (!llvm::sys::fs::status(to, status) && status.getLastModificationTime() < start && to.find('\n') == std::string::npos);
        text += from + "\t" + to + "\n";
    }
    const auto write = [&](llvm::raw_ostream& stream)
    {
        stream << text;
        return llvm::Error::success();
    };
    if (!isMade || llvm::errorToBool(llvm::writeToOutput(record, write)))
    {
        llvm::sys::fs::remove(path);
        return {};
    }
    if (!old.empty())
    {
        llvm::sys::fs::remove(old);
    }
    removeUnused(folder);
    return result;
}

void HeaderReader::startWith(const Snapshot& snapshot, clang::CompilerInvocation& invocation)
{
    if (!snapshot.path.empty())
    {
        invocation.getPreprocessorOpts().ImplicitPCHInclude = snapshot.path;
        // An update of the system changes its headers too.
        invocation.getHeaderSearchOpts().ModulesValidateSystemHeaders = true;
    }
}

bool HeaderReader::readAll(const Snapshot& snapshot)
{
    action.reset();
    compiler.reset();
    consumer = std::make_unique<Diagnostics>(*this);
    files.clear();
    includes.clear();
    const bool isWhole = snapshot.path.empty();
    const std::string text = imports + std::string(addition());
    const std::string probe = std::string("#pragma ") + ProbePragma + "\n";
    const std::string name = isCpp() ? "names.cpp" : "names.c";
    // Clang also looks for the file that the snapshot was made from.
    const auto system = createFileSystem(options, {{name, isWhole ? text + probe : probe}, {ImportsName, text}});
    std::vector<std::string> command = commandFor(name);
    command.insert(command.end() - 1, {"-fsyntax-only", "-ferror-limit=0", "-fno-spell-checking"});
    std::shared_ptr<clang::CompilerInvocation> invocation = createInvocation(command, system, *consumer);
    if (invocation == nullptr)
    {
        return false;
    }
    startWith(snapshot, *invocation);
    invocation->getFrontendOpts().SkipFunctionBodies = true;
    compiler = std::make_unique<clang::CompilerInstance>(std::move(invocation));
    compiler->setVirtualFileSystem(system);
    compiler->createDiagnostics(consumer.get(), false);
    if (!compiler->createTarget())
    {
        return false;
    }
    // The action is never ended, because that would throw the result away.
    action = std::make_unique<Action>(*this);
    if (!action->BeginSourceFile(*compiler, compiler->getFrontendOpts().Inputs[0]))
    {
        return false;
    }
    llvm::consumeError(action->Execute());
    for (const auto& [from, to] : snapshot.files)
    {
        if (!llvm::StringRef(to).starts_with(VirtualFolder))
        {
            noteInput(to);
        }
        const auto file = compiler->getFileManager().getOptionalFileRef(to);
        size_t line = 0;
        if (file && !llvm::StringRef(from).getAsInteger(10, line) && line < roots.size())
        {
            files[roots[line]] = &file->getFileEntry();
        }
        else if (const auto around = compiler->getFileManager().getOptionalFileRef(from); file && around)
        {
            includes[&around->getFileEntry()].insert(&file->getFileEntry());
        }
    }
    return true;
}

void HeaderReader::read(ModuleSet& set)
{
    if (std::ranges::none_of(set.headers, [&](const Module& header) { return header.isCpp == isCpp(); }))
    {
        return;
    }
    for (Module& header : set.headers)
    {
        if (header.isCpp != isCpp())
        {
            continue;
        }
        const std::string name = header.headerPath.empty() ? '<' + header.name + '>' : '"' + header.headerPath + '"';
        // All on one line, whose number tells which import it is.
        imports += "#include " + name + "\n";
        roots.push_back(&header);
    }
    for (const Module& module : set.modules)
    {
        const auto& tokens = module.tree.source.tokens;
        for (size_t i = 1; i < tokens.size(); ++i)
        {
            if (tokens[i - 1].kind == TokenKind::Dot)
            {
                wantedNames.emplace(module.file->text(tokens[i].range));
            }
        }
        for (const Token& token : tokens)
        {
            if (token.kind == TokenKind::String || token.kind == TokenKind::RawString)
            {
                addNamesInText(module.file->text(token.range));
            }
        }
    }

    const auto report = [&](const Module* header, const std::string& message, const std::string& hint)
    {
        for (Module& module : set.modules)
        {
            for (const auto& [node, target] : module.imports)
            {
                if (const auto* import = as<HeaderImportDecl>(node);
                    import != nullptr && import->isCpp == isCpp() && (header == nullptr || target == header))
                {
                    module.diagnostics.error(module.tree.source.tokens[import->header].range, message, hint);
                    if (header == nullptr)
                    {
                        return;
                    }
                }
            }
        }
    };

    const std::string_view language = isCpp() ? "C++" : "C";
    // Headers of C are read so fast that a snapshot is not worth it.
    const std::string record = isCpp() ? recordOf("-O0") : "";
    const auto start = [&](const Snapshot& snapshot)
    {
        const bool isRight = !snapshot.path.empty() && readAll(snapshot) && problems.empty();
        problems.clear();
        return isRight;
    };
    const bool isDone = start(keptSnapshot(record)) || start(makeSnapshot("-O0", record)) || readAll({});
    for (const auto& [header, problem] : problems)
    {
        if (header == nullptr)
        {
            report(nullptr, std::format("Clang cannot read {} headers: {}", language, problem), "");
        }
        else if (files.contains(header))
        {
            report(header, std::format("the {} header '{}' has an error", language, header->name), problem);
        }
        else
        {
            report(header, std::format("there is no {} header '{}'", language, header->name),
                llvm::Triple(options.triple).isOSDarwin() && findMacSdk().empty() && options.sysroot.empty()
                    ? "the headers of macOS come with Xcode. Name the folder of its SDK with '--sysroot <folder>'"
                    : "check the name, or name the folder that it is in with '-I<folder>', or with 'includeFolders' in 'project.tempra'");
        }
    }
    if (!isDone && problems.empty())
    {
        report(nullptr, std::format("Clang cannot read {} headers", language), "");
    }
    // Clang stops at a missing header, so the ones after it are not known.
    isRead = isDone && problems.empty();
    if (isRead)
    {
        index();
    }
}

std::optional<CSymbol> HeaderReader::find(const Module& header, std::string_view name)
{
    if (!isRead)
    {
        return CSymbol{.type = types.error};
    }
    current = const_cast<Module*>(&header);
    return find(header, name, 0);
}

std::optional<Headers::Description> HeaderReader::describe(const Module& header, std::string_view name)
{
    if (!isRead)
    {
        return std::nullopt;
    }
    const clang::SourceManager& manager = ast().getSourceManager();
    const auto at = [&](clang::SourceLocation place)
    {
        const clang::PresumedLoc known = manager.getPresumedLoc(manager.getExpansionLoc(place));
        Headers::Description result;
        if (known.isValid())
        {
            result.path = known.getFilename();
            result.place = {known.getLine(), known.getColumn()};
        }
        return result;
    };
    const std::vector<const clang::NamedDecl*> all = declarationsOf(header, name);
    const clang::NamedDecl* const declaration = all.empty() ? nullptr : all[0];
    if (declaration == nullptr)
    {
        if (std::ranges::find(roots, &header) == roots.end())
        {
            return std::nullopt; // A namespace has no macros.
        }
        clang::Preprocessor& preprocessor = compiler->getPreprocessor();
        const clang::MacroInfo* macro = preprocessor.getMacroInfo(preprocessor.getIdentifierInfo(llvm::StringRef(name)));
        if (macro == nullptr)
        {
            return std::nullopt;
        }
        Headers::Description result = at(macro->getDefinitionLoc());
        result.declaration = std::format("#define {}", name);
        for (const clang::Token& token : macro->tokens())
        {
            result.declaration +=
                (token.hasLeadingSpace() || &token == macro->tokens().data() ? " " : "") + preprocessor.getSpelling(token);
        }
        return result;
    }
    Headers::Description result = at(declaration->getLocation());
    clang::PrintingPolicy policy(ast().getLangOpts());
    policy.TerseOutput = true;
    policy.AnonymousTagNameStyle = llvm::to_underlying(clang::PrintingPolicy::AnonymousTagMode::Plain);
    policy.SuppressDeclAttributes = true;
    policy.Bool = true; // `_Bool` is only what the headers make of it.
    const auto commentOf = [&](const clang::Decl* decl)
    {
        const clang::RawComment* comment = ast().getRawCommentForAnyRedecl(decl);
        return comment != nullptr ? comment->getFormattedText(manager, ast().getDiagnostics()) : std::string();
    };
    result.comment = commentOf(declaration);

    // What a name for a struct or an enum means is in the struct or enum.
    const auto* alias = llvm::dyn_cast<clang::TypedefNameDecl>(declaration);
    const clang::TagDecl* tag = alias != nullptr ? alias->getUnderlyingType()->getAsTagDecl() : llvm::dyn_cast<clang::TagDecl>(declaration);
    if (alias != nullptr && tag != nullptr && ast().getCanonicalType(alias->getUnderlyingType()) != ast().getCanonicalTagType(tag))
    {
        tag = nullptr; // Such as a pointer to one.
    }
    const auto* generic = llvm::dyn_cast<clang::ClassTemplateDecl>(declaration);
    tag = generic != nullptr ? generic->getTemplatedDecl() : tag;
    const clang::TagDecl* definition = tag != nullptr ? tag->getDefinition() : nullptr;
    if (definition != nullptr)
    {
        if (alias == nullptr || definition->getName().empty() || definition->getName() == alias->getName())
        {
            const Headers::Description place = at(definition->getLocation());
            result.path = place.path;
            result.place = place.place;
        }
        else
        {
            llvm::raw_string_ostream stream(result.declaration);
            alias->print(stream, policy);
            stream << ";\n";
        }
        if (result.comment.empty())
        {
            result.comment = commentOf(definition);
        }
        const std::string known =
            alias != nullptr && definition->getName().empty() ? alias->getNameAsString() : definition->getNameAsString();
        if (generic != nullptr)
        {
            llvm::raw_string_ostream stream(result.declaration);
            generic->getTemplateParameters()->print(stream, ast(), policy);
            stream << "\n";
        }
        result.declaration += insideOf(*definition, known, policy, commentOf);
    }
    else
    {
        // C++ can have several functions with one name.
        constexpr size_t most = 8;
        for (const clang::NamedDecl* each : llvm::ArrayRef(all).take_front(most))
        {
            std::string text;
            llvm::raw_string_ostream stream(text);
            each->print(stream, policy);
            text.erase(0, text.starts_with("extern ") ? 7 : 0);
            result.declaration += (result.declaration.empty() ? "" : "\n") + text;
        }
        if (all.size() > most)
        {
            result.declaration += std::format("\n// and {} more", all.size() - most);
        }
    }

    if (const auto* type = llvm::dyn_cast<clang::TypeDecl>(declaration))
    {
        result.isType = true;
        const QualType value = alias != nullptr ? alias->getUnderlyingType() : QualType(ast().getCanonicalTypeDeclType(type));
        if (!value->isIncompleteType() && !value->isFunctionType() && !declaration->isInvalidDecl())
        {
            const clang::TypeInfo info = ast().getTypeInfo(value);
            result.size = info.Width / 8;
            result.alignment = info.Align / 8;
        }
        if (const auto* record = llvm::dyn_cast_or_null<clang::RecordDecl>(definition);
            record != nullptr && !record->isUnion() && result.size)
        {
            uint64_t used = 0;
            for (const clang::FieldDecl* field : record->fields())
            {
                used += field->isBitField()                ? *result.size * 8
                    : field->getType()->isIncompleteType() ? 0
                                                           : ast().getTypeSize(field->getType());
            }
            result.unused = used / 8 < *result.size ? *result.size - used / 8 : 0;
        }
    }
    return result;
}

std::string HeaderReader::insideOf(const clang::TagDecl& definition, const std::string& name, const clang::PrintingPolicy& policy,
    const std::function<std::string(const clang::Decl*)>& commentOf)
{
    constexpr size_t mostLines = 40;
    std::vector<std::pair<std::string, std::string>> lines; ///< Code, and what to say about it.
    size_t count = 0;
    // Only a short comment fits behind something.
    const auto about = [&](const clang::Decl* decl)
    {
        std::string text = commentOf(decl);
        std::ranges::replace(text, '\n', ' ');
        const size_t begin = std::min(text.find_first_not_of("< "), text.size());
        text = text.substr(begin, text.find_last_not_of(' ') + 1 - begin);
        return text.size() <= 90 ? text : "";
    };
    const auto add = [&](std::string code, std::string text)
    {
        if (++count <= mostLines)
        {
            lines.emplace_back(std::move(code), std::move(text));
        }
    };
    if (const auto* record = llvm::dyn_cast<clang::RecordDecl>(&definition))
    {
        const bool isKnown = !record->isInvalidDecl() && !record->isDependentContext();
        const clang::ASTRecordLayout* layout = isKnown ? &ast().getASTRecordLayout(record) : nullptr;
        for (const clang::FieldDecl* field : record->fields())
        {
            if (field->getAccess() == clang::AS_private || field->getAccess() == clang::AS_protected)
            {
                continue;
            }
            std::string code = field->getNameAsString();
            field->getType().getAsStringInternal(code, policy);
            std::string text;
            if (layout != nullptr && !field->isBitField() && !field->getType()->isIncompleteType())
            {
                text = bytesAt(static_cast<uint64_t>(ast().getTypeSizeInChars(field->getType()).getQuantity()),
                    layout->getFieldOffset(field->getFieldIndex()) / 8);
            }
            else if (field->isBitField())
            {
                code += std::format(" : {}", field->getBitWidthValue());
            }
            const std::string comment = about(field);
            add(code + ";", text + (text.empty() || comment.empty() ? "" : ". ") + comment);
        }
        for (const clang::Decl* member : record->decls())
        {
            const auto* named = llvm::dyn_cast<clang::NamedDecl>(member);
            if (named != nullptr && !named->isImplicit() && named->getAccess() == clang::AS_public &&
                llvm::isa<clang::FunctionDecl, clang::FunctionTemplateDecl>(named))
            {
                std::string code;
                llvm::raw_string_ostream stream(code);
                named->print(stream, policy);
                add(code + ";", about(named));
            }
        }
    }
    else if (const auto* list = llvm::dyn_cast<clang::EnumDecl>(&definition))
    {
        for (const clang::EnumConstantDecl* item : list->enumerators())
        {
            add(std::format("{} = {},", view(item->getName()), llvm::toString(item->getInitVal(), 10)), about(item));
        }
    }
    std::string result = std::format("{}{}{}", view(definition.getKindName()), name.empty() ? "" : " ", name);
    return result + "\n{\n" + linesWithComments(lines) + (count > mostLines ? std::format("    // and {} more\n", count - mostLines) : "") +
        "}";
}

std::vector<const clang::NamedDecl*> HeaderReader::declarationsOf(const Module& header, std::string_view name)
{
    const auto found = names.find(name);
    const Names all = found != names.end() ? found->second : Names{};
    std::vector<const clang::NamedDecl*> result{all.ordinary, all.tag};
    std::erase_if(result, [&](const clang::NamedDecl* each) { return !isReachable(header, each); });
    return result;
}

std::vector<const clang::NamedDecl*> HeaderReader::declarationsIn(const Module& header)
{
    std::vector<const clang::NamedDecl*> result;
    for (const auto& [name, all] : names)
    {
        for (const clang::NamedDecl* each : std::initializer_list<const clang::NamedDecl*>{all.ordinary, all.tag})
        {
            if (isReachable(header, each))
            {
                result.push_back(each);
            }
        }
    }
    return result;
}

std::vector<Headers::Listed> HeaderReader::list(const Module& header)
{
    using Kind = Headers::Listed::Kind;
    std::vector<Headers::Listed> result;
    if (!isRead)
    {
        return result;
    }
    for (const clang::NamedDecl* each : declarationsIn(header))
    {
        const clang::NamedDecl* const meant = each->getUnderlyingDecl();
        const auto* variable = llvm::dyn_cast<clang::VarDecl>(meant);
        const Kind kind = llvm::isa<clang::FunctionDecl, clang::FunctionTemplateDecl>(meant)            ? Kind::Function
            : llvm::isa<clang::TypeDecl, clang::ClassTemplateDecl, clang::TypeAliasTemplateDecl>(meant) ? Kind::Type
            : llvm::isa<clang::NamespaceDecl, clang::NamespaceAliasDecl>(meant)                         ? Kind::Scope
            : variable != nullptr && !variable->getType().getNonReferenceType().isConstQualified()      ? Kind::Variable
                                                                                                        : Kind::Constant;
        result.emplace_back(each->getNameAsString(), kind);
    }
    const bool isScope = std::ranges::find(roots, &header) == roots.end();
    const clang::Preprocessor& preprocessor = compiler->getPreprocessor();
    for (const auto& [name, state] : preprocessor.macros())
    {
        const clang::MacroInfo* macro = isScope ? nullptr : preprocessor.getMacroInfo(name);
        if (macro != nullptr && Probe::isExpression(*macro) && isReachable(header, macro->getDefinitionLoc()))
        {
            result.emplace_back(name->getName().str(), Kind::Constant);
        }
    }
    std::ranges::stable_sort(result, {}, &Headers::Listed::name);
    const auto rest = std::ranges::unique(result, {}, &Headers::Listed::name);
    result.erase(rest.begin(), rest.end());
    return result;
}

std::unique_ptr<llvm::Module> HeaderReader::makeBridges(llvm::LLVMContext& context, bool isOptimized, const std::string& more,
    bool usesHeaders, const std::function<bool(const std::string&)>& isWanted, std::string& problem)
{
    std::string bridges;
    for (const clang::FunctionDecl* function : bridged)
    {
        if (isWanted(BridgePrefix + function->getName().str()))
        {
            bridges += bridgeTo(*function);
        }
    }
    bridges += macros + more;
    if (bridges.empty())
    {
        return nullptr;
    }
    const bool isAlone = bridges.size() == more.size() && !usesHeaders;
    return compileText(context, isOptimized, isAlone ? bridges : imports + bridges, {}, problem);
}

std::unique_ptr<llvm::Module> HeaderReader::compileText(
    llvm::LLVMContext& context, bool isOptimized, const std::string& text, const Snapshot& snapshot, std::string& problem)
{
    llvm::raw_string_ostream stream(problem);
    clang::DiagnosticOptions diagnosticOptions;
    clang::TextDiagnosticPrinter printer(stream, diagnosticOptions);
    const std::string name = isCpp() ? "bridges.cpp" : "bridges.c";
    const auto system = createFileSystem(options, {{name, text}, {ImportsName, imports + std::string(addition())}});
    std::vector<std::string> command = commandFor(name);
    command.insert(command.end() - 1, {isOptimized ? "-O2" : "-O0", "-Xclang", "-disable-llvm-passes"});
    std::shared_ptr<clang::CompilerInvocation> invocation = createInvocation(command, system, printer);
    if (invocation == nullptr)
    {
        return nullptr;
    }
    startWith(snapshot, *invocation);
    clang::CompilerInstance bridgeCompiler(std::move(invocation));
    bridgeCompiler.setVirtualFileSystem(system);
    bridgeCompiler.setVerboseOutputStream(std::make_unique<llvm::raw_null_ostream>()); // It would get the number of errors.
    bridgeCompiler.createDiagnostics(&printer, false);
    clang::EmitLLVMOnlyAction emit(&context);
    if (!bridgeCompiler.ExecuteAction(emit))
    {
        problem = std::format("a call to {} did not work\n{}", isCpp() ? "C++" : "C", problem);
        return nullptr;
    }
    return emit.takeModule();
}

std::vector<std::string> HeaderReader::commandFor(const std::string& name) const
{
    std::vector<std::string> command = clangCommand(options);
    command.emplace_back("-w");
    if (options.keepsComments)
    {
        command.insert(command.end(), {"-fparse-all-comments", "-fretain-comments-from-system-headers"});
    }
    if (isCpp())
    {
        // Some types that a public function uses have a name that is private.
        command.insert(command.end(), {"-std=" + (options.standards.cpp.empty() ? "c++23" : options.standards.cpp), "-fno-access-control"});
    }
    else if (!options.standards.c.empty())
    {
        command.push_back("-std=" + options.standards.c);
    }
    command.push_back(std::string(VirtualFolder) + "/" + name);
    return command;
}

} // namespace tempra
