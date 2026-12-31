#pragma once

#include "c/HeaderReader.h"

#include <clang/AST/DeclCXX.h>
#include <clang/Parse/Parser.h>
#include <clang/Sema/Sema.h>

namespace tempra
{

/// Reads the C++ headers of a program. Every function of C++ is called through a function
/// that Clang makes, which knows its real name, how it passes values and what it throws.
class CppReader final : public HeaderReader
{
public:
    using HeaderReader::HeaderReader;

    std::optional<CSymbol> find(const Module& where, std::string_view name) override;
    std::unique_ptr<llvm::Module> makeBridges(llvm::LLVMContext& context, bool isOptimized, const std::string& more, bool usesHeaders,
        const std::function<bool(const std::string&)>& isWanted, std::string& problem) override;

    /// All imports of a header have to agree on what happens to exceptions, because they
    /// share its functions.
    void checkThrows(ModuleSet& set);

    /// Finds out what is in a class that was only mentioned until now.
    void complete(StructInfo& info);

    /// Looks for the methods with a name, or for an operator by its first token.
    void addMethods(StructInfo& info, std::string_view name);
    void addConstructors(StructInfo& info);

    /// Adds the methods with any name.
    void addAllMethods(StructInfo& info);

    /// What a class like `std::vector` has next to each other in memory. Null for other classes.
    const Headers::Items* itemsOf(const StructInfo& info);

    /// Whether an argument of a template is a type, and not a number.
    static bool takesType(const clang::NamedDecl& generic, size_t index);

    /// Makes a type or functions from a template.
    CSymbol instantiate(const Module& where, const clang::NamedDecl& generic, const std::vector<GenericArgument>& arguments);

    /// Whether a header declares a function, or includes one that does.
    bool declares(const Module& header, const Function& function);

    /// Finds a type of the core. Only works while the program is checked.
    std::function<const Type*(std::string_view)> coreType;

protected:
    bool isCpp() const override { return true; }

    std::vector<const clang::NamedDecl*> declarationsOf(const Module& where, std::string_view name) override;
    std::vector<const clang::NamedDecl*> declarationsIn(const Module& where) override;
    std::optional<CSymbol> findDeclared(const Module& header, std::string_view name) override;
    const Type* map(clang::QualType type, std::string& problem) override;
    const Type* sizeType(clang::QualType type) override;
    StructInfo& structOf(const clang::RecordDecl& declaration) override;
    StructInfo& structBehind(const clang::RecordDecl& declaration) override;

private:
    /// What a function gives back, and how.
    enum class Giving
    {
        Nothing,
        Value,
        Address, ///< Of what a reference leads to.
        View, ///< The start and the length of values next to each other.
        Object, ///< Made in the memory that the caller has for it.
        Order, ///< Of two values, as a number of the enum `Order`.
    };

    struct Result
    {
        Giving how = Giving::Nothing;
        const Type* type = nullptr;
        std::string spelled{}; ///< In C++.
        bool isUnsafe = false;
    };

    struct Passed
    {
        const Type* type = nullptr;
        PassMode mode = PassMode::Read;
        std::string parameter{}; ///< Of the bridge.
        std::string argument{}; ///< What the bridge hands on.
        bool isUnsafe = false;
    };

    /// Everything that is needed to write the code of a bridge.
    struct Bridge
    {
        std::string name;
        std::string parameters{};
        std::string call{};
        Result result{};
        const Type* fallible = nullptr; ///< The result with its error, if there can be one.
        std::string setup{}; ///< Code in front of it.
    };

    /// A name in a class, and how the bridges for it look.
    struct Callee
    {
        const clang::FunctionDecl* function = nullptr;
        std::string_view name;
        StructInfo* owner = nullptr;
        bool isConstructor = false;
        bool isStatic = false;
        size_t skipped = 0; ///< Parameters at the start that stand for the object.
        /// Makes the call from the arguments.
        std::function<std::string(const std::vector<std::string>&)> write{};
    };

    /// Where the names of a namespace, class or enum are looked up.
    struct Scope
    {
        const Module* header = nullptr;
        clang::DeclContext* context = nullptr;
    };

    struct View
    {
        const Type* type = nullptr; ///< A slice.
        bool isText = false;
        bool isList = false;
        bool isOwner = false; ///< `std::string`, which has memory of its own.
    };

