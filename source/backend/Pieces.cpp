#include "backend/Pieces.h"

#include "c/Cache.h"

#include <llvm/ADT/ScopeExit.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Bitcode/BitcodeReader.h>
#include <llvm/Bitcode/BitcodeWriter.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/InlineAsm.h>
#include <llvm/IR/InstrTypes.h>
#include <llvm/IR/Instructions.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Threading.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/thread.h>
#include <llvm/Support/xxhash.h>
#include <llvm/Transforms/Utils/Cloning.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>
#include <llvm/Transforms/Utils/ValueMapper.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace tempra
{

namespace
{

/// Changes whenever the same piece becomes other code.
constexpr const char* Format = "1";

/// Programs with less instructions are optimized as a whole, which takes no time worth mentioning.
constexpr size_t SmallProgram = 15'000;

/// About how many instructions a piece has that is not optimized.
constexpr size_t PieceSize = 4'000;

/// Up to how many instructions a function of another piece is copied, to be put where it is called.
constexpr size_t LongestCopy = 200;

/// Up to how many bytes a constant has that each piece can have for itself.
constexpr uint64_t LongestConstant = 256;

/// The name of the pieces with what is not from Tempra files.
constexpr std::string_view FromClang = "C";

/// How a piece has a function or a variable.
enum class Part : uint8_t
{
    Declared, ///< It is in another piece, or outside of the program.
    Known, ///< The same, but the optimizer knows what is in it.
    Copied, ///< Other pieces can have it too.
    Defined, ///< Only this piece has it.
};

bool isWhole(const llvm::Module& whole, const TargetOptions& options)
{
    // Other programs get to see libraries and object files, with all names in them.
    const bool isLinked = options.kind == OutputKind::Executable || options.kind == OutputKind::SharedLibrary;
    return !isLinked || options.optimization == Optimization::Most || options.optimization == Optimization::Smallest ||
        !whole.alias_empty() || !whole.ifunc_empty() || !whole.getModuleInlineAsm().empty() ||
        whole.getNamedGlobal("llvm.global_ctors") != nullptr || whole.getNamedGlobal("llvm.global_dtors") != nullptr;
}

/// Finds out what is where.
class Divider
{
public:
    Divider(llvm::Module& whole, const Homes& homes, const TargetOptions& options)
        : whole(whole), homes(homes), isOptimized(options.optimization != Optimization::None)
    {
    }

    /// Gives nothing if the program is too small.
    std::vector<Piece> run()
    {
        size_t size = 0;
        for (llvm::Function& function : whole)
        {
            size += factsOf(function).size;
        }
        if (isOptimized && size < SmallProgram)
        {
            return {};
        }
        findKept();
        assign();
        std::vector<std::pair<std::string_view, Content>> contents;
        for (auto& [name, roots] : pieces)
        {
            contents.emplace_back(name, follow(std::move(roots)));
        }
        std::vector<Piece> result;
        for (const auto& [name, content] : contents)
        {
            result.push_back(make(name, content));
        }
        return result;
    }

private:
    struct Facts
    {
        std::vector<llvm::GlobalValue*> uses; ///< In the order of the code, each once.
        size_t size = 0; ///< In instructions.
        bool hasAssembly = false;
    };

    /// What is in a piece, in the order in which it is found.
    struct Content
    {
        std::vector<llvm::GlobalValue*> order;
        std::unordered_map<const llvm::GlobalValue*, Part> parts;
    };

    llvm::Module& whole;
    const Homes& homes;
    bool isOptimized;
    std::unordered_map<const llvm::GlobalValue*, Facts> facts;
    std::unordered_set<const llvm::GlobalValue*> kept; ///< What stays although nothing uses it.
    std::unordered_set<const llvm::GlobalValue*> seen; ///< What other pieces use than the one that has it.
    std::map<std::string, std::vector<llvm::GlobalValue*>> pieces;

    static void addUses(const llvm::Constant* constant, Facts& found, std::unordered_set<const llvm::Constant*>& visited)
    {
        if (!visited.insert(constant).second)
        {
            return;
        }
        if (const auto* global = llvm::dyn_cast<llvm::GlobalValue>(constant))
        {
            found.uses.push_back(const_cast<llvm::GlobalValue*>(global));
            return;
        }
        for (const llvm::Use& each : constant->operands())
        {
            if (const auto* inner = llvm::dyn_cast<llvm::Constant>(each.get()))
            {
                addUses(inner, found, visited);
            }
        }
    }

    const Facts& factsOf(const llvm::GlobalValue& global)
    {
        const auto [known, isNew] = facts.try_emplace(&global);
        Facts& found = known->second;
        if (!isNew)
        {
            return found;
        }
        std::unordered_set<const llvm::Constant*> visited;
        if (const auto* variable = llvm::dyn_cast<llvm::GlobalVariable>(&global))
        {
            if (variable->hasInitializer())
            {
                addUses(variable->getInitializer(), found, visited);
            }
            return found;
        }
        const auto& function = llvm::cast<llvm::Function>(global);
        for (const llvm::Use& each : function.operands()) // Such as what it does with exceptions of C++.
        {
            addUses(llvm::cast<llvm::Constant>(each.get()), found, visited);
        }
        for (const llvm::BasicBlock& block : function)
        {
            found.size += block.size();
            for (const llvm::Instruction& instruction : block)
            {
                for (const llvm::Use& each : instruction.operands())
                {
                    if (const auto* constant = llvm::dyn_cast<llvm::Constant>(each.get()))
                    {
                        addUses(constant, found, visited);
                    }
                    found.hasAssembly |= llvm::isa<llvm::InlineAsm>(each.get());
                }
            }
        }
        return found;
    }

    uint64_t sizeOf(const llvm::GlobalVariable& variable) const
    {
        return whole.getDataLayout().getTypeAllocSize(variable.getValueType()).getFixedValue();
    }

    void findKept()
    {
        for (const char* name : {"llvm.used", "llvm.compiler.used"})
        {
            if (const llvm::GlobalVariable* list = whole.getNamedGlobal(name); list != nullptr && list->hasInitializer())
            {
                for (const llvm::GlobalValue* each : factsOf(*list).uses)
                {
                    kept.insert(each);
                }
            }
        }
    }

    /// Whether each piece that uses it gets its own copy.
    bool isShared(const llvm::GlobalValue& global) const
    {
        if (kept.contains(&global))
        {
            return false;
        }
        const auto home = homes.find(&global);
        if (const auto* variable = llvm::dyn_cast<llvm::GlobalVariable>(&global))
        {
            if (!variable->hasLocalLinkage())
            {
                return variable->hasLinkOnceLinkage();
            }
            // Texts, the tables of methods, and short constants.
            return variable->isConstant() && !variable->hasSection() &&
                (variable->hasGlobalUnnamedAddr() || (home != homes.end() && sizeOf(*variable) <= LongestConstant));
        }
        // What is not in the list comes from Clang: functions that help with calls, and those that
        // headers define.
        return isOptimized && (home != homes.end() ? home->second.isShared : global.hasLocalLinkage() || global.hasLinkOnceLinkage());
    }

    /// Adds everything that makes one constant different from another.
    static void describe(const llvm::Constant& constant, std::string& text, std::unordered_set<const llvm::Constant*>& visited)
    {
        text += std::format("{} ", static_cast<unsigned>(constant.getValueID()));
        const auto* variable = llvm::dyn_cast<llvm::GlobalVariable>(&constant);
        if (variable != nullptr && variable->isConstant() && variable->hasLocalLinkage() && variable->hasInitializer())
        {
            if (visited.insert(variable).second)
            {
                describe(*variable->getInitializer(), text, visited);
            }
        }
        else if (const auto* global = llvm::dyn_cast<llvm::GlobalValue>(&constant))
        {
            text += global->getName();
        }
        else if (const auto* data = llvm::dyn_cast<llvm::ConstantDataSequential>(&constant))
        {
            text += data->getRawDataValues();
        }
        else if (const auto* integer = llvm::dyn_cast<llvm::ConstantInt>(&constant))
        {
            text += llvm::toString(integer->getValue(), 16, false);
        }
        else
        {
            for (const llvm::Use& each : constant.operands())
            {
                describe(*llvm::cast<llvm::Constant>(each.get()), text, visited);
            }
        }
    }

    /// Gives constants names that do not depend on the rest of the program. Values that were made
    /// while compiling often share a name, and LLVM adds numbers to those.
    static void rename(llvm::GlobalVariable& variable)
    {
        std::string text;
        std::unordered_set<const llvm::Constant*> visited;
        describe(*variable.getInitializer(), text, visited);
        const llvm::StringRef name = variable.getName().rtrim("0123456789").rtrim('.');
        variable.setName(std::format("{}~{:x}", std::string_view(name), llvm::xxh3_64bits(llvm::StringRef(text))));
    }

    /// Gives each definition that is not shared to a piece.
    void assign()
    {
        std::map<std::string_view, std::vector<llvm::GlobalValue*>> modules;
        for (llvm::GlobalValue& global : whole.global_values())
        {
            if (global.isDeclaration() || global.getName().starts_with("llvm.") || isShared(global))
            {
                continue;
            }
            const auto home = homes.find(&global);
            modules[home == homes.end() ? FromClang : home->second.module].push_back(&global);
            if (global.hasLocalLinkage() && !global.getName().contains('.') && !global.getName().contains(' '))
            {
                global.setName("tempra." + global.getName()); // C could have the same name.
            }
            if (auto* variable = llvm::dyn_cast<llvm::GlobalVariable>(&global); variable != nullptr && variable->isConstant() &&
                variable->hasLocalLinkage())
            {
                rename(*variable);
            }
        }
        for (auto& [module, globals] : modules)
        {
            size_t size = 0;
            for (const llvm::GlobalValue* each : globals)
            {
                size += factsOf(*each).size;
            }
            // Only a power of two, so that not each new function moves the others around. What Clang
            // made has groups that belong together.
            const size_t count = isOptimized || module == FromClang ? 1 : std::bit_ceil(size / PieceSize + 1);
            for (llvm::GlobalValue* each : globals)
            {
                const size_t number = llvm::xxh3_64bits(each->getName()) % count;
                pieces[std::format("{}:{}", module, number)].push_back(each);
            }
        }
        for (auto& [name, roots] : pieces)
        {
            std::ranges::sort(roots, {}, [](const llvm::GlobalValue* each) { return each->getName(); });
        }
    }

    /// Whether the optimizer should know what is in a function or variable of another piece.
    bool isWorthKnowing(const llvm::GlobalValue& global, size_t limit)
    {
        if (!isOptimized || global.isDeclaration() || global.isThreadLocal() || global.hasSection() || kept.contains(&global))
        {
            return false;
        }
        if (const auto* variable = llvm::dyn_cast<llvm::GlobalVariable>(&global))
        {
            return variable->isConstant() && sizeOf(*variable) <= LongestConstant;
        }
        const auto& function = llvm::cast<llvm::Function>(global);
        const Facts& known = factsOf(function);
        return known.size <= limit && !known.hasAssembly && !function.hasFnAttribute(llvm::Attribute::NoInline) &&
            !function.hasFnAttribute(llvm::Attribute::Naked);
    }

    Content follow(std::vector<llvm::GlobalValue*> roots)
    {
        Content content;
        std::vector<size_t> limits; ///< How long a function may be that is copied because of one in `order`.
        for (llvm::GlobalValue* each : roots)
        {
            content.parts.emplace(each, Part::Defined);
            limits.push_back(LongestCopy);
        }
        content.order = std::move(roots);
        for (size_t i = 0; i < content.order.size(); ++i)
        {
            const llvm::GlobalValue& user = *content.order[i];
            const Part part = content.parts.at(&user);
            if (part == Part::Declared)
            {
                continue;
            }
            const size_t limit = part == Part::Known ? limits[i] * 2 / 3 : limits[i];
            for (llvm::GlobalValue* each : factsOf(user).uses)
            {
                if (content.parts.contains(each))
                {
                    continue;
                }
                const bool isCopied = !each->isDeclaration() && isShared(*each);
                const Part how = isCopied ? Part::Copied : isWorthKnowing(*each, limit) ? Part::Known : Part::Declared;
                content.parts.emplace(each, how);
                content.order.push_back(each);
                limits.push_back(limit);
                if (!isCopied)
                {
                    seen.insert(each);
                }
            }
        }
        return content;
    }

    llvm::GlobalValue::LinkageTypes linkageOf(const llvm::GlobalValue& global, Part part) const
    {
        switch (part)
        {
        case Part::Declared:
            return global.isDeclaration() ? global.getLinkage() : llvm::GlobalValue::ExternalLinkage;
        case Part::Known: return llvm::GlobalValue::AvailableExternallyLinkage;
        case Part::Copied: break;
        case Part::Defined:
            if (seen.contains(&global) && global.hasLocalLinkage())
            {
                return llvm::GlobalValue::ExternalLinkage;
            }
            if (seen.contains(&global) && global.hasLinkOnceLinkage())
            {
                return llvm::GlobalValue::getWeakLinkage(global.hasLinkOnceODRLinkage());
            }
        }
        return global.getLinkage();
    }

    /// Writes a piece as a module of its own.
    Piece make(std::string_view name, const Content& content)
    {
        llvm::Module made(name, whole.getContext());
        made.setSourceFileName(name);
        made.setDataLayout(whole.getDataLayout());
        made.setTargetTriple(whole.getTargetTriple());
        llvm::ValueToValueMapTy values;
        for (const llvm::GlobalValue* each : content.order)
        {
            values[each] = declare(made, *each, content.parts.at(each));
        }
        copyLists(made, values);
        std::vector<llvm::GlobalValue*> staying;
        bool hasAssembly = false;
        for (const llvm::GlobalValue* each : content.order)
        {
            const Part part = content.parts.at(each);
            if (part == Part::Declared)
            {
                continue;
            }
            hasAssembly |= factsOf(*each).hasAssembly;
            auto& copy = *llvm::cast<llvm::GlobalObject>(static_cast<llvm::Value*>(values[each]));
            if (kept.contains(each))
            {
                staying.push_back(&copy);
            }
            if (const llvm::Comdat* group = llvm::cast<llvm::GlobalObject>(each)->getComdat(); group != nullptr && part != Part::Known)
            {
                // Another piece may have copied other parts of a group, and the linker keeps only one.
                llvm::Comdat* same = made.getOrInsertComdat(part == Part::Copied ? copy.getName() : group->getName());
                same->setSelectionKind(group->getSelectionKind());
                copy.setComdat(same);
            }
            if (const auto* function = llvm::dyn_cast<llvm::Function>(each))
            {
                auto& target = llvm::cast<llvm::Function>(copy);
                for (size_t i = 0; i < function->arg_size(); ++i)
                {
                    const auto number = static_cast<unsigned>(i);
                    target.getArg(number)->setName(function->getArg(number)->getName());
                    values[function->getArg(number)] = target.getArg(number);
                }
                llvm::SmallVector<llvm::ReturnInst*, 8> returns;
                llvm::CloneFunctionInto(&target, function, values, llvm::CloneFunctionChangeType::ClonedModule, returns);
                continue;
            }
            const auto& variable = llvm::cast<llvm::GlobalVariable>(*each);
            auto& target = llvm::cast<llvm::GlobalVariable>(copy);
            target.setInitializer(llvm::MapValue(variable.getInitializer(), values));
            if (part != Part::Known)
            {
                llvm::SmallVector<std::pair<unsigned, llvm::MDNode*>, 1> notes;
                variable.getAllMetadata(notes);
                for (const auto& [kind, note] : notes)
                {
                    target.addMetadata(kind, *llvm::MapMetadata(note, values));
                }
            }
        }
        llvm::appendToUsed(made, staying);
        if (const llvm::NamedMDNode* places = whole.getNamedMetadata(AssemblyPlaces); places != nullptr && hasAssembly)
        {
            llvm::NamedMDNode* copy = made.getOrInsertNamedMetadata(AssemblyPlaces);
            for (const llvm::MDNode* each : places->operands())
            {
                copy->addOperand(const_cast<llvm::MDNode*>(each));
            }
        }
        Piece piece;
        piece.module = name.substr(0, name.rfind(':'));
        llvm::raw_svector_ostream stream(piece.code);
        llvm::WriteBitcodeToFile(made, stream);
        return piece;
    }

    llvm::GlobalValue* declare(llvm::Module& made, const llvm::GlobalValue& global, Part part) const
    {
        const llvm::GlobalValue::LinkageTypes linkage = linkageOf(global, part);
        // LLVM adds numbers to names that are there several times, and those depend on the whole program.
        const bool isNamed = part != Part::Copied || !global.hasLocalLinkage() || llvm::isa<llvm::Function>(global);
        const llvm::StringRef name = isNamed ? global.getName() : "constant";
        llvm::GlobalObject* copy = nullptr;
        if (const auto* function = llvm::dyn_cast<llvm::Function>(&global))
        {
            llvm::Function* target =
                llvm::Function::Create(function->getFunctionType(), linkage, function->getAddressSpace(), name, &made);
            target->copyAttributesFrom(function);
            if (part == Part::Declared)
            {
                target->setPersonalityFn(nullptr);
                target->setPrefixData(nullptr);
                target->setPrologueData(nullptr);
            }
            copy = target;
        }
        else
        {
            const auto& variable = llvm::cast<llvm::GlobalVariable>(global);
            auto* target = new llvm::GlobalVariable(made, variable.getValueType(), variable.isConstant(), linkage, nullptr, name, nullptr,
                variable.getThreadLocalMode(), variable.getAddressSpace(), variable.isExternallyInitialized());
            target->copyAttributesFrom(&variable);
            copy = target;
        }
        if (global.hasLocalLinkage() && !llvm::GlobalValue::isLocalLinkage(linkage))
        {
            copy->setVisibility(llvm::GlobalValue::HiddenVisibility);
            copy->setDSOLocal(true);
        }
        if (part == Part::Declared || part == Part::Known)
        {
            if (!global.isDeclarationForLinker())
            {
                copy->setDLLStorageClass(llvm::GlobalValue::DefaultStorageClass);
                // What C++ headers define can also be in a library of the system, which then counts.
                copy->setDSOLocal(global.isDSOLocal() || global.isStrongDefinitionForLinker());
            }
            copy->setSection("");
        }
        return copy;
    }

    /// Copies what is said about the whole program.
    void copyLists(llvm::Module& made, llvm::ValueToValueMapTy& values) const
    {
        for (const llvm::NamedMDNode& list : whole.named_metadata())
        {
            if (list.getName() == AssemblyPlaces)
            {
                continue;
            }
            const bool hasUnits = list.getName() == "llvm.dbg.cu";
            llvm::NamedMDNode* copy = made.getOrInsertNamedMetadata(list.getName());
            for (const llvm::MDNode* each : list.operands())
            {
                if (const auto* unit = llvm::dyn_cast<llvm::DICompileUnit>(each); unit != nullptr && hasUnits)
                {
                    // Its lists have everything in the program.
                    llvm::TempDICompileUnit own = unit->clone();
                    own->replaceGlobalVariables(nullptr);
                    own->replaceEnumTypes(nullptr);
                    own->replaceRetainedTypes(nullptr);
                    llvm::DICompileUnit* distinct = llvm::MDNode::replaceWithDistinct(std::move(own));
                    values.MD()[unit].reset(distinct);
                    copy->addOperand(distinct);
                    continue;
                }
                copy->addOperand(const_cast<llvm::MDNode*>(each));
            }
        }
    }
};

bool compilePiece(const Piece& piece, const TargetOptions& options, const std::string& path, std::string& problem)
{
    llvm::LLVMContext context;
    llvm::Expected<std::unique_ptr<llvm::Module>> module =
        llvm::parseBitcodeFile(llvm::MemoryBufferRef(llvm::StringRef(piece.code.data(), piece.code.size()), "piece"), context);
    if (!module)
    {
        problem = "a part of the program cannot be read: " + llvm::toString(module.takeError());
        return false;
    }
    const std::unique_ptr<llvm::TargetMachine> target = createTarget(options, problem);
    if (target == nullptr)
    {
        return false;
    }
    optimize(**module, *target, options);
    return writeOutput(**module, *target, OutputKind::Object, path, problem);
}

} // namespace

std::vector<Piece> divide(llvm::Module& whole, const Homes& homes, const TargetOptions& options)
{
    std::vector<Piece> pieces;
    if (!isWhole(whole, options))
    {
        pieces = Divider(whole, homes, options).run();
    }
    if (pieces.empty())
    {
        pieces.emplace_back().isWhole = true;
        llvm::raw_svector_ostream stream(pieces.back().code);
        llvm::WriteBitcodeToFile(whole, stream);
    }
    return pieces;
}

bool findPieces(const std::vector<Piece>& pieces, const TargetOptions& options, std::vector<std::string>& objects,
    std::vector<size_t>& missing, std::string& problem)
{
    const std::string folder = findCacheFolder("pieces");
    const std::unique_ptr<llvm::TargetMachine> target = createTarget(options, problem);
    if (folder.empty() || target == nullptr)
    {
        problem = folder.empty() ? "there is no folder for object files" : problem;
        return false;
    }
    const std::string common = std::format("{}\n{}\n{}\n{}\n{}\n{}\n", Format, compilerId(), target->getTargetTriple().str(),
        target->getTargetCPU().str(), target->getTargetFeatureString().str(), static_cast<int>(options.optimization));
    for (size_t i = 0; i < pieces.size(); ++i)
    {
        const std::string content = hashOf(llvm::StringRef(pieces[i].code.data(), pieces[i].code.size()));
        objects.push_back(folder + "/" + hashOf(common + content) + ".o");
        if (llvm::sys::fs::exists(objects[i]))
        {
            markAsUsed(objects[i]);
        }
        else
        {
            missing.push_back(i);
        }
    }
    return true;
}

bool compilePieces(const std::vector<Piece>& pieces, const TargetOptions& options, const std::vector<std::string>& objects,
    const std::vector<size_t>& missing, const std::function<void(const Piece&)>& start, std::string& problem)
{
    if (missing.empty())
    {
        return true;
    }
    const std::string folder = llvm::sys::path::parent_path(objects[0]).str();
    std::mutex lock;
    std::atomic<size_t> next = 0;
    const auto work = [&]
    {
        for (size_t index = next++; index < missing.size(); index = next++)
        {
            const size_t i = missing[index];
            start(pieces[i]);
            // Another compiler may do the same at this time.
            llvm::SmallString<128> unfinished;
            std::string mistake;
            if (const std::error_code failure = llvm::sys::fs::createUniqueFile(folder + "/unfinished-%%%%%%%%", unfinished))
            {
                mistake = "cannot write to '" + folder + "': " + failure.message();
            }
            else if (compilePiece(pieces[i], options, std::string(unfinished), mistake))
            {
                if (const std::error_code moved = llvm::sys::fs::rename(unfinished, objects[i]); moved && !llvm::sys::fs::exists(objects[i]))
                {
                    mistake = "cannot write '" + objects[i] + "': " + moved.message();
                }
            }
            llvm::sys::fs::remove(unfinished);
            if (!mistake.empty())
            {
                const std::scoped_lock guard(lock);
                problem += (problem.empty() ? "" : "\n") + mistake;
            }
        }
    };
    std::vector<llvm::thread> threads;
    const size_t count = std::min<size_t>(llvm::hardware_concurrency().compute_thread_count(), missing.size());
    for (size_t i = 1; i < count; ++i)
    {
        // The default is too small for LLVM on some systems.
        threads.emplace_back(std::optional<unsigned>(8u << 20), work);
    }
    work();
    for (llvm::thread& thread : threads)
    {
        thread.join();
    }
    removeUnused(folder);
    return problem.empty();
}

} // namespace tempra
