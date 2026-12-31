#include "c/CppReader.h"

#include "c/Calls.h"
#include "semantic/Layout.h"

#include <clang/AST/Attr.h>
#include <clang/AST/DeclFriend.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/RecordLayout.h>
#include <clang/Sema/EnterExpressionEvaluationContext.h>
#include <clang/Sema/Lookup.h>
#include <clang/Sema/Overload.h>
#include <clang/Sema/Template.h>
#include <clang/Sema/TemplateDeduction.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <format>

namespace tempra
{

namespace
{

using clang::QualType;

/// Functions with more optional parameters than this have only some of the shorter forms.
constexpr size_t MostForms = 8;

/// What the bridges need. Nothing here may clash with a header.
constexpr std::string_view Prelude = R"(
struct tempraPlace {};
inline void* operator new(__SIZE_TYPE__, void* place, tempraPlace) noexcept { return place; }
struct tempraView { const void* start; __SIZE_TYPE__ length; };
template <typename List, typename Item> List tempraList(const tempraView& view)
{
    const Item* start = static_cast<const Item*>(view.start);
#if defined(_MSC_VER)
    struct Raw { const Item* first; const Item* last; } raw{start, start + view.length};
#else
    struct Raw { const Item* first; __SIZE_TYPE__ length; } raw{start, view.length};
#endif
    return __builtin_bit_cast(List, raw);
}
)";

/// Goes over the elements of a class that has `begin` and `end`.
constexpr std::string_view Walk = R"(
template <typename List>
    requires requires(List& list) { list.begin() == list.end(); &*list.begin(); }
struct tempraWalk
{
    explicit tempraWalk(List& list) : at(list.begin()), end(list.end()) {}
    auto* next()
    {
        if (isMoving) { ++at; }
        isMoving = at != end;
        return isMoving ? &*at : nullptr;
    }
    decltype(static_cast<List*>(nullptr)->begin()) at;
    decltype(static_cast<List*>(nullptr)->end()) end;
    bool isMoving = false;
};
)";

std::string join(const std::vector<std::string>& parts)
{
    std::string result;
    for (const std::string& part : parts)
    {
        result += (result.empty() ? "" : ", ") + part;
    }
    return result;
}

/// The operator of C++ that goes by the first token of one of this language.
clang::OverloadedOperatorKind operatorOf(std::string_view key, bool isUnary)
{
    constexpr std::pair<std::string_view, clang::OverloadedOperatorKind> all[] = {
        {"+", clang::OO_Plus},
        {"-", clang::OO_Minus},
        {"*", clang::OO_Star},
        {"/", clang::OO_Slash},
        {"%", clang::OO_Percent},
        {"&", clang::OO_Amp},
        {"|", clang::OO_Pipe},
        {"^", clang::OO_Caret},
        {"<<", clang::OO_LessLess},
        {">>", clang::OO_GreaterGreater},
        {"==", clang::OO_EqualEqual},
        {"[", clang::OO_Subscript},
        {"~", clang::OO_Tilde},
    };
    const auto found = std::ranges::find(all, key, &std::pair<std::string_view, clang::OverloadedOperatorKind>::first);
    if (found == std::end(all) || isUnary != (key == "~" || (isUnary && key == "-")))
    {
        return clang::OO_None;
    }
    return found->second;
}

std::string_view signOf(clang::OverloadedOperatorKind kind)
{
    return clang::getOperatorSpelling(kind);
}

} // namespace

// ---------------------------------------------------------------- names

clang::SourceLocation CppReader::end()
{
    const clang::SourceManager& manager = ast().getSourceManager();
    return manager.getLocForEndOfFile(manager.getMainFileID());
}

std::string CppReader::spell(QualType type, std::string name)
{
    clang::PrintingPolicy policy(ast().getLangOpts());
    policy.UsePreferredNames = false;
    policy.SuppressUnwrittenScope = true;
    policy.SuppressInlineNamespace = llvm::to_underlying(clang::PrintingPolicy::SuppressInlineNamespaceMode::None);
    QualType(ast().getCanonicalType(type)).getAsStringInternal(name, policy);
    return name;
}

/// Whether other code can use the name of a type.
bool CppReader::hasName(const std::string& spelled)
{
    return spelled.find("(unnamed") == std::string::npos && spelled.find("(lambda") == std::string::npos &&
        spelled.find("(anonymous") == std::string::npos;
}

std::string CppReader::argumentsOf(llvm::ArrayRef<clang::TemplateArgument> arguments, bool isForCpp)
{
    std::vector<std::string> parts;
    for (const clang::TemplateArgument& argument : arguments)
    {
        if (argument.getKind() == clang::TemplateArgument::Pack)
        {
            const std::string inner = argumentsOf(argument.pack_elements(), isForCpp);
            if (!inner.empty())
            {
                parts.push_back(inner);
            }
            continue;
        }
        if (argument.getKind() == clang::TemplateArgument::Type && !isForCpp)
        {
            std::string problem;
            const Type* type = map(argument.getAsType(), problem);
            const std::string start = argument.getAsType().isConstQualified() ? "const " : "";
            parts.push_back(type != nullptr && !type->name.empty() ? start + std::string(type->name) : spell(argument.getAsType()));
            continue;
        }
        if (argument.getKind() == clang::TemplateArgument::Type)
        {
            parts.push_back(spell(argument.getAsType()));
            continue;
        }
        std::string text;
        llvm::raw_string_ostream stream(text);
        argument.print(clang::PrintingPolicy(ast().getLangOpts()), stream, true);
        parts.push_back(text);
    }
    return join(parts);
}

/// The name of a class as this language writes it.
std::string CppReader::nameOf(const clang::CXXRecordDecl& record)
{
    const clang::TypedefNameDecl* alias = record.getTypedefNameForAnonDecl();
    std::string name = record.getIdentifier() != nullptr ? record.getName().str()
        : alias != nullptr                               ? alias->getName().str()
                                                         : "unnamed struct";
    if (const auto* special = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record))
    {
        if (viewOf(ast().getCanonicalTagType(&record)).value_or(View{}).isOwner)
        {
            return "string";
        }
        // Arguments that are the usual ones say nothing.
        const llvm::ArrayRef<clang::TemplateArgument> all = special->getTemplateArgs().asArray();
        const clang::TemplateParameterList& parameters = *special->getSpecializedTemplate()->getTemplateParameters();
        const size_t least = std::min<size_t>(std::max(parameters.getMinRequiredArguments(), 1U), all.size());
        const bool hasPack = parameters.hasParameterPack();
        name += "<" + argumentsOf(hasPack ? all : all.take_front(least), false) + ">";
    }
    for (const clang::DeclContext* around = record.getDeclContext(); around != nullptr; around = around->getParent())
    {
        const auto* outer = llvm::dyn_cast<clang::RecordDecl>(around);
        if (outer != nullptr && outer->getIdentifier() != nullptr)
        {
            name = outer->getName().str() + "." + name;
        }
    }
    return name;
}

void CppReader::index()
{
    HeaderReader::index();
    parser = std::make_unique<clang::Parser>(compiler->getPreprocessor(), sema(), false);
    parser->EnterScope(clang::Scope::DeclScope);
    sema().getCurScope()->setEntity(ast().getTranslationUnitDecl());
}

std::string_view CppReader::addition() const
{
    return Walk;
}

Module* CppReader::scopeModule(clang::DeclContext& context, const std::string& name)
{
    clang::DeclContext* const whole = context.getPrimaryContext();
    Module*& module = scopeModules[{root, whole}];
    if (module == nullptr)
    {
        module = &modules.emplace_back();
        module->name = name;
        module->isHeader = module->isCpp = true;
        module->headerPath = root->headerPath;
        scopes[module] = {root, whole};
    }
    return module;
}

std::optional<CSymbol> CppReader::find(const Module& where, std::string_view name)
{
    if (!isRead)
    {
        return CSymbol{.type = types.error};
    }
    const auto scope = scopes.find(&where);
    root = scope != scopes.end() ? scope->second.header : &where;
    current = const_cast<Module*>(root);
    const clang::Sema::ContextRAII context(sema(), ast().getTranslationUnitDecl());
    return scope != scopes.end() ? lookUp(*scope->second.context, *root, name) : HeaderReader::find(where, name);
}

std::vector<const clang::NamedDecl*> CppReader::declarationsOf(const Module& where, std::string_view name)
{
    const auto scope = scopes.find(&where);
    const Module& header = scope != scopes.end() ? *scope->second.header : where;
    clang::DeclContext& context = scope != scopes.end() ? *scope->second.context : *ast().getTranslationUnitDecl();
    const clang::Sema::ContextRAII change(sema(), ast().getTranslationUnitDecl());
    std::vector<const clang::NamedDecl*> result;
    for (const clang::Sema::LookupNameKind kind : {clang::Sema::LookupOrdinaryName, clang::Sema::LookupTagName})
    {
        clang::LookupResult all(sema(), &ast().Idents.get(llvm::StringRef(name)), end(), kind);
        all.suppressDiagnostics();
        sema().LookupQualifiedName(all, &context);
        for (const clang::NamedDecl* each : all)
        {
            const clang::NamedDecl* const found = each->getUnderlyingDecl();
            const bool isKnown = std::ranges::find(result, found) != result.end();
            if (!isKnown && (context.isRecord() || isReachable(header, found) || isReachable(header, each)))
            {
                result.push_back(found);
            }
        }
    }
    return result;
}

std::vector<const clang::NamedDecl*> CppReader::declarationsIn(const Module& where)
{
    const auto scope = scopes.find(&where);
    const Module& header = scope != scopes.end() ? *scope->second.header : where;
    std::vector<const clang::NamedDecl*> result;
    const std::function<void(const clang::DeclContext&)> add = [&](const clang::DeclContext& context)
    {
        for (const clang::Decl* decl : context.decls())
        {
            const auto* named = llvm::dyn_cast<clang::NamedDecl>(decl);
            const auto* space = llvm::dyn_cast<clang::NamespaceDecl>(decl);
            const auto* list = llvm::dyn_cast<clang::EnumDecl>(decl);
            if (llvm::isa<clang::LinkageSpecDecl>(decl) || (space != nullptr && (space->isInline() || space->isAnonymousNamespace())) ||
                (list != nullptr && !list->isScoped()))
            {
                add(*llvm::cast<clang::DeclContext>(decl)); // Its names count as names around it.
            }
            const auto* method = llvm::dyn_cast<clang::CXXMethodDecl>(decl);
            const bool needsObject = llvm::isa<clang::FieldDecl, clang::IndirectFieldDecl>(decl) ||
                (method != nullptr && !method->isStatic()) || (context.isRecord() && llvm::isa<clang::FunctionTemplateDecl>(decl));
            const bool isHidden = decl->getAccess() == clang::AS_private || decl->getAccess() == clang::AS_protected;
            if (named != nullptr && named->getIdentifier() != nullptr && !named->isImplicit() && !needsObject && !isHidden &&
                !llvm::isa<clang::UsingDecl, clang::UsingDirectiveDecl, clang::CXXDeductionGuideDecl>(decl) &&
                (context.isRecord() || isReachable(header, named->getLocation())))
            {
                result.push_back(named);
            }
        }
    };
    if (scope == scopes.end())
    {
        add(*ast().getTranslationUnitDecl());
    }
    else if (const auto* space = llvm::dyn_cast<clang::NamespaceDecl>(scope->second.context))
    {
        // It can be opened many times.
        std::ranges::for_each(space->redecls(), [&](const clang::NamespaceDecl* part) { add(*part); });
    }
    else
    {
        add(*scope->second.context);
    }
    return result;
}