    std::map<const Module*, Scope> scopes;
    std::map<const StructInfo*, clang::FunctionDecl*> walks; ///< The function that gives the next element.
    std::map<std::pair<const Module*, const clang::DeclContext*>, Module*> scopeModules;
    std::deque<Module> modules;
    std::map<const StructInfo*, const clang::CXXRecordDecl*> classes;
    std::set<std::pair<const StructInfo*, std::string>> searched; ///< The names of methods that were looked for.
    std::set<const StructInfo*> constructed; ///< Classes with known constructors.
    std::map<const StructInfo*, std::optional<Headers::Items>> items;
    std::map<const clang::FunctionDecl*, std::vector<Function*>> made; ///< Free and static functions.
    std::map<const Function*, const clang::Decl*> origins;
    std::vector<Bridge> bridges;
    const Module* root = nullptr; ///< The header that is asked.

    clang::Sema& sema() { return compiler->getSema(); }

    clang::SourceLocation end();

    std::string spell(clang::QualType type, std::string name = "");
    static bool hasName(const std::string& spelled);
    std::string nameOf(const clang::CXXRecordDecl& record);
    std::string argumentsOf(llvm::ArrayRef<clang::TemplateArgument> arguments, bool isForCpp);

    void index() override;
    std::string_view addition() const override;

    Module* scopeModule(clang::DeclContext& context, const std::string& name);
    std::optional<CSymbol> lookUp(clang::DeclContext& context, const Module& header, std::string_view name);
    void addDeclaration(CSymbol& symbol, clang::NamedDecl& found, bool isHidden);
    CSymbol variable(const clang::VarDecl& variable);

    void fillClass(StructInfo& info, const clang::CXXRecordDecl& record);
    void addPublicFields(StructInfo& info, const clang::CXXRecordDecl& record, uint64_t start, std::vector<Field>& fields);
    bool mayHoldPointer(clang::QualType type, int depth = 0);
    /// Whether an object may share something with others that is not part of it, as far as its class tells.
    bool mayShare(clang::QualType type, std::set<const clang::Type*>& seen);
    static bool isInLibrary(const clang::Decl& declaration);
    bool isCopied(const clang::CXXRecordDecl& record);

    bool holds(const clang::CXXRecordDecl& whole, const clang::CXXRecordDecl& part, int depth = 0);
    /// Whether a value of a type has room for the address of what a reference leads to.
    bool canKeep(clang::QualType keeper, clang::QualType referred, std::set<const clang::Type*>& seen);
    /// Whether what a call gets by reference may be used after the call, as far as its declaration tells.
    bool mayKeep(const Callee& callee, size_t count, bool isReading, Giving giving);

    std::optional<View> viewOf(clang::QualType type);
    std::optional<Passed> pass(clang::QualType type, const std::string& name, bool takesText, std::string& problem);
    std::optional<Result> give(clang::QualType type, const StructInfo* owner, std::string& problem);

    /// A function as it is after everything about it was worked out. Null if it cannot be used.
    const clang::FunctionDecl* prepared(const clang::NamedDecl& declaration, std::string& problem);
    /// Adds a function, and shorter ones for the parameters that have a default.
    void addFunctions(const Callee& callee, std::vector<Function*>& functions, std::string& problem);
    Function* makeFunction(const Callee& callee, size_t count, std::string& problem);
    Function& newFunction(std::string_view name, StructInfo* owner, const clang::Decl* origin);
    void setResult(Function& function, Bridge& bridge, Result result, bool canThrow);
    static Local* thisOf(Program& program, const StructInfo& info, PassMode mode);
    static void keepOnce(std::vector<Function*>& functions);

    bool addNamed(StructInfo& info, const clang::CXXRecordDecl& record, std::string_view name, std::vector<Function*>& functions);
    void addExtra(StructInfo& info, const clang::CXXRecordDecl& record, std::string_view name, std::vector<Function*>& functions);
    void addWalk(StructInfo& info, const clang::CXXRecordDecl& record, bool isChanging, std::vector<Function*>& functions);
    void addOperators(StructInfo& info, const clang::CXXRecordDecl& record, std::string_view key, std::vector<Function*>& functions);
    void addBetweenEqualTypes(
        StructInfo& info, const clang::CXXRecordDecl& record, std::string_view key, std::vector<Function*>& functions);
    clang::QualType resultOf(clang::BinaryOperatorKind kind, clang::QualType type);
    Function& simpleMethod(StructInfo& info, std::string_view name, PassMode mode, const Result& result, std::string call, bool canThrow);
    std::string selfOf(const StructInfo& info, bool isConst);

    clang::QualType toCpp(const Type* type, std::string& problem);
    /// Whether an exception from there is an error here, because an import says `throws`.
    bool isThrowing(const clang::Decl& origin);
    bool throws(const clang::FunctionDecl& function);
    std::string write(const Bridge& bridge);
    std::string writeCatch();

    /// Reads nothing more, but gives templates that are made later a scope to be in.
    std::unique_ptr<clang::Parser> parser;

    /// `CppError`, once a function gives one.
    const Type* errorType = nullptr;
};

} // namespace tempra
