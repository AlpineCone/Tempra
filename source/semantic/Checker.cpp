#include "semantic/Checker.h"
#include "semantic/Check.h"

#include <algorithm>
#include <format>
#include <utility>

#include <llvm/Support/thread.h>

namespace tempra
{

void Checker::run()
{
    program.file = set.modules[0].file.get();
    loadCore();
    headers.setCore(
        [this](std::string_view name)
        {
            const Type* type = coreType(name);
            infoOf(type);
            infoOf(coreType("string")); // The message of an exception.
            return type;
        });
    for (Module& item : set.modules)
    {
        module = &item;
        for (const Node* node : item.tree.items)
        {
            declareItem(node, false);
        }
    }
    linkNames();
    // Generic code is checked once for all arguments, before it is used.
    for (size_t i = 0; i < templates.size(); ++i)
    {
        makeIdentity(templates[i]);
    }
    for (size_t i = 0; i < program.functions.size(); ++i)
    {
        makeIdentity(program.functions[i]);
    }
    for (Module& item : set.modules)
    {
        module = &item;
        for (auto& [name, symbol] : symbols())
        {
            resolveAlias(name, symbol);
        }
    }
    // By index, because C headers, generic code and sets of errors add more. What C++ has
    // is only looked at when it is needed, because one template can lead to endless others.
    for (size_t i = 0; i < program.structs.size(); ++i)
    {
        if (!program.structs[i].isCpp)
        {
            resolveStruct(program.structs[i]);
        }
    }
    for (size_t i = 0; i < program.enums.size(); ++i)
    {
        resolveEnum(program.enums[i]);
    }
    for (size_t i = 0; i < pendingArrays.size(); ++i)
    {
        const PendingArray array = pendingArrays[i];
        module = array.module;
        checkArraySize(array.type, array.range);
    }
    structsDone = true;
    for (const PendingDefaults& pending : pendingDefaults)
    {
        checkDefaults(pending);
    }
    // Checking one thing can make new ones out of generic code.
    size_t known = 0;
    do
    {
        foundUse = false;
        known = declarationCount();
        for (size_t i = 0; i < program.structs.size(); ++i)
        {
            if (program.structs[i].isCpp)
            {
                continue;
            }
            resolveStruct(program.structs[i]);
            checkFieldDefaults(program.structs[i]);
            checkConformance(program.structs[i]);
        }
        for (size_t i = 0; i < program.enums.size(); ++i)
        {
            resolveEnum(program.enums[i]);
            checkConformance(program.enums[i]);
        }
        for (size_t i = 0; i < program.interfaces.size(); ++i)
        {
            resolveInterface(program.interfaces[i]);
        }
        for (size_t i = 0; i < program.parameters.size(); ++i)
        {
            resolveParameter(program.parameters[i]);
        }
        for (size_t i = 0; i < program.functions.size(); ++i)
        {
            makeIdentity(program.functions[i]);
            resolveSignature(program.functions[i]);
        }
        for (size_t i = 0; i < program.globals.size(); ++i)
        {
            resolveGlobal(program.globals[i]);
        }
        for (size_t i = 0; i < program.functions.size(); ++i)
        {
            Function& function = program.functions[i];
            const bool isOther = function.isAbstract &&
                ((!function.arguments.empty() && !function.isIdentity) ||
                    (function.owner != nullptr && !function.owner->arguments.empty() && !function.owner->isIdentity));
            // A function with real arguments, or a method of a type with them, is looked at when
            // it is used. It was checked for all arguments, and may have lost to an overload.
            const bool isInstance = !function.arguments.empty() ||
                (function.owner != nullptr && !function.owner->arguments.empty() && !function.owner->isAbstract);
            const bool isUnused = isInstance && !function.isAbstract && !function.isUsed && function.kind != FunctionKind::Destructor;
            if (!isOther && !isUnused)
            {
                checkBody(function);
            }
        }
    } while (foundUse || known != declarationCount());
    for (const auto& [place, block] : blocks)
    {
        const Visit visit(*this, place, nullptr);
        runBlock(*block);
    }
    for (StructInfo& info : program.structs)
    {
        if (!info.isAbstract)
        {
            layoutOf(info.type); // The rest of the compiler needs it.
        }
    }
    for (StructInfo& info : program.structs)
    {
        checkSlots(info);
    }
    checkOverloads();
    module = &set.modules[0];
    checkMain();
    describeProject();
    reportWarnings();
}

const Checker::UsePlace* Checker::outerUse() const
{
    const Function* function = body.function;
    for (int i = 0; i < 100; ++i)
    {
        const auto use = usePlaces.find(function);
        if (use == usePlaces.end() || !use->second.module->isLibrary)
        {
            return use != usePlaces.end() ? &use->second : nullptr;
        }
        function = use->second.user;
    }
    return nullptr;
}

SourceRange Checker::rangeOf(const Node* node) const
{
    const auto& tokens = module->tree.source.tokens;
    const uint32_t begin = tokens[node->firstToken].range.begin;
    if (node->endToken <= node->firstToken)
    {
        return {begin, begin};
    }
    return {begin, tokens[node->endToken - 1].range.end};
}

Report Checker::errorWithHint(SourceRange range, std::string message, std::string hint)
{
    ++errorsFound;
    if (quietDepth > 0)
    {
        return Report();
    }
    const std::string place = instanceName();
    const FirstUse* const use = place.empty() ? nullptr : currentUse();
    if (use != nullptr && isOfLibrary(*module))
    {
        // Nobody can change the library, so the error is where the program uses it.
        Diagnostics& diagnostics = use->module->diagnostics;
        if (diagnostics.hasErrorAt(use->range))
        {
            return Report();
        }
        return diagnostics.error(use->range, std::move(message), std::move(hint)).note("this happens in '{}'", place);
    }
    if (!place.empty())
    {
        // The same mistake shows up again for each set of arguments.
        if (module->diagnostics.hasErrorAt(range))
        {
            return Report();
        }
    }
    Report report = module->diagnostics.error(range, std::move(message), std::move(hint));
    if (!place.empty())
    {
        report.note("this happens in '{}'", place);
        if (use != nullptr)
        {
            report.at(use->range, "these type arguments come from here", use->module == module ? nullptr : use->module->file.get());
        }
    }
    return report;
}

std::string Checker::instanceName() const
{
    const auto isReal = [](const GenericArguments& arguments)
    { return !arguments.empty() && std::ranges::none_of(arguments, isAbstractArgument); };
    std::string name;
    if (currentType != nullptr && isReal(currentType->arguments))
    {
        name = currentType->name;
    }
    if (currentArguments != nullptr && isReal(*currentArguments))
    {
        const std::string_view function = body.function != nullptr ? body.function->name : "";
        name += (name.empty() ? "" : ".") + std::string(function) + argumentList(*currentArguments);
    }
    if (name.size() > 100)
    {
        name = name.substr(0, 100) + "...";
    }
    return name;
}

void Checker::unsupported(const Node* node, std::string_view what)
{
    errorWithHint(rangeOf(node), std::format("{} not supported by the compiler yet", what),
        "write it in another way for now. It is part of the language, and a later version will support it");
}

Expr* Checker::make(ExprKind kind, const Type* type, SourceRange range)
{
    Expr* expr = program.arena.create<Expr>();
    expr->kind = kind;
    expr->type = type;
    expr->range = range;
    expr->inUnsafe = body.inUnsafe;
    return expr;
}

Expr* Checker::make(ExprKind kind, const Type* type, SourceRange range, Expr* a, Expr* b)
{
    Expr* expr = make(kind, type, range);
    expr->a = a;
    expr->b = b;
    return expr;
}

Expr* Checker::errorExpr(SourceRange range)
{
    const auto isAbstractHere = [this]
    {
        return (currentType != nullptr && currentType->isAbstract) ||
            (currentArguments != nullptr && std::ranges::any_of(*currentArguments, isAbstractArgument));
    };
    if (isAbstractHere())
    {
        ++unknownsFound; // It may have a type that is not known here.
    }
    else if (!module->diagnostics.hasErrors() && !set.hasErrors())
    {
        // Never lets code through that the compiler did not understand.
        error(range, "the compiler cannot check this code")
            .help("please report this at https://github.com/AlpineCone/Tempra/issues, with the code around it")
            .note("this is a mistake in the compiler, and not in your program");
    }
    return make(ExprKind::Error, types.error, range);
}

Expr* Checker::convert(Expr* value, Conversion conversion, const Type* type)
{
    Expr* expr = make(ExprKind::Convert, type, value->range, value);
    expr->conversion = conversion;
    return expr;
}

Expr* Checker::integerExpr(APSInt value, const Type* type, SourceRange range)
{
    Expr* expr = make(ExprKind::Integer, type, range);
    expr->integer = &program.integers.emplace_back(std::move(value));
    return expr;
}

Expr* Checker::realExpr(APFloat value, const Type* type, SourceRange range)
{
    Expr* expr = make(ExprKind::Float, type, range);
    expr->real = &program.reals.emplace_back(std::move(value));
    return expr;
}

Expr* Checker::booleanExpr(bool value, SourceRange range)
{
    return integerExpr(APSInt(APInt(1, value), true), types.boolean, range);
}

Stmt* Checker::makeStmt(StmtKind kind, SourceRange range)
{
    Stmt* stmt = program.arena.create<Stmt>();
    stmt->kind = kind;
    stmt->range = range;
    stmt->inUnsafe = body.inUnsafe;
    return stmt;
}

void check(ModuleSet& set, Headers& headers, Program& program, Index* index)
{
    // Code that runs while compiling may call functions much deeper than the
    // stack of the main thread allows. The rest is for the checker itself.
    constexpr unsigned size = 256u << 20;
    llvm::thread thread(std::optional<unsigned>(size),
        [&]
        {
            program.stackStart = stackAddress();
            program.stackSize = size / 4 * 3;
            Checker(set, headers, program, index).run();
        });
    thread.join();
}

const Function& Program::coreFunction(std::string_view name) const
{
    return *std::ranges::find_if(functions, [&](const Function& each)
        { return each.name == name && each.owner == nullptr && each.module->isLibrary && each.module->name == "core"; });
}

const Global& Program::coreGlobal(std::string_view name) const
{
    return *std::ranges::find_if(globals, [&](const Global& each)
        { return each.name == name && each.module != nullptr && each.module->isLibrary && each.module->name == "core"; });
}

} // namespace tempra