std::optional<CSymbol> CppReader::findDeclared(const Module& header, std::string_view name)
{
    return lookUp(*ast().getTranslationUnitDecl(), header, name);
}

std::optional<CSymbol> CppReader::lookUp(clang::DeclContext& context, const Module& header, std::string_view name)
{
    std::optional<CSymbol> result;
    const bool isClass = context.isRecord();
    for (const clang::Sema::LookupNameKind kind : {clang::Sema::LookupOrdinaryName, clang::Sema::LookupTagName})
    {
        if (result && result->type != nullptr)
        {
            break;
        }
        clang::LookupResult all(sema(), &ast().Idents.get(llvm::StringRef(name)), end(), kind);
        all.suppressDiagnostics();
        sema().LookupQualifiedName(all, &context);
        for (auto each = all.begin(); each != all.end(); ++each)
        {
            clang::NamedDecl* found = (*each)->getUnderlyingDecl();
            // What a class has is there as soon as the class is.
            if (isClass || isReachable(header, found) || isReachable(header, *each))
            {
                result = result ? std::move(result) : CSymbol{};
                addDeclaration(*result, *found, isClass && each.getAccess() != clang::AS_public);
            }
        }
    }
    if (result)
    {
        keepOnce(result->functions);
        const bool hasMeaning = !result->functions.empty() || result->type != nullptr || result->value != nullptr ||
            result->global != nullptr || result->scope != nullptr || result->generic != nullptr;
        result->problem = hasMeaning ? "" : result->problem;
    }
    return result;
}

void CppReader::addDeclaration(CSymbol& symbol, clang::NamedDecl& found, bool isHidden)
{
    const auto take = [&](CSymbol other)
    {
        symbol.type = other.type != nullptr ? other.type : symbol.type;
        symbol.value = other.value != nullptr ? other.value : symbol.value;
        symbol.isChangeable |= other.isChangeable;
        symbol.global = other.global != nullptr ? other.global : symbol.global;
        symbol.functions.insert(symbol.functions.end(), other.functions.begin(), other.functions.end());
        symbol.problem = other.problem.empty() ? symbol.problem : other.problem;
    };
    if (isHidden)
    {
        symbol.problem = "it is not public";
        return;
    }
    if (auto* space = llvm::dyn_cast<clang::NamespaceDecl>(&found))
    {
        symbol.scope = scopeModule(*space, space->getName().str());
        return;
    }
    if (auto* alias = llvm::dyn_cast<clang::NamespaceAliasDecl>(&found))
    {
        symbol.scope = scopeModule(*alias->getNamespace(), alias->getName().str());
        return;
    }
    if (auto* type = llvm::dyn_cast<clang::TypeDecl>(&found))
    {
        const auto* alias = llvm::dyn_cast<clang::TypedefNameDecl>(type);
        const QualType meaning = alias != nullptr ? ast().getTypedefType(clang::ElaboratedTypeKeyword::None, std::nullopt, alias)
                                                  : QualType(ast().getCanonicalTypeDeclType(type));
        take(typeSymbol(meaning));
        if (clang::TagDecl* tag = meaning->getAsTagDecl(); tag != nullptr && tag->getDefinition() != nullptr)
        {
            symbol.scope = scopeModule(*tag->getDefinition(), found.getName().str());
        }
        return;
    }
    if (llvm::isa<clang::ClassTemplateDecl, clang::TypeAliasTemplateDecl>(found))
    {
        symbol.generic = &found;
        return;
    }
    const auto* function = llvm::dyn_cast<clang::FunctionDecl>(&found);
    const auto* generic = llvm::dyn_cast<clang::FunctionTemplateDecl>(&found);
    if (function == nullptr && generic == nullptr)
    {
        if (llvm::isa<clang::EnumConstantDecl>(found))
        {
            take(symbolOf(found));
        }
        else if (const auto* place = llvm::dyn_cast<clang::VarDecl>(&found))
        {
            take(variable(*place));
        }
        else
        {
            symbol.problem = llvm::isa<clang::FieldDecl, clang::IndirectFieldDecl>(found)
                ? "it is a field, and belongs to an object"
                : "it is neither a type, a function, a variable nor a constant";
        }
        return;
    }
    std::string problem;
    const clang::FunctionDecl* usable = prepared(found, problem);
    if (generic != nullptr && usable == nullptr)
    {
        // It may still be used with arguments for the template.
        symbol.generic = symbol.generic != nullptr ? symbol.generic : &found;
        return;
    }
    if (usable == nullptr)
    {
        symbol.problem = problem;
        return;
    }
    if (usable->isExternC() && usable->isVariadic())
    {
        take(symbolOf(*usable)); // Only C has those, and it needs no help with them.
        return;
    }
    std::vector<Function*>& functions = made[usable->getCanonicalDecl()];
    if (functions.empty())
    {
        const auto* method = llvm::dyn_cast<clang::CXXMethodDecl>(usable);
        Callee callee{.function = usable, .name = view(usable->getName())};
        if (method != nullptr)
        {
            StructInfo& owner = structOf(*method->getParent());
            callee.owner = &owner;
            callee.isStatic = method->isStatic();
            if (!method->isStatic())
            {
                addMethods(owner, callee.name);
                const auto known = owner.methods.find(callee.name);
                functions = known != owner.methods.end() ? known->second : functions;
                take({.functions = functions, .problem = "it is a method, and needs an object"});
                return;
            }
        }
        std::string name = usable->getName().str();
        if (const clang::TemplateArgumentList* arguments = usable->getTemplateSpecializationArgs())
        {
            name += "<" + argumentsOf(arguments->asArray(), true) + ">";
        }
        std::string prefix = "::";
        if (method != nullptr)
        {
            prefix = spell(ast().getCanonicalTagType(method->getParent())) + "::";
        }
        else if (const auto* space = llvm::dyn_cast<clang::NamespaceDecl>(usable->getDeclContext()->getRedeclContext());
                 space != nullptr && !space->isAnonymousNamespace())
        {
            clang::PrintingPolicy policy(ast().getLangOpts());
            policy.SuppressUnwrittenScope = true;
            prefix.clear();
            llvm::raw_string_ostream stream(prefix);
            stream << "::";
            space->printQualifiedName(stream, policy);
            stream << "::";
        }
        callee.write = [name = prefix + name](const std::vector<std::string>& arguments) { return name + "(" + join(arguments) + ")"; };
        addFunctions(callee, functions, problem);
    }
    take({.functions = functions, .problem = problem});
}

CSymbol CppReader::variable(const clang::VarDecl& variable)
{
    const QualType type = variable.getType().getNonReferenceType();
    if (type.isConstQualified() && variable.getAnyInitializer() != nullptr && !variable.isWeak() && !type->isRecordType())
    {
        CSymbol known = constant(*variable.getAnyInitializer(), "its value is not a constant");
        if (known.value != nullptr)
        {
            return known;
        }
    }
    if (const auto known = symbols.find(variable.getCanonicalDecl()); known != symbols.end())
    {
        return known->second;
    }
    std::string problem;
    const Type* target = map(type.getUnqualifiedType(), problem);
    if (target == nullptr || type->isDependentType())
    {
        return {.problem = problem.empty() ? "it is a template" : problem};
    }
    // Only C++ knows where it is, and when it gets its value.
    std::string name;
    llvm::raw_string_ostream stream(name);
    clang::PrintingPolicy policy(ast().getLangOpts());
    policy.SuppressUnwrittenScope = true;
    variable.printQualifiedName(stream, policy);
    if (const auto* owner = llvm::dyn_cast<clang::CXXRecordDecl>(variable.getDeclContext()))
    {
        name = spell(ast().getCanonicalTagType(owner)) + "::" + variable.getName().str();
    }
    else
    {
        name = "::" + name;
    }
    Function& function = newFunction(view(variable.getName()), nullptr, &variable);
    Bridge bridge{.name = function.linkName, .call = name};
    setResult(function, bridge, {Giving::Address, types.pointer(target, !type.isConstQualified(), Ownership::Raw)}, false);
    Expr* call = make(ExprKind::Call, function.result);
    call->a = make(ExprKind::Function, function.type);
    call->a->function = &function;
    Expr* place = make(ExprKind::Dereference, target);
    place->a = call;
    return symbols[variable.getCanonicalDecl()] = {.value = place, .isChangeable = !type.isConstQualified() && !isInLibrary(variable)};
}

bool CppReader::declares(const Module& header, const Function& function)
{
    const auto origin = origins.find(&function);
    return origin != origins.end() && header.isCpp && !scopes.contains(&header) && isReachable(header, origin->second);
}

void CppReader::checkThrows(ModuleSet& set)
{
    if (!isRead)
    {
        return;
    }
    for (Module& module : set.modules)
    {
        for (const auto& [node, target] : module.imports)
        {
            const auto* import = as<HeaderImportDecl>(node);
            if (import == nullptr || !import->isCpp || import->throws || target == nullptr)
            {
                continue;
            }
            for (const Module* other : roots)
            {
                if (other->throws &&
                    isReachable(
                        *other, ast().getSourceManager().getLocForStartOfFile(ast().getSourceManager().translateFile(files[target]))))
                {
                    module.diagnostics.error(module.tree.source.tokens[import->header].range,
                        other == target ? std::format("another import of '{}' says 'throws'", target->name)
                                        : std::format("'{}' uses this header, and its import says 'throws'", other->name),
                        "write 'throws' at the end of this import as well");
                    break;
                }
            }
        }
    }
}

// ---------------------------------------------------------------- types

const Type* CppReader::sizeType(QualType type)
{
    if (const Type* known = HeaderReader::sizeType(type))
    {
        return known;
    }
    // The library also gets to these types on other ways.
    if (type->getAs<clang::TypedefType>() == nullptr || !type->isIntegerType() || type->isEnumeralType())
    {
        return nullptr;
    }
    for (QualType each = type; const auto* alias = each->getAs<clang::TypedefType>(); each = alias->getDecl()->getUnderlyingType())
    {
        if (alias->getDecl()->getName().contains("int64_t"))
        {
            return nullptr;
        }
    }
    const QualType exact = ast().getCanonicalType(type).getUnqualifiedType();
    return exact == ast().getCanonicalType(ast().getSizeType()) ? types.usize : nullptr;
}

const Type* CppReader::map(QualType type, std::string& problem)
{
    if (type->isDependentType() || type->isUndeducedType())
    {
        problem = "it depends on a template";
        return nullptr;
    }
    if (const auto* reference = type->getAs<clang::ReferenceType>())
    {
        // In a function pointer, it is passed like a pointer that is never null.
        return mapPointee(reference->getPointeeType(), problem);
    }
    return HeaderReader::map(type, problem);
}

StructInfo& CppReader::structOf(const clang::RecordDecl& declaration)
{
    StructInfo& info = structBehind(declaration);
    complete(info);
    return info;
}

StructInfo& CppReader::structBehind(const clang::RecordDecl& declaration)
{
    const auto* record = llvm::cast<clang::RecordDecl>(declaration.getCanonicalDecl());
    if (const auto known = records.find(record); known != records.end())
    {
        return *known->second;
    }
    StructInfo& info = program.structs.emplace_back();
    records[record] = &info;
    const auto* definition = llvm::cast<clang::CXXRecordDecl>(record);
    info.isForeign = info.isCpp = true;
    info.isUnion = declaration.isUnion();
    info.module = current;
    info.isPlaced = true;
    info.defaults = info.bases = info.conformance = State::Done;
    info.slotsDone = true;
    classes[&info] = definition;
    info.type = types.structure("", &info);
    info.name = program.texts.emplace_back(nameOf(*definition));
    const_cast<Type*>(info.type)->name = info.name;
    // To make a template of a class that is only mentioned could go on forever.
    if (!llvm::isa<clang::ClassTemplateSpecializationDecl>(definition) || definition->getDefinition() != nullptr)
    {
        complete(info);
    }
    return info;
}

void CppReader::complete(StructInfo& info)
{
    if (info.state != State::New || !classes.contains(&info))
    {
        return;
    }
    info.state = State::Done;
    const clang::Sema::ContextRAII context(sema(), ast().getTranslationUnitDecl());
    const clang::CXXRecordDecl* declaration = classes[&info];
    if (!sema().isCompleteType(end(), ast().getCanonicalTagType(declaration)) || declaration->getDefinition() == nullptr ||
        declaration->getDefinition()->isInvalidDecl() || declaration->getDefinition()->isDependentType())
    {
        info.isOpaque = true;
        info.hidesPointer = true;
        return;
    }
    fillClass(info, *declaration->getDefinition());
}

void CppReader::fillClass(StructInfo& info, const clang::CXXRecordDecl& record)
{
    classes[&info] = &record;
    info.module = root != nullptr ? scopeModule(const_cast<clang::CXXRecordDecl&>(record), record.getName().str()) : info.module;
    sema().ForceDeclarationOfImplicitMembers(const_cast<clang::CXXRecordDecl*>(&record));
    const QualType type = ast().getCanonicalTagType(&record);
    const clang::ASTRecordLayout& layout = ast().getASTRecordLayout(&record);
    info.size = static_cast<uint64_t>(layout.getSize().getQuantity());
    info.alignment = static_cast<uint64_t>(layout.getAlignment().getQuantity());
    // Only what C++ copies byte by byte is a plain value here. All others stay where C++
    // made them, because they may know their own address.
    const bool isPlain = type.isTriviallyCopyableType(ast()) && record.hasTrivialDestructor() && !record.isDynamicClass() &&
        (record.hasSimpleCopyConstructor() || record.hasSimpleMoveConstructor());
    info.isClass = !isPlain;
    info.isUnfinished = record.isAbstract();
    info.needsConstructor = !record.isAggregate();
    const clang::CXXDestructorDecl* destructor = record.getDestructor();
    info.endsVirtually = destructor != nullptr && destructor->isVirtual();
    if (info.isClass && !record.hasTrivialDestructor())
    {
        Function& end = newFunction("~this", &info, &record);
        end.kind = FunctionKind::Destructor;
        end.self = thisOf(program, info, PassMode::Change);
        Bridge bridge{.name = end.linkName, .parameters = selfOf(info, false), .call = "self->~tempraClass()"};
        bridge.setup = "typedef " + spell(type, "tempraClass") + "; ";
        setResult(end, bridge, {Giving::Nothing, types.voidType}, false);
        info.destructor = &end;
    }
    std::set<const clang::Type*> seen;
    info.hidesRawPointer = mayShare(type, seen);
    std::vector<Field> fields;
    addPublicFields(info, record, 0, fields);
    info.fields = program.arena.copy(fields);
}

void CppReader::addPublicFields(StructInfo& info, const clang::CXXRecordDecl& record, uint64_t start, std::vector<Field>& fields)
{
    const clang::ASTRecordLayout& layout = ast().getASTRecordLayout(&record);
    for (const clang::CXXBaseSpecifier& base : record.bases())
    {
        const auto* other = base.getType()->getAsCXXRecordDecl()->getDefinition();
        if (base.isVirtual() || base.getAccessSpecifier() != clang::AS_public)
        {
            info.hidesPointer |= base.isVirtual() || mayHoldPointer(base.getType());
            continue;
        }
        const uint64_t offset = start + static_cast<uint64_t>(layout.getBaseClassOffset(other).getQuantity());
        StructInfo& known = structOf(*other);
        if (offset == 0)
        {
            info.basesInCpp.push_back(&known);
        }
        addPublicFields(info, *other, offset, fields);
    }
    const auto members = std::ranges::distance(record.fields());
    for (const clang::FieldDecl* member : record.fields())
    {
        const std::string_view name = member->getIdentifier() != nullptr ? view(member->getName()) : "";
        const uint64_t bit = layout.getFieldOffset(member->getFieldIndex());
        if (member->isUnnamedBitField())
        {
            continue;
        }
        if (member->isAnonymousStructOrUnion() && member->getAccess() == clang::AS_public)
        {
            const auto* inner = member->getType()->getAsCXXRecordDecl();
            const size_t before = fields.size();
            addPublicFields(info, *inner, start + bit / 8, fields);
            for (size_t i = before; i < fields.size(); ++i)
            {
                fields[i].isShared |= inner->isUnion();
            }
            continue;
        }
        std::string problem;
        const bool isPublic = member->getAccess() == clang::AS_public;
        const bool isReference = member->getType()->isReferenceType();
        const Type* type = isPublic && !isReference ? map(member->getType(), problem) : nullptr;
        if (type == nullptr)
        {
            info.hidden[name] = !isPublic ? "it is not public" : isReference ? "it is a reference of C++" : problem;
            info.hidesPointer |= mayHoldPointer(member->getType());
            continue;
        }
        info.hidesPointer |= type->is(TypeKind::Struct) && type->structure->hidesPointer;
        Field field{.name = name, .type = type, .access = Access::Public};
        field.offset = start + bit / 8;
        field.isShared = record.isUnion() && members > 1;
        if (member->isBitField())
        {
            field.bitCount = member->getBitWidthValue();
            field.firstBit = static_cast<unsigned>(bit % 8);
        }
        fields.push_back(field);
    }
}

bool CppReader::mayHoldPointer(QualType type, int depth)
{
    type = ast().getBaseElementType(ast().getCanonicalType(type));
    if (type->isArithmeticType() || type->isEnumeralType())
    {
        return false;
    }
    const auto* record = type->getAsCXXRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr || depth > 8)
    {
        return true;
    }
    record = record->getDefinition();
    return record->isDynamicClass() ||
        std::ranges::any_of(record->bases(), [&](const auto& base) { return mayHoldPointer(base.getType(), depth + 1); }) ||
        std::ranges::any_of(record->fields(), [&](const auto* field) { return mayHoldPointer(field->getType(), depth + 1); });
}

bool CppReader::mayShare(QualType type, std::set<const clang::Type*>& seen)
{
    type = ast().getCanonicalType(ast().getBaseElementType(ast().getCanonicalType(type)));
    if (type->isPointerType() || type->isReferenceType())
    {
        return !type->getPointeeType()->isFunctionType();
    }
    const auto* record = type->getAsCXXRecordDecl();
    if (record == nullptr || !seen.insert(type.getTypePtr()).second)
    {
        return false;
    }
    if (record->getDefinition() == nullptr)
    {
        return true;
    }
    record = record->getDefinition();
    if (isInLibrary(*record))
    {
        // Its lists and texts own their memory, so only their arguments matter.
        const auto* special = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        const llvm::StringRef name = record->getIdentifier() != nullptr ? record->getName() : "";
        const auto isShared = [&](const clang::TemplateArgument& each)
        {
            return each.getKind() == clang::TemplateArgument::Type ? mayShare(each.getAsType(), seen)
                                                                   : each.getKind() == clang::TemplateArgument::Pack &&
                    std::ranges::any_of(each.pack_elements(), [&](const clang::TemplateArgument& one)
                        { return one.getKind() == clang::TemplateArgument::Type && mayShare(one.getAsType(), seen); });
        };
        return name == "function" || name == "move_only_function" || name == "reference_wrapper" || name == "span" ||
            name == "basic_string_view" || (special != nullptr && std::ranges::any_of(special->getTemplateArgs().asArray(), isShared));
    }
    return (record->isPolymorphic() && !record->isEffectivelyFinal()) ||
        std::ranges::any_of(record->bases(), [&](const auto& base) { return mayShare(base.getType(), seen); }) ||
        std::ranges::any_of(record->fields(), [&](const auto* field) { return mayShare(field->getType(), seen); });
}

bool CppReader::isInLibrary(const clang::Decl& declaration)
{
    for (const clang::DeclContext* around = declaration.getDeclContext(); around != nullptr; around = around->getParent())
    {
        if (around->isStdNamespace())
        {
            return true;
        }
    }
    return false;
}

/// Whether an object can be made from another one that stays as it is.
bool CppReader::isCopied(const clang::CXXRecordDecl& record)
{
    return record.getDefinition() != nullptr &&
        std::ranges::any_of(record.getDefinition()->ctors(), [](const clang::CXXConstructorDecl* each)
            { return each->isCopyConstructor() && !each->isDeleted() && each->getAccess() == clang::AS_public; });
}

/// Whether objects of a class consist of ones of the other class, among others.
bool CppReader::holds(const clang::CXXRecordDecl& whole, const clang::CXXRecordDecl& part, int depth)
{
    if (whole.getCanonicalDecl() == part.getCanonicalDecl())
    {
        return true;
    }
    if (!whole.hasDefinition() || depth > 8)
    {
        return false;
    }
    const auto isIn = [&](QualType type)
    {
        const auto* record = ast().getBaseElementType(type)->getAsCXXRecordDecl();
        return record != nullptr && holds(*record, part, depth + 1);
    };
    if (const auto* special = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&whole); special && special->isInStdNamespace())
    {
        return std::ranges::any_of(special->getTemplateArgs().asArray(),
            [&](const auto& each) { return each.getKind() == clang::TemplateArgument::Type && isIn(each.getAsType()); });
    }
    const clang::CXXRecordDecl& known = *whole.getDefinition();
    return std::ranges::any_of(known.bases(), [&](const auto& base) { return isIn(base.getType()); }) ||
        std::ranges::any_of(known.fields(), [&](const auto* field) { return isIn(field->getType()); });
}

bool CppReader::canKeep(QualType keeper, QualType referred, std::set<const clang::Type*>& seen)
{
    keeper = ast().getCanonicalType(ast().getBaseElementType(ast().getCanonicalType(keeper)));
    if (keeper->isPointerType() || keeper->isReferenceType())
    {
        const QualType target = keeper->getPointeeType();
        const auto isSame = [&](QualType type) { return ast().hasSameUnqualifiedType(target, type); };
        // Without a cast, what may only be read is not kept by something that can change it.
        if (target.isConstQualified() || !referred.isConstQualified())
        {
            const auto* record = referred->getAsCXXRecordDecl();
            const auto* base = target->getAsCXXRecordDecl();
            const auto* list = llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(record);
            const bool hasItems = list != nullptr && list->isInStdNamespace() && list->getTemplateArgs().size() != 0 &&
                list->getTemplateArgs()[0].getKind() == clang::TemplateArgument::Type;
            if (isSame(referred) || (hasItems && target.isConstQualified() && isSame(list->getTemplateArgs()[0].getAsType())) ||
                (record != nullptr && base != nullptr && holds(*record, *base)))
            {
                return true;
            }
        }
        return canKeep(target, referred, seen);
    }
    const auto* record = keeper->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || !seen.insert(keeper.getTypePtr()).second)
    {
        return false;
    }
    record = record->getDefinition();
    if (const auto* special = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record); special && special->isInStdNamespace())
    {
        // Its arguments say what it has. Lists have pointers to memory of their own.
        const llvm::StringRef name = special->getIdentifier() != nullptr ? special->getName() : "";
        const bool isPointer = name == "span" || name == "basic_string_view" || name == "reference_wrapper";
        const auto argument = [&](const clang::TemplateArgument& each)
        {
            if (each.getKind() != clang::TemplateArgument::Type)
            {
                return false;
            }
            const QualType type = name == "basic_string_view" ? each.getAsType().withConst() : each.getAsType();
            return canKeep(isPointer ? ast().getPointerType(type) : type, referred, seen);
        };
        for (const clang::TemplateArgument& each : special->getTemplateArgs().asArray())
        {
            if (argument(each) || (each.getKind() == clang::TemplateArgument::Pack && std::ranges::any_of(each.pack_elements(), argument)))
            {
                return true;
            }
        }
        // A lock points to what it locks.
        return name.ends_with("lock") || name.ends_with("lock_guard")
            ? std::ranges::any_of(record->fields(), [&](const auto* field) { return canKeep(field->getType(), referred, seen); })
            : false;
    }
    return std::ranges::any_of(record->bases(), [&](const auto& base) { return canKeep(base.getType(), referred, seen); }) ||
        std::ranges::any_of(record->fields(), [&](const auto* field) { return canKeep(field->getType(), referred, seen); });
}

bool CppReader::mayKeep(const Callee& callee, size_t count, bool isReading, Giving giving)
{
    const clang::FunctionDecl& decl = *callee.function;
    const auto* constructor = llvm::dyn_cast<clang::CXXConstructorDecl>(&decl);
    const auto* method = llvm::dyn_cast<clang::CXXMethodDecl>(&decl);
    if ((constructor != nullptr && constructor->isCopyOrMoveConstructor()) ||
        (method != nullptr && (method->isCopyAssignmentOperator() || method->isMoveAssignmentOperator())))
    {
        return false; // They only take over what is kept already.
    }
    // With the number of the parameter. What an object does with its own address is its own business.
    constexpr size_t OfSelf = SIZE_MAX;
    constexpr size_t OfResult = SIZE_MAX - 1;
    std::vector<std::pair<QualType, size_t>> referred;
    std::vector<std::pair<QualType, size_t>> keepers;
    const bool hasSelf = callee.owner != nullptr && !callee.isStatic;
    const QualType self = hasSelf ? ast().getCanonicalTagType(classes.at(callee.owner)) : QualType();
    if (hasSelf && !callee.isConstructor)
    {
        referred.emplace_back(isReading ? self.withConst() : self, OfSelf);
    }
    if (hasSelf && (callee.isConstructor || !isReading))
    {
        keepers.emplace_back(self, OfSelf);
    }
    if (giving == Giving::Object || giving == Giving::Value)
    {
        const QualType result = ast().getCanonicalType(decl.getReturnType());
        keepers.emplace_back(result.getNonReferenceType(), OfResult);
    }
    for (size_t i = callee.skipped; i < count; ++i)
    {
        const clang::ParmVarDecl& parameter = *decl.getParamDecl(static_cast<unsigned>(i));
        const QualType type = ast().getCanonicalType(parameter.getType());
        if (!type->isLValueReferenceType())
        {
            continue;
        }
        if (parameter.hasAttr<clang::LifetimeCaptureByAttr>() || (parameter.hasAttr<clang::LifetimeBoundAttr>() && callee.isConstructor))
        {
            return true;
        }
        referred.emplace_back(type->getPointeeType(), i);
        if (!type->getPointeeType().isConstQualified())
        {
            keepers.emplace_back(type->getPointeeType(), i);
        }
    }
    // The library of C++ is known to keep nothing but copies, except what is made from a reference.
    const bool isLibrary = isInLibrary(decl);
    if (isLibrary && !callee.isConstructor)
    {
        return false;
    }
    for (const auto& [each, from] : referred)
    {
        for (const auto& [keeper, to] : keepers)
        {
            const bool isItself = from == to || (isLibrary && ast().hasSameUnqualifiedType(each, keeper));
            std::set<const clang::Type*> seen;
            if (!isItself && canKeep(keeper, each, seen))
            {
                return true;
            }
        }
    }
    return false;
}

/// The types of the C++ library that stand for texts and slices.
std::optional<CppReader::View> CppReader::viewOf(QualType type)
{
    const auto* record = llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(type->getAsCXXRecordDecl());
    if (record == nullptr || !record->isInStdNamespace() || record->getIdentifier() == nullptr)
    {
        return std::nullopt;
    }
    const llvm::StringRef name = record->getName();
    const llvm::ArrayRef<clang::TemplateArgument> arguments = record->getTemplateArgs().asArray();
    if (arguments.empty() || arguments[0].getKind() != clang::TemplateArgument::Type)
    {
        return std::nullopt;
    }
    const QualType element = arguments[0].getAsType();
    if (name == "basic_string" || name == "basic_string_view")
    {
        const bool isOwner = name == "basic_string";
        const auto* allocator = isOwner && arguments.size() == 3 ? arguments[2].getAsType()->getAsCXXRecordDecl() : nullptr;
        const bool isUsual = !isOwner || (allocator != nullptr && allocator->isInStdNamespace() && allocator->getName() == "allocator");
        return isUsual && ast().hasSameType(element, ast().CharTy)
            ? std::optional(View{.type = types.text, .isText = true, .isOwner = isOwner})
            : std::nullopt;
    }
    const bool isList = name == "initializer_list";
    const bool isSpan = name == "span" && arguments.size() == 2 && arguments[1].getKind() == clang::TemplateArgument::Integral &&
        arguments[1].getAsIntegral().isAllOnes();
    if (!isList && !isSpan)
    {
        return std::nullopt;
    }
    std::string ignored;
    const Type* item = map(element.getUnqualifiedType(), ignored);
    if (item == nullptr || item->is(TypeKind::Void) || (item->is(TypeKind::Struct) && item->structure->isClass))
    {
        return std::nullopt;
    }
    return View{.type = types.slice(item, isSpan && !element.isConstQualified()), .isList = isList};
}

const Headers::Items* CppReader::itemsOf(const StructInfo& info)
{
    const auto known = items.find(&info);
    if (known != items.end())
    {
        return known->second ? &*known->second : nullptr;
    }
    std::optional<Headers::Items>& result = items[&info];
    if (!isRead || !classes.contains(&info) || info.isOpaque)
    {
        return nullptr;
    }
    const clang::Sema::ContextRAII context(sema(), ast().getTranslationUnitDecl());
    QualType element;
    bool hasLength = false;
    bool isMutable = false;
    const auto search = [&](llvm::StringRef name, const auto& take)
    {
        clang::LookupResult all(sema(), &ast().Idents.get(name), end(), clang::Sema::LookupOrdinaryName);
        all.suppressDiagnostics();
        sema().LookupQualifiedName(all, const_cast<clang::CXXRecordDecl*>(classes[&info]));
        for (auto each = all.begin(); each != all.end(); ++each)
        {
            const auto* method = llvm::dyn_cast<clang::CXXMethodDecl>((*each)->getUnderlyingDecl());
            if (method != nullptr && each.getAccess() == clang::AS_public && !method->isStatic() && method->getNumParams() == 0 &&
                !method->getReturnType()->isUndeducedType())
            {
                take(*method);
            }
        }
    };
    search("data",
        [&](const clang::CXXMethodDecl& method)
        {
            const QualType target = method.getReturnType()->getPointeeType();
            if (method.getReturnType()->isPointerType() && (method.isConst() || element.isNull()))
            {
                element = method.isConst() ? target : element;
            }
            isMutable |= method.getReturnType()->isPointerType() && !target.isConstQualified();
        });
    search("size", [&](const clang::CXXMethodDecl& method) { hasLength |= method.isConst() && method.getReturnType()->isIntegerType(); });
    std::string ignored;
    if (element.isNull() || !hasLength || element->isVoidType() || element->isFunctionType())
    {
        return nullptr;
    }
    const Type* item = map(element.getUnqualifiedType(), ignored);
    if (item == nullptr)
    {
        return nullptr;
    }
    result = Headers::Items{item, isMutable};
    return &*result;
}

// ---------------------------------------------------------------- functions

const clang::FunctionDecl* CppReader::prepared(const clang::NamedDecl& declaration, std::string& problem)
{
    const auto fail = [&](std::string_view reason)
    {
        problem = reason;
        return nullptr;
    };
    const auto* function = llvm::dyn_cast<clang::FunctionDecl>(&declaration);
    if (const auto* generic = llvm::dyn_cast<clang::FunctionTemplateDecl>(&declaration))
    {
        // Some templates can do without arguments, because all parameters have a default.
        clang::FunctionDecl* found = nullptr;
        const bool hasDefaults = std::ranges::all_of(*generic->getTemplateParameters(),
            [](const clang::NamedDecl* parameter)
            {
                const auto* type = llvm::dyn_cast<clang::TemplateTypeParmDecl>(parameter);
                const auto* value = llvm::dyn_cast<clang::NonTypeTemplateParmDecl>(parameter);
                return (type != nullptr && type->hasDefaultArgument()) || (value != nullptr && value->hasDefaultArgument());
            });
        clang::sema::TemplateDeductionInfo info(end());
        const clang::Sema::SFINAETrap trap(sema(), info);
        if (!hasDefaults ||
            sema().DeduceTemplateArguments(const_cast<clang::FunctionTemplateDecl*>(generic), nullptr, QualType(), found, info, false) !=
                clang::TemplateDeductionResult::Success)
        {
            return fail("it is a template, and its arguments cannot be found out from the call");
        }
        function = found;
    }
    auto* const known = const_cast<clang::FunctionDecl*>(function);
    if (known == nullptr || known->isInvalidDecl())
    {
        return fail("the header has an error in its declaration");
    }
    std::string reason;
    if (known->isDeleted() || known->getAvailability(&reason) == clang::AR_Unavailable)
    {
        return fail(reason.empty() ? "it is deleted" : std::string_view(reason));
    }
    if (known->getType()->castAs<clang::FunctionType>()->getCallConv() != clang::CC_C && !llvm::isa<clang::CXXMethodDecl>(known) &&
        !known->isExternC())
    {
        return fail("its calling convention is not supported yet");
    }
    const llvm::StringRef name = known->getIdentifier() != nullptr ? known->getName() : "";
    if (known->hasAttr<clang::ReturnsTwiceAttr>() || name == "setjmp" || name == "_setjmp" || name == "sigsetjmp" || name == "alloca")
    {
        return fail("it works only in C and C++");
    }
    if (known->getTrailingRequiresClause())
    {
        clang::ConstraintSatisfaction satisfaction;
        const clang::Sema::SFINAETrap trap(sema());
        if (sema().CheckFunctionConstraints(known, satisfaction, end()) || !satisfaction.IsSatisfied)
        {
            return fail("the type does not meet the requirements that it has in C++");
        }
    }
    if (known->getReturnType()->isUndeducedType())
    {
        const clang::Sema::SFINAETrap trap(sema());
        if (sema().DeduceReturnType(known, end(), false) || known->getReturnType()->isUndeducedType())
        {
            return fail("its result type is known only inside of it");
        }
    }
    if (known->isVariadic() && !known->isExternC())
    {
        return fail("it takes '...', which only C and C++ can use");
    }
    const auto* method = llvm::dyn_cast<clang::CXXMethodDecl>(known);
    if (method != nullptr &&
        (method->isVolatile() || method->getRefQualifier() == clang::RQ_RValue || method->isExplicitObjectMemberFunction()))
    {
        return fail("it is only for temporary objects");
    }
    return known;
}

bool CppReader::isThrowing(const clang::Decl& origin)
{
    return std::ranges::any_of(roots, [&](const Module* header) { return header->throws && isReachable(*header, &origin); });
}

bool CppReader::throws(const clang::FunctionDecl& function)
{
    const auto* type = function.getType()->castAs<clang::FunctionProtoType>();
    if (clang::isUnresolvedExceptionSpec(type->getExceptionSpecType()))
    {
        const clang::Sema::SFINAETrap trap(sema());
        type = sema().ResolveExceptionSpec(end(), type);
    }
    return type == nullptr || !type->isNothrow();
}

Local* CppReader::thisOf(Program& program, const StructInfo& info, PassMode mode)
{
    Local* self = program.arena.create<Local>();
    self->name = "this";
    self->type = info.type;
    self->mode = mode;
    self->isMutable = mode != PassMode::Read;
    self->isParameter = self->isThis = true;
    return self;
}

std::string CppReader::selfOf(const StructInfo& info, bool isConst)
{
    const QualType type = ast().getCanonicalTagType(classes.at(&info));
    return spell(ast().getPointerType(isConst ? type.withConst() : type), "self");
}

Function& CppReader::newFunction(std::string_view name, StructInfo* owner, const clang::Decl* origin)
{
    Function& function = program.functions.emplace_back();
    function.name = program.texts.emplace_back(name);
    auto* around = origin != nullptr
        ? llvm::dyn_cast<clang::NamespaceDecl>(const_cast<clang::DeclContext*>(origin->getDeclContext())->getRedeclContext())
        : nullptr;
    function.module = owner != nullptr ? owner->module : around != nullptr ? scopeModule(*around, around->getName().str()) : current;
    function.owner = owner;
    function.access = Access::Public;
    function.signature = function.check = State::Done;
    function.isExtern = function.isBridge = true;
    function.isResultOptional = true;
    std::string readable;
    std::ranges::copy_if(name, std::back_inserter(readable), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
    function.linkName = std::format("{}cpp{}_{}", BridgePrefix, bridges.size(), readable);
    origins[&function] = origin;
    return function;
}

void CppReader::setResult(Function& function, Bridge& bridge, Result result, bool canThrow)
{
    const bool isObject = result.how == Giving::Object;
    const Type* success = isObject ? types.voidType : result.type;
    function.success = success;
    if (canThrow)
    {
        function.isFallible = true;
        errorType = coreType("CppError");
        function.result = types.result(success, errorType);
        bridge.fallible = function.result;
    }
    else
    {
        function.result = success;
    }
    function.made = isObject ? result.type : nullptr;
    std::vector<const Type*> parameters;
    std::vector<PassMode> modes;
    for (const Local* parameter : function.parameters)
    {
        parameters.push_back(parameter->type);
        modes.push_back(parameter->mode);
    }
    function.type = types.function(function.result, parameters, modes);
    function.defaults.resize(parameters.size());
    bridge.result = std::move(result);
    bridges.push_back(std::move(bridge));
}

std::optional<CppReader::Passed> CppReader::pass(QualType type, const std::string& name, bool takesText, std::string& problem)
{
    type = ast().getCanonicalType(type);
    const QualType target = type.getNonReferenceType();
    const QualType plain = target.getUnqualifiedType();
    const bool isMoved = type->isRValueReferenceType();
    const bool isChanged = type->isLValueReferenceType() && !target.isConstQualified();
    const auto fail = [&](std::string_view reason)
    {
        problem = reason;
        return std::nullopt;
    };
    const auto pointer = [&](bool isConst) { return spell(ast().getPointerType(isConst ? plain.withConst() : plain), name); };
    const auto moved = [&](const std::string& value) { return std::format("static_cast<{}&&>({})", spell(plain), value); };
    if (target.isVolatileQualified() || (type->isReferenceType() && (target->isArrayType() || target->isFunctionType())))
    {
        return fail("Tempra has no way to pass this");
    }
    if (!hasName(spell(plain)))
    {
        return fail("its type has no name");
    }
    if (const auto* record = plain->getAsCXXRecordDecl())
    {
        const std::optional<View> view = isChanged ? std::nullopt : viewOf(plain);
        if (view && (!view->isOwner || takesText))
        {
            const std::string item =
                spell(ast()
                          .getCanonicalType(llvm::cast<clang::ClassTemplateSpecializationDecl>(record)->getTemplateArgs()[0].getAsType())
                          .getUnqualifiedType());
            Passed passed{.type = view->type, .parameter = "const tempraView* " + name, .isUnsafe = !view->isOwner && !view->isList};
            passed.argument = view->isList
                ? std::format("tempraList<{}, {}>(*{})", spell(plain), item, name)
                : std::format("{0}(static_cast<{1}*>(const_cast<void*>({2}->start)), {2}->length)", spell(plain), item, name);
            return passed;
        }
        StructInfo& info = structOf(*record);
        if (info.isOpaque && !type->isReferenceType())
        {
            return fail(std::format("the header does not say what is in '{}'", info.name));
        }
        if (info.isClass || info.isOpaque)
        {
            const bool isTaken = isMoved || (!type->isReferenceType() && !isCopied(*record));
            return Passed{.type = types.pointer(info.type, isChanged || isTaken),
                .parameter = pointer(!isChanged && !isTaken),
                .argument = isTaken ? moved("*" + name) : "*" + name};
        }
    }
    const Type* mapped = map(plain, problem);
    if (mapped == nullptr || mapped->is(TypeKind::Void))
    {
        return std::nullopt;
    }
    if (isChanged)
    {
        return Passed{.type = mapped,
            .mode = PassMode::Change,
            .parameter = pointer(false),
            .argument = "*" + name,
            .isUnsafe = holdsPointer(mapped)};
    }
    const bool isInMemory = hasRulesInC(mapped);
    const std::string value = isInMemory ? "*" + name : name;
    return Passed{.type = mapped,
        .parameter = isInMemory ? pointer(!isMoved) : spell(plain, name),
        .argument = isMoved ? moved(value) : value,
        .isUnsafe = holdsPointer(mapped)};
}

std::optional<CppReader::Result> CppReader::give(QualType type, const StructInfo* owner, std::string& problem)
{
    type = ast().getCanonicalType(type);
    const QualType target = type.getNonReferenceType();
    const QualType plain = target.getUnqualifiedType();
    const auto fail = [&](std::string_view reason)
    {
        problem = reason;
        return std::nullopt;
    };
    if (type->isVoidType())
    {
        return Result{Giving::Nothing, types.voidType};
    }
    if (type->isReferenceType() && (target->isArrayType() || target->isFunctionType()))
    {
        return fail("Tempra has no such value");
    }
    const std::string spelled = spell(plain);
    if (!hasName(spelled))
    {
        return fail("its type has no name");
    }
    const bool isPlace = type->isLValueReferenceType();
    if (const auto* record = plain->getAsCXXRecordDecl())
    {
        if (const std::optional<View> view = viewOf(plain);
            view && !view->isOwner && !view->isList && (!isPlace || target.isConstQualified()))
        {
            return Result{Giving::View, view->type, spelled, true};
        }
        StructInfo& info = structOf(*record);
        if (isPlace && (info.isClass || info.isOpaque))
        {
            // An object that gives itself is as good as before.
            const auto* giver = owner != nullptr ? classes.at(owner)->getDefinition() : nullptr;
            const bool isItself = giver != nullptr && !info.isOpaque && (&info == owner || giver->isDerivedFrom(classes.at(&info)));
            return Result{Giving::Address, types.pointer(info.type, !target.isConstQualified()), spelled, !isItself};
        }
        if (info.isOpaque)
        {
            return fail(std::format("the header does not say what is in '{}'", info.name));
        }
        if (info.isClass)
        {
            return Result{Giving::Object, info.type, spelled, info.destructor == nullptr && info.hidesPointer};
        }
    }
    const Type* mapped = map(plain, problem);
    if (mapped == nullptr)
    {
        return std::nullopt;
    }
    if (isPlace && !target.isConstQualified())
    {
        return Result{Giving::Address, types.pointer(mapped, true), spelled, true};
    }
    return Result{Giving::Value, mapped, spelled, holdsPointer(mapped)};
}

Function* CppReader::makeFunction(const Callee& callee, size_t count, std::string& problem)
{
    const clang::FunctionDecl& decl = *callee.function;
    const auto* method = llvm::dyn_cast<clang::CXXMethodDecl>(&decl);
    std::optional<Result> result = callee.isConstructor ? Result{Giving::Nothing, types.voidType}
        : decl.isNoReturn()                             ? Result{Giving::Nothing, types.never}
                                                        : give(decl.getReturnType(), callee.owner, problem);
    if (!result)
    {
        problem = "its result cannot be used: " + problem;
        return nullptr;
    }
    // What such a function gives may lie in what it got, so nothing may be made only for the call.
    const bool takesText = callee.owner != nullptr || result->how == Giving::Nothing || result->how == Giving::Object ||
        (result->how == Giving::Value && !result->isUnsafe);
    const bool hasSelf = callee.owner != nullptr && !callee.isStatic;
    bool isUnsafe = result->isUnsafe;
    std::vector<std::string> parameters;
    std::vector<std::string> arguments;
    std::vector<Local*> locals;
    std::vector<ResultSource> sources;
    for (size_t i = callee.skipped; i < count; ++i)
    {
        const clang::ParmVarDecl& parameter = *decl.getParamDecl(static_cast<unsigned>(i));
        const std::optional<Passed> passed = pass(parameter.getType(), std::format("a{}", i), takesText, problem);
        if (!passed)
        {
            problem = std::format("its parameter {} cannot be used: {}", i + 1 - callee.skipped, problem);
            return nullptr;
        }
        const auto number = static_cast<int>(locals.size());
        if (passed->mode == PassMode::Change)
        {
            sources.push_back({number, true});
        }
        else if (passed->type->isReference() && passed->type->ownership == Ownership::Borrowed)
        {
            sources.push_back({number, false});
        }
        Local* local = program.arena.create<Local>();
        local->name = view(parameter.getName());
        local->type = passed->type;
        local->mode = passed->mode;
        local->isParameter = true;
        locals.push_back(local);
        parameters.push_back(passed->parameter);
        arguments.push_back(passed->argument);
        isUnsafe |= passed->isUnsafe;
    }
    const bool isReading = callee.skipped != 0
        ? decl.getParamDecl(0)->getType().getNonReferenceType().isConstQualified() || !decl.getParamDecl(0)->getType()->isReferenceType()
        : method != nullptr && method->isConst();
    const auto canChange = [](const Result& given) { return given.how == Giving::Address && given.type->isMutable; };
    isUnsafe |= mayKeep(callee, count, isReading, result->how) || (isReading && canChange(*result));
    Function& function = newFunction(callee.name, callee.owner, &decl);
    function.parameters = std::move(locals);
    function.isStatic = callee.isStatic;
    function.isUnsafe = isUnsafe;
    function.kind = callee.isConstructor ? FunctionKind::Constructor : FunctionKind::Plain;
    function.isResultOptional = !decl.hasAttr<clang::WarnUnusedResultAttr>();
    if (hasSelf)
    {
        function.self = thisOf(program, *callee.owner, isReading ? PassMode::Read : PassMode::Change);
        parameters.insert(parameters.begin(), selfOf(*callee.owner, isReading));
    }
    if (result->how == Giving::Address || result->how == Giving::View)
    {
        if (hasSelf)
        {
            // An object that gives one of its own class may give the one that it got.
            std::erase_if(sources,
                [&](const ResultSource& source)
                {
                    const auto* type = decl.getParamDecl(static_cast<unsigned>(source.parameter + callee.skipped))
                                           ->getType()
                                           .getNonReferenceType()
                                           ->getAsCXXRecordDecl();
                    const auto* given = decl.getReturnType().getNonReferenceType()->getAsCXXRecordDecl();
                    return type == nullptr || given == nullptr || !type->hasDefinition() || !given->hasDefinition() ||
                        (type->getCanonicalDecl() != given->getCanonicalDecl() && !type->isDerivedFrom(given));
                });
            sources.push_back({-1, true});
        }
        function.sources = std::move(sources);
        if (function.sources.empty())
        {
            // Nobody knows how long it is there.
            result->type = types.withOwnership(result->type, Ownership::Raw);
            function.isUnsafe = true;
        }
    }
    Bridge bridge{.name = function.linkName, .parameters = join(parameters), .call = callee.write(arguments)};
    // An operator is part of a larger expression, where nobody expects an error.
    const bool canFail = isThrowing(decl) && callee.name.find_first_of("+-*/%&|^<>=[~") == std::string_view::npos && throws(decl);
    setResult(function, bridge, std::move(*result), canFail);
    return &function;
}

void CppReader::addFunctions(const Callee& callee, std::vector<Function*>& functions, std::string& problem)
{
    const size_t most = callee.function->getNumParams();
    const size_t least = std::max<size_t>(callee.function->getMinRequiredArguments(), callee.skipped);
    for (size_t count = least; count <= most; ++count)
    {
        if (count < most && count >= least + MostForms)
        {
            continue;
        }
        if (Function* function = makeFunction(callee, count, problem))
        {
            functions.push_back(function);
        }
    }
}

/// Of functions that take the same, the first one stays. A method that only reads goes
/// before one that changes its object, which is used when something is changed through it.
void CppReader::keepOnce(std::vector<Function*>& functions)
{
    std::vector<Function*> kept;
    for (Function* function : functions)
    {
        const auto same = std::ranges::find_if(kept,
            [&](const Function* other)
            {
                return std::ranges::equal(function->type->parameters, other->type->parameters) &&
                    std::ranges::equal(function->type->modes, other->type->modes);
            });
        if (same == kept.end())
        {
            kept.push_back(function);
            continue;
        }
        const Function* known = *same;
        if (known == function || known->self == nullptr || function->self == nullptr || known->self->mode == function->self->mode)
        {
            continue;
        }
        Function* reading = function->self->mode == PassMode::Read ? function : *same;
        reading->changer = reading == function ? *same : function;
        *same = reading;
    }
    functions = std::move(kept);
}

// ---------------------------------------------------------------- members

void CppReader::addMethods(StructInfo& info, std::string_view name)
{
    if (!isRead || info.isOpaque || !searched.emplace(&info, name).second)
    {
        return;
    }
    const clang::Sema::ContextRAII context(sema(), ast().getTranslationUnitDecl());
    const clang::CXXRecordDecl& record = *classes.at(&info);
    std::vector<Function*> functions;
    if (const auto next = walks.find(&info); next != walks.end())
    {
        if (name == "next")
        {
            std::string problem;
            const QualType item = next->second->getReturnType()->getPointeeType();
            const Type* type = map(item.getUnqualifiedType(), problem);
            const Type* result = type != nullptr ? types.optional(types.pointer(type, !item.isConstQualified())) : nullptr;
            if (result != nullptr)
            {
                functions.push_back(&simpleMethod(
                    info, name, PassMode::Change, {Giving::Value, result, spell(next->second->getReturnType())}, "self->next()", false));
                functions[0]->sources = {{-1, true}};
            }
        }
    }
    else if (std::isalpha(static_cast<unsigned char>(name[0])) != 0 || name[0] == '_')
    {
        if (!addNamed(info, record, name, functions))
        {
            addExtra(info, record, name, functions);
        }
    }
    else
    {
        addOperators(info, record, name, functions);
        for (Function* function : functions)
        {
            function->kind = FunctionKind::Operator;
        }
    }
    keepOnce(functions);
    if (!functions.empty())
    {
        info.methods[program.texts.emplace_back(name)] = std::move(functions);
    }
}

void CppReader::addAllMethods(StructInfo& info)
{
    complete(info);
    if (!isRead || info.isOpaque)
    {
        return;
    }
    std::set<std::string> all = {"view", "varView", "clone", "value", "call", "assign"};
    const auto addNames = [&](const clang::CXXRecordDecl& record)
    {
        for (const clang::Decl* decl : record.decls())
        {
            const clang::Decl* const meant =
                llvm::isa<clang::UsingShadowDecl>(decl) ? llvm::cast<clang::NamedDecl>(decl)->getUnderlyingDecl() : decl;
            const auto* named = llvm::dyn_cast<clang::NamedDecl>(meant);
            if (llvm::isa<clang::FunctionDecl, clang::FunctionTemplateDecl>(meant) && named->getIdentifier() != nullptr &&
                decl->getAccess() == clang::AS_public)
            {
                all.insert(named->getName().str());
            }
        }
        return true;
    };
    const clang::CXXRecordDecl& record = *classes.at(&info)->getDefinition();
    addNames(record);
    record.forallBases([&](const clang::CXXRecordDecl* base) { return addNames(*base); });
    for (const std::string& name : all)
    {
        addMethods(info, name);
    }
}

bool CppReader::addNamed(StructInfo& info, const clang::CXXRecordDecl& record, std::string_view name, std::vector<Function*>& functions)
{
    clang::LookupResult all(sema(), &ast().Idents.get(llvm::StringRef(name)), end(), clang::Sema::LookupOrdinaryName);
    all.suppressDiagnostics();
    sema().LookupQualifiedName(all, const_cast<clang::CXXRecordDecl*>(&record));
    std::string problem;
    bool isThere = false;
    for (auto each = all.begin(); each != all.end(); ++each)
    {
        const clang::NamedDecl* found = (*each)->getUnderlyingDecl();
        if (!llvm::isa<clang::FunctionDecl, clang::FunctionTemplateDecl>(found))
        {
            continue;
        }
        isThere = true;
        if (each.getAccess() != clang::AS_public)
        {
            problem = problem.empty() ? "it is not public" : problem;
            continue;
        }
        const clang::FunctionDecl* function = prepared(*found, problem);
        if (function == nullptr)
        {
            continue;
        }
        const bool isStatic = llvm::cast<clang::CXXMethodDecl>(function)->isStatic();
        std::string call = (isStatic ? spell(ast().getCanonicalTagType(&record)) + "::" : "self->") + std::string(name);
        addFunctions({.function = function,
                         .name = name,
                         .owner = &info,
                         .isStatic = isStatic,
                         .write = [call](const std::vector<std::string>& arguments) { return call + "(" + join(arguments) + ")"; }},
            functions, problem);
    }
    if (isThere && functions.empty())
    {
        info.hidden[program.texts.emplace_back(name)] = problem;
    }
    return isThere;
}

Function& CppReader::simpleMethod(
    StructInfo& info, std::string_view name, PassMode mode, const Result& result, std::string call, bool canThrow)
{
    Function& function = newFunction(name, &info, classes.at(&info));
    function.self = thisOf(program, info, mode);
    if (result.how == Giving::Address || result.how == Giving::View)
    {
        function.sources = {{-1, true}};
    }
    Bridge bridge{.name = function.linkName, .parameters = selfOf(info, mode == PassMode::Read), .call = std::move(call)};
    setResult(function, bridge, result, canThrow);
    return function;
}

/// Methods for what C++ says without a name that would be one here.
void CppReader::addExtra(StructInfo& info, const clang::CXXRecordDecl& record, std::string_view name, std::vector<Function*>& functions)
{
    const QualType type = ast().getCanonicalTagType(&record);
    if (name == "view" || name == "varView")
    {
        const bool isChanging = name == "varView";
        const Headers::Items* const known = itemsOf(info);
        if (known != nullptr && (known->isMutable || !isChanging))
        {
            const Type* slice = types.slice(known->element, isChanging);
            functions.push_back(&simpleMethod(info, name, isChanging ? PassMode::Change : PassMode::Read, {Giving::View, slice, ""},
                "tempraView{static_cast<const void*>(self->data()), static_cast<__SIZE_TYPE__>(self->size())}", false));
        }
        return;
    }
    if (name == "walk" || name == "varWalk")
    {
        addWalk(info, record, name == "varWalk", functions);
        return;
    }
    if (name == "clone")
    {
        if (info.isClass && !info.isUnfinished && isCopied(record))
        {
            functions.push_back(
                &simpleMethod(info, name, PassMode::Read, {Giving::Object, info.type, spell(type)}, "*self", isThrowing(record)));
        }
        return;
    }
    // The object behind a pointer that is a class, and a class that is called like a function.
    const clang::OverloadedOperatorKind kind = name == "value" ? clang::OO_Star
        : name == "call"                                       ? clang::OO_Call
        : name == "assign"                                     ? clang::OO_Equal
                                                               : clang::OO_None;
    if (kind == clang::OO_None)
    {
        return;
    }
    clang::LookupResult all(sema(), ast().DeclarationNames.getCXXOperatorName(kind), end(), clang::Sema::LookupOrdinaryName);
    all.suppressDiagnostics();
    sema().LookupQualifiedName(all, const_cast<clang::CXXRecordDecl*>(&record));
    std::string problem;
    for (auto each = all.begin(); each != all.end(); ++each)
    {
        const clang::FunctionDecl* function =
            each.getAccess() == clang::AS_public ? prepared(*(*each)->getUnderlyingDecl(), problem) : nullptr;
        if (function == nullptr || (kind == clang::OO_Star && function->getNumParams() != 0))
        {
            continue;
        }
        const std::string call = std::format("self->operator{}", signOf(kind));
        addFunctions({.function = function,
                         .name = name,
                         .owner = &info,
                         .write = [call](const std::vector<std::string>& arguments) { return call + "(" + join(arguments) + ")"; }},
            functions, problem);
    }
}

void CppReader::addWalk(StructInfo& info, const clang::CXXRecordDecl& record, bool isChanging, std::vector<Function*>& functions)
{
    const QualType type = ast().getCanonicalTagType(&record);
    const QualType list = isChanging ? type : type.withConst();
    const auto found = ast().getTranslationUnitDecl()->lookup(&ast().Idents.get("tempraWalk"));
    clang::TemplateArgumentListInfo arguments(end(), end());
    arguments.addArgument(clang::TemplateArgumentLoc(clang::TemplateArgument(list), ast().getTrivialTypeSourceInfo(list, end())));
    clang::QualType walker;
    {
        const clang::Sema::SFINAETrap trap(sema());
        walker = sema().CheckTemplateIdType(clang::ElaboratedTypeKeyword::None,
            clang::TemplateName(llvm::cast<clang::ClassTemplateDecl>(found.front())), end(), arguments, nullptr, false);
        if (walker.isNull() || trap.hasErrorOccurred() || !sema().isCompleteType(end(), walker))
        {
            return;
        }
    }
    const clang::CXXRecordDecl& walked = *walker->getAsCXXRecordDecl();
    std::string problem;
    for (const clang::NamedDecl* each : walked.lookup(&ast().Idents.get("next")))
    {
        const clang::FunctionDecl* next = prepared(*each, problem);
        const std::optional<Result> result = next != nullptr ? give(walker, nullptr, problem) : std::nullopt;
        if (!result)
        {
            return;
        }
        StructInfo& kept = structOf(walked);
        kept.isRef = true; // It points into the list.
        walks[&kept] = const_cast<clang::FunctionDecl*>(next);
        Function& function = simpleMethod(info, isChanging ? "varWalk" : "walk", isChanging ? PassMode::Change : PassMode::Read,
            {result->how, result->type, result->spelled}, spell(walker) + "(*self)", false);
        function.sources = {{-1, true}};
        functions.push_back(&function);
    }
}

void CppReader::addOperators(StructInfo& info, const clang::CXXRecordDecl& record, std::string_view key, std::vector<Function*>& functions)
{
    if (key == "[" && itemsOf(info) != nullptr)
    {
        return; // The items are found without asking C++, which would not check the index.
    }
    std::string problem;
    for (const bool isUnary : {false, true})
    {
        const clang::OverloadedOperatorKind kind = operatorOf(key, isUnary);
        if (kind == clang::OO_None)
        {
            continue;
        }
        const clang::DeclarationName name = ast().DeclarationNames.getCXXOperatorName(kind);
        const std::string sign(signOf(kind));
        const size_t count = isUnary ? 0 : 1;
        clang::LookupResult members(sema(), name, end(), clang::Sema::LookupOrdinaryName);
        members.suppressDiagnostics();
        sema().LookupQualifiedName(members, const_cast<clang::CXXRecordDecl*>(&record));
        for (auto each = members.begin(); each != members.end(); ++each)
        {
            const clang::NamedDecl* found = (*each)->getUnderlyingDecl();
            const clang::FunctionDecl* function = each.getAccess() == clang::AS_public ? prepared(*found, problem) : nullptr;
            if (function == nullptr || function->getNumParams() != count)
            {
                continue;
            }
            addFunctions({.function = function,
                             .name = key,
                             .owner = &info,
                             .write =
                                 [=](const std::vector<std::string>& arguments) {
                                     return isUnary     ? sign + "*self"
                                         : sign == "[]" ? "(*self)[" + arguments[0] + "]"
                                                        : "*self " + sign + " (" + arguments[0] + ")";
                                 }},
                functions, problem);
        }
        // Functions outside of the class, next to it or declared in it as friends.
        std::vector<const clang::NamedDecl*> outside;
        for (clang::DeclContext* around : {const_cast<clang::DeclContext*>(record.getEnclosingNamespaceContext()),
                 static_cast<clang::DeclContext*>(ast().getTranslationUnitDecl())})
        {
            for (const clang::NamedDecl* found : around->getRedeclContext()->lookup(name))
            {
                outside.push_back(found);
            }
        }
        for (const clang::FriendDecl* friendly : record.friends())
        {
            if (const clang::NamedDecl* found = friendly->getFriendDecl(); found != nullptr && found->getDeclName() == name)
            {
                outside.push_back(found);
            }
        }
        std::set<const clang::Decl*> known;
        for (const clang::NamedDecl* found : outside)
        {
            const auto* function = llvm::dyn_cast<clang::FunctionDecl>(found);
            if (function == nullptr || function->getNumParams() != count + 1 || !known.insert(function->getCanonicalDecl()).second)
            {
                continue;
            }
            const auto* first = function->getParamDecl(0)->getType().getNonReferenceType()->getAsCXXRecordDecl();
            const bool isRight = first != nullptr && !function->getParamDecl(0)->getType()->isRValueReferenceType() &&
                (first->getCanonicalDecl() == record.getCanonicalDecl() ||
                    (first->getDefinition() != nullptr && record.isDerivedFrom(first)));
            if (!isRight || prepared(*function, problem) == nullptr)
            {
                continue;
            }
            addFunctions({.function = function,
                             .name = key,
                             .owner = &info,
                             .skipped = 1,
                             .write = [=](const std::vector<std::string>& arguments)
                             { return isUnary ? sign + "*self" : "*self " + sign + " (" + arguments[0] + ")"; }},
                functions, problem);
        }
    }
    const bool hasOwn = std::ranges::any_of(functions,
        [&](const Function* function)
        {
            const Type* type = function->parameters.empty() ? nullptr : function->parameters[0]->type;
            return type == info.type || (type != nullptr && type->is(TypeKind::Pointer) && type->element == info.type);
        });
    if (!hasOwn && key != "[" && key != "~")
    {
        addBetweenEqualTypes(info, record, key, functions);
    }
}

/// Asks Clang whether two objects of one class work with an operator. That finds templates
/// and what C++ makes of other operators.
QualType CppReader::resultOf(clang::BinaryOperatorKind kind, QualType type)
{
    const clang::EnterExpressionEvaluationContext unevaluated(sema(), clang::Sema::ExpressionEvaluationContext::Unevaluated);
    const clang::Sema::SFINAETrap trap(sema());
    auto* left = new (ast()) clang::OpaqueValueExpr(end(), type.withConst(), clang::VK_LValue);
    auto* right = new (ast()) clang::OpaqueValueExpr(end(), type.withConst(), clang::VK_LValue);
    const clang::UnresolvedSet<1> nothing;
    const clang::ExprResult combined = sema().CreateOverloadedBinOp(end(), kind, nothing, left, right);
    if (combined.isInvalid() || trap.hasErrorOccurred() || combined.get() == nullptr)
    {
        return {};
    }
    const QualType found = combined.get()->getType();
    return combined.get()->isLValue() ? ast().getLValueReferenceType(found) : found;
}

void CppReader::addBetweenEqualTypes(
    StructInfo& info, const clang::CXXRecordDecl& record, std::string_view key, std::vector<Function*>& functions)
{
    const QualType type = ast().getCanonicalTagType(&record);
    const bool isOrder = key == "<=>";
    const clang::OverloadedOperatorKind kind = isOrder ? clang::OO_Less : operatorOf(key, false);
    const QualType found = kind != clang::OO_None ? resultOf(clang::BinaryOperator::getOverloadedOpcode(kind), type) : QualType();
    std::string problem;
    std::optional<Result> result = found.isNull() ? std::nullopt : give(found, &info, problem);
    const std::optional<Passed> passed = pass(ast().getLValueReferenceType(type.withConst()), "a0", false, problem);
    if (!result || !passed || ((isOrder || key == "==") && result->type != types.boolean))
    {
        return;
    }
    std::string call = std::format("*self {} *a0", signOf(kind));
    if (isOrder)
    {
        const bool canDiffer = !resultOf(clang::BO_EQ, type).isNull();
        *result = {Giving::Order, coreType("Order")};
        call = std::format("*self < *a0 ? 0 : *a0 < *self ? 2 : {}", canDiffer ? "*self == *a0 ? 1 : 3" : "1");
    }
    Function& function = newFunction(key, &info, &record);
    function.self = thisOf(program, info, PassMode::Read);
    Local* other = program.arena.create<Local>();
    other->name = "other";
    other->type = passed->type;
    other->isParameter = true;
    other->mode = PassMode::Read;
    function.parameters = {other};
    function.isUnsafe = result->isUnsafe;
    Bridge bridge{.name = function.linkName, .parameters = selfOf(info, true) + ", " + passed->parameter, .call = std::move(call)};
    setResult(function, bridge, std::move(*result), false);
    functions.push_back(&function);
}

void CppReader::addConstructors(StructInfo& info)
{
    if (!isRead || info.isOpaque || !constructed.insert(&info).second)
    {
        return;
    }
    const clang::Sema::ContextRAII context(sema(), ast().getTranslationUnitDecl());
    const clang::CXXRecordDecl& record = *classes.at(&info);
    const clang::CXXDestructorDecl* destructor = record.getDestructor();
    const bool canEnd = destructor == nullptr || (!destructor->isDeleted() && destructor->getAccess() == clang::AS_public);
    if (record.isAbstract() || !canEnd)
    {
        return;
    }
    const std::string name = spell(ast().getCanonicalTagType(&record));
    std::string problem;
    std::vector<const clang::NamedDecl*> all;
    clang::LookupResult found(
        sema(), ast().DeclarationNames.getCXXConstructorName(ast().getCanonicalTagType(&record)), end(), clang::Sema::LookupOrdinaryName);
    for (clang::NamedDecl* each : sema().LookupConstructors(const_cast<clang::CXXRecordDecl*>(&record)))
    {
        all.push_back(each->getUnderlyingDecl());
    }
    for (const clang::NamedDecl* each : all)
    {
        const auto* known = llvm::dyn_cast<clang::CXXConstructorDecl>(each);
        const bool isCopy = known != nullptr && known->isCopyOrMoveConstructor();
        if (each->getAccess() != clang::AS_public || (isCopy && (!info.isClass || known->isMoveConstructor())))
        {
            continue;
        }
        if (const clang::FunctionDecl* function = prepared(*each, problem))
        {
            addFunctions({.function = function,
                             .name = "this",
                             .owner = &info,
                             .isConstructor = true,
                             .write = [name](const std::vector<std::string>& arguments)
                             { return std::format("::new (static_cast<void*>(self), tempraPlace()) {}({})", name, join(arguments)); }},
                info.constructors, problem);
        }
    }
    keepOnce(info.constructors);
}

// ---------------------------------------------------------------- templates

bool CppReader::takesType(const clang::NamedDecl& generic, size_t index)
{
    const clang::TemplateParameterList& parameters = *llvm::cast<clang::TemplateDecl>(generic).getTemplateParameters();
    const size_t at = std::min<size_t>(index, parameters.size() - 1);
    return !llvm::isa<clang::NonTypeTemplateParmDecl>(parameters.getParam(static_cast<unsigned>(at)));
}

QualType CppReader::toCpp(const Type* type, std::string& problem)
{
    clang::ASTContext& context = ast();
    switch (type->kind)
    {
    case TypeKind::Void: return context.VoidTy;
    case TypeKind::Bool: return context.BoolTy;
    case TypeKind::Character: return type->bits == 8 ? context.CharTy : type->bits == 16 ? context.Char16Ty : context.Char32Ty;
    case TypeKind::Integer:
    {
        if (type->isPointerSized)
        {
            return type->isSigned ? context.getPointerDiffType() : QualType(context.getSizeType());
        }
        if (type->bits == 64)
        {
            // The one that is called int64_t.
            const bool isLong = context.getTargetInfo().getInt64Type() == clang::TargetInfo::SignedLong;
            return type->isSigned ? isLong ? context.LongTy : context.LongLongTy
                : isLong          ? context.UnsignedLongTy
                                  : context.UnsignedLongLongTy;
        }
        const QualType found = context.getIntTypeForBitwidth(type->bits, type->isSigned ? 1 : 0);
        if (!found.isNull())
        {
            return found;
        }
        break;
    }
    case TypeKind::Float:
        if (!type->isBrain && (type->bits == 32 || type->bits == 64))
        {
            return type->bits == 32 ? context.FloatTy : context.DoubleTy;
        }
        break;
    case TypeKind::Optional:
        if (type->isNullable() && type->element->isRaw())
        {
            return toCpp(type->element, problem);
        }
        break;
    case TypeKind::Pointer:
        if (type->isRaw())
        {
            const QualType target = toCpp(type->element, problem);
            return target.isNull() ? target : context.getPointerType(type->isMutable ? target : target.withConst());
        }
        break;
    case TypeKind::Array:
    {
        const QualType element = toCpp(type->element, problem);
        return element.isNull()
            ? element
            : context.getConstantArrayType(element, llvm::APInt(64, type->length), nullptr, clang::ArraySizeModifier::Normal, 0);
    }
    case TypeKind::Struct:
        if (const auto known = classes.find(type->structure); known != classes.end())
        {
            return context.getCanonicalTagType(known->second);
        }
        break;
    default: break;
    }
    problem = "C++ has no type like it";
    return {};
}

CSymbol CppReader::instantiate(const Module& where, const clang::NamedDecl& generic, const std::vector<GenericArgument>& arguments)
{
    const auto scope = scopes.find(&where);
    root = scope != scopes.end() ? scope->second.header : &where;
    current = const_cast<Module*>(root);
    const clang::Sema::ContextRAII context(sema(), ast().getTranslationUnitDecl());
    clang::TemplateArgumentListInfo list(end(), end());
    for (size_t i = 0; i < arguments.size(); ++i)
    {
        std::string problem;
        if (arguments[i].type != nullptr)
        {
            const QualType type = toCpp(arguments[i].type, problem);
            if (type.isNull())
            {
                return {.problem = std::format("its argument {} cannot be used: {}", i + 1, problem)};
            }
            list.addArgument(clang::TemplateArgumentLoc(clang::TemplateArgument(type), ast().getTrivialTypeSourceInfo(type, end())));
            continue;
        }
        if (arguments[i].value == nullptr || arguments[i].value->kind != ExprKind::Integer)
        {
            return {.problem = std::format("its argument {} must be a number", i + 1)};
        }
        const llvm::APInt number = arguments[i].value->integer->extOrTrunc(64);
        clang::Expr* value = clang::IntegerLiteral::Create(ast(), number, ast().LongLongTy, end());
        list.addArgument(clang::TemplateArgumentLoc(clang::TemplateArgument(value, false), value));
    }
    if (const auto* functions = llvm::dyn_cast<clang::FunctionTemplateDecl>(&generic))
    {
        CSymbol result;
        std::string problem = "none of its templates fits these arguments";
        for (clang::NamedDecl* each : functions->getDeclContext()->getRedeclContext()->lookup(functions->getDeclName()))
        {
            auto* candidate = llvm::dyn_cast<clang::FunctionTemplateDecl>(each->getUnderlyingDecl());
            clang::FunctionDecl* found = nullptr;
            clang::sema::TemplateDeductionInfo info(end());
            const clang::Sema::SFINAETrap trap(sema(), info);
            if (candidate != nullptr &&
                sema().DeduceTemplateArguments(candidate, &list, QualType(), found, info, false) ==
                    clang::TemplateDeductionResult::Success &&
                found != nullptr)
            {
                CSymbol more;
                addDeclaration(more, *found, false);
                result.functions.insert(result.functions.end(), more.functions.begin(), more.functions.end());
                problem = more.problem.empty() ? problem : more.problem;
            }
        }
        keepOnce(result.functions);
        result.problem = result.functions.empty() ? problem : "";
        return result;
    }
    const clang::Sema::SFINAETrap trap(sema());
    auto* chosen = const_cast<clang::TemplateDecl*>(llvm::cast<clang::TemplateDecl>(&generic));
    const QualType type =
        sema().CheckTemplateIdType(clang::ElaboratedTypeKeyword::None, clang::TemplateName(chosen), end(), list, nullptr, false);
    if (type.isNull() || trap.hasErrorOccurred())
    {
        return {.problem = "it does not take these arguments"};
    }
    CSymbol result = typeSymbol(type);
    if (clang::TagDecl* tag = type->getAsTagDecl(); tag != nullptr && tag->getDefinition() != nullptr)
    {
        result.scope = scopeModule(*tag->getDefinition(), generic.getName().str());
    }
    return result;
}

// ---------------------------------------------------------------- bridges

std::string CppReader::write(const Bridge& bridge)
{
    const Result& result = bridge.result;
    const bool isObject = result.how == Giving::Object;
    const bool isInMemory =
        bridge.fallible != nullptr || result.how == Giving::View || (result.how == Giving::Value && hasRulesInC(result.type));
    std::string parameters = isInMemory ? "unsigned char* result" : "";
    const auto add = [&](const std::string& more) { parameters += (parameters.empty() || more.empty() ? "" : ", ") + more; };
    add(isObject ? "void* object" : "");
    add(bridge.parameters);
    Layouts layouts(program.types);
    const auto offset = [&](size_t part) { return bridge.fallible != nullptr ? layouts.resultOffset(bridge.fallible, part) : 0; };
    const std::string place = std::format("static_cast<void*>(result + {})", isInMemory ? offset(0) : 0);
    std::string type = "void";
    std::string body;
    switch (result.how)
    {
    case Giving::Nothing: body = bridge.call + ";"; break;
    case Giving::Object: body = std::format("::new (object, tempraPlace()) {}({});", result.spelled, bridge.call); break;
    case Giving::Order:
    {
        const uint64_t size = layouts.of(result.type).size;
        type = std::format("__UINT{}_TYPE__", size * 8);
        body = std::format("return static_cast<{}>({});", type, bridge.call);
        break;
    }
    case Giving::Address:
        type = "const volatile void*";
        body = isInMemory ? std::format("::new ({}, tempraPlace()) (const volatile void*)(__builtin_addressof({}));", place, bridge.call)
                          : std::format("return __builtin_addressof({});", bridge.call);
        break;
    case Giving::View:
        body = result.spelled.empty()
            ? std::format("::new ({}, tempraPlace()) tempraView({});", place, bridge.call)
            : std::format("{} view = {}; ::new ({}, tempraPlace()) tempraView{{static_cast<const void*>(view.data()), view.size()}};",
                  result.spelled, bridge.call, place);
        break;
    case Giving::Value:
        type = "tempraResult_" + bridge.name;
        body = isInMemory ? std::format("::new ({}, tempraPlace()) {}({});", place, type, bridge.call)
                          : std::format("return static_cast<{}>({});", type, bridge.call);
        break;
    }
    std::string text = result.how == Giving::Value ? "typedef " + result.spelled + " " + type + ";\n" : "";
    if (bridge.fallible != nullptr)
    {
        body = std::format("try {{ {} result[{}] = 0; }} catch (...) {{ tempraCatch(result + {}); result[{}] = 1; }}", body, offset(2),
            offset(1), offset(2));
    }
    return text +
        std::format(
            "extern \"C\" {} {}({}) noexcept {{ {}{} }}\n", isInMemory ? "void" : type, bridge.name, parameters, bridge.setup, body);
}

/// Turns the exception that is being caught into a `CppError` with its message.
std::string CppReader::writeCatch()
{
    const Type* error = errorType;
    const Type* text = error->enumeration->variants[0].payload[0];
    Layouts layouts(program.types);
    layouts.of(text);
    const uint64_t start = layouts.dataOffset(error, 0, 0);
    const auto offsetOf = [&](std::string_view name)
    { return start + std::ranges::find(text->structure->fields, name, &Field::name)->offset; };
    const uint64_t size = layouts.of(error->enumeration->tag).size;
    return std::format(R"(#include <exception>
extern "C" void* tempraAllocate(__SIZE_TYPE__);
static void tempraCatch(unsigned char* error) noexcept
{{
    const auto keep = [&](const char* text)
    {{
        const __SIZE_TYPE__ length = __builtin_strlen(text);
        const __SIZE_TYPE__ capacity = length == 0 ? 1 : length;
        void* memory = ::tempraAllocate(capacity);
        if (memory == nullptr) {{ __builtin_trap(); }}
        __builtin_memcpy(memory, text, length);
        *reinterpret_cast<void**>(error + {}) = memory;
        *reinterpret_cast<__SIZE_TYPE__*>(error + {}) = length;
        *reinterpret_cast<__SIZE_TYPE__*>(error + {}) = capacity;
        *reinterpret_cast<__UINT{}_TYPE__*>(error) = {};
    }};
    try {{ throw; }}
    catch (const std::exception& known) {{ keep(known.what()); }}
    catch (const char* text) {{ keep(text); }}
    catch (...) {{ keep("something that is no std::exception"); }}
}}
)",
        offsetOf("data"), offsetOf("usedLength"), offsetOf("capacity"), size * 8, error->enumeration->variants[0].value->getZExtValue());
}

std::unique_ptr<llvm::Module> CppReader::makeBridges(llvm::LLVMContext& context, bool isOptimized, const std::string&, bool,
    const std::function<bool(const std::string&)>& isWanted, std::string& problem)
{
    std::string text;
    bool canThrow = false;
    for (const Bridge& bridge : bridges)
    {
        if (isWanted(bridge.name))
        {
            text += write(bridge);
            canThrow |= bridge.fallible != nullptr;
        }
    }
    text += macros;
    if (text.empty())
    {
        return nullptr;
    }
    text = (canThrow ? writeCatch() : "") + std::string(Prelude) + text;
    const std::string level = isOptimized ? "-O2" : "-O0";
    const std::string record = recordOf(level);
    for (const bool isKept : {true, false})
    {
        const Snapshot snapshot = isKept ? keptSnapshot(record) : makeSnapshot(level, record);
        if (!snapshot.path.empty())
        {
            if (auto compiled = compileText(context, isOptimized, text, snapshot, problem))
            {
                return compiled;
            }
            problem.clear();
        }
    }
    return compileText(context, isOptimized, imports + std::string(Walk) + text, {}, problem);
}

} // namespace tempra
