#pragma once

#include "c/Headers.h"
#include "comptime/Interpreter.h"
#include "semantic/Index.h"
#include "semantic/Ir.h"
#include "semantic/Layout.h"
#include "semantic/Module.h"

#include <bit>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace tempra
{

using llvm::APFloat;
using llvm::APInt;
using llvm::APSInt;

// Arithmetic on literals happens in this width, so it does not overflow for
// any value that a type can hold.
constexpr unsigned LiteralBits = 512;

constexpr uint64_t LargestArray = uint64_t{1} << 47;

/// A local, or something that is reached from one through fields and pointers.
struct PlacePath
{
    static constexpr uint64_t followed = UINT64_MAX; ///< Stands for `*`.

    const Local* root = nullptr;
    std::vector<uint64_t> steps; ///< Numbers of fields. The last one comes first.

    bool operator==(const PlacePath&) const = default;
};

class Checker
{

public:
    Checker(ModuleSet& set, Headers& headers, Program& program, Index* index)
        : set(set), headers(headers), program(program), types(program.types), noted(index)
    {
    }

    void run();

private:
    ModuleSet& set;
    Headers& headers;
    Program& program;
    TypeTable& types;
    Index* const noted; ///< Null unless an editor asks.

    /// What a name in the module stands for.
    /// A type or alias with parameters. Each set of arguments makes a new type.
    struct Template
    {
        const Node* node;
        Module* module;
        List<GenericParameter> parameters;
        std::map<std::string, const Type*> instances;
        bool hasIdentity = false;
    };

    std::deque<Template> templates;
    std::map<const Function*, std::map<std::string, Function*>> functionInstances;

    /// Where the program uses generic code for the first time with some arguments.
    struct FirstUse
    {
        Module* module = nullptr;
        SourceRange range;
    };

    /// By the type or function that was made for it.
    std::unordered_map<const void*, FirstUse> firstUses;
    std::set<const Function*> withIdentity;
    std::vector<std::pair<Module*, const Block*>> blocks; ///< Those outside of functions.
    std::deque<Function> comptimeBlocks;
    size_t errorsFound = 0; ///< Even those that are not shown.
    size_t unknownsFound = 0; ///< Expressions without a type in generic code.
    std::deque<Global> abstractGlobals; ///< With values that depend on a parameter.
    uint64_t unknownValues = 0; ///< How many value parameters have been given a number.
    std::map<std::pair<const TypeInfo*, const TypeInfo*>, MethodTable*> methodTables;

    struct Symbol
    {
        std::vector<Function*> functions{}; ///< More than one if they are overloaded.
        Global* global = nullptr;
        const Type* type = nullptr;
        const AliasDecl* alias = nullptr;
        struct Template* generic = nullptr; ///< A type with parameters.
        const Node* import = nullptr;
        Expr* value = nullptr; ///< A constant from a C header, or a variable of C++.
        bool isChangeable = false; ///< Whether that is a variable that every thread can change.
        const clang::NamedDecl* genericInCpp = nullptr;
        const Module* scope = nullptr; ///< A namespace, class or enum of C++, which has more names.
        std::string problem{}; ///< Why a name from a C header cannot be used.
        Access access = Access::File;
        SourceRange range{};
        bool isBusy = false;
        bool isUsed = false;
        /// For a name from `import module { Name };`, what it means there, and the module.
        Symbol* original = nullptr;
        Module* home = nullptr;
        const ImportDecl* source = nullptr;
    };

    using Symbols = std::map<std::string_view, Symbol>;
    std::map<const Module*, Symbols> symbolsOf;
    Module* module = nullptr; ///< Where the code being checked is.

    /// A variable that people have given a name.
    struct NamedLocal
    {
        const Local* local = nullptr;
        bool cleansUp = false;
    };

    std::map<std::pair<Module*, uint32_t>, NamedLocal> namedLocals; ///< By where the name begins.
    std::map<const void*, bool> cleaningTypes; ///< Whether something happens when a value of a struct or an enum ends.
    std::map<std::string_view, std::vector<Function*>> extensions; ///< The functions of all modules that can be called like methods.
    /// The modules with `unsafe import`, and the headers that they vouch for. Null stands
    /// for all modules, after a public import.
    std::set<std::pair<const Module*, const Module*>> vouchers;
    /// The functions and variables of such headers, with the modules that may use them.
    std::set<std::pair<const Module*, const void*>> vouchedFor;

    Symbols& symbols() { return symbolsOf[module]; }

    /// Finds what the names of `import module { Name };` stand for, when all modules are known.
    void linkNames();
    void linkName(Module& user, std::string_view name, Symbol& symbol);

    struct Loop
    {
        Stmt* stmt;
        std::string_view label;
        bool hasBreak = false;
        /// What was known at each `break`, reduced to what they agree on.
        std::vector<PlacePath> atBreak;
    };

    /// The state while checking one function.
    struct Body
    {
        Function* function = nullptr;
        std::vector<Local*> locals;
        std::vector<Loop> loops;
        /// Optional places that are known not to be null here.
        std::vector<PlacePath> present;
        bool isReachable = true;
        bool reportedUnreachable = false;
        bool inUnsafe = false;
        /// Whether a `comptime if` could not be decided, because the code is
        /// generic. Then it is not known what comes after it.
        bool isUncertain = false;
        /// Whether a `comptime if` is why this place is not reachable. Then what
        /// follows is left out.
        bool isCutOff = false;
        /// How many of `locals` belong to the function around code that runs while
        /// compiling. Only their constants can be used.
        size_t outerLocals = 0;
        /// Inside `defer`, the number of loops outside of it, or -1.
        int deferLoops = -1;
        /// Whether a type can be a value here.
        bool buildsType = false;
    };

    Body body;

    /// Moves to the place of a declaration, and back at the end of the scope.
    class Visit
    {
    public:
        Visit(Checker& checker, Module* module, TypeInfo* type, const GenericArguments* arguments = nullptr)
            : checker(checker), outerModule(std::exchange(checker.module, module)), outerType(std::exchange(checker.currentType, type)),
              outerArguments(std::exchange(checker.currentArguments, arguments)), outerBody(std::exchange(checker.body, Body{}))
        {
        }

        Visit(const Visit&) = delete;
        Visit& operator=(const Visit&) = delete;

        ~Visit()
        {
            checker.module = outerModule;
            checker.currentType = outerType;
            checker.currentArguments = outerArguments;
            checker.body = std::move(outerBody);
        }

    private:
        Checker& checker;
        Module* outerModule;
        TypeInfo* outerType;
        const GenericArguments* outerArguments;
        Body outerBody;
    };

    /// Tries something out, and forgets the errors at the end of the scope.
    class Quiet
    {
    public:
        explicit Quiet(Checker& checker) : checker(checker), errorsFound(checker.errorsFound), unknownsFound(checker.unknownsFound)
        {
            ++checker.quietDepth;
        }

        Quiet(const Quiet&) = delete;
        Quiet& operator=(const Quiet&) = delete;

        ~Quiet()
        {
            --checker.quietDepth;
            checker.errorsFound = errorsFound;
            checker.unknownsFound = unknownsFound;
        }

    private:
        Checker& checker;
        size_t errorsFound;
        size_t unknownsFound;
    };

    int quietDepth = 0;

    /// Checks something that everybody uses, so its errors must be seen.
    class Loud
    {
    public:
        explicit Loud(Checker& checker) : checker(checker), quietDepth(std::exchange(checker.quietDepth, 0)) {}

        Loud(const Loud&) = delete;
        Loud& operator=(const Loud&) = delete;

        ~Loud() { checker.quietDepth = quietDepth; }

    private:
        Checker& checker;
        int quietDepth;
    };

    /// Where a function was used first.
    struct UsePlace
    {
        Module* module = nullptr;
        SourceRange range;
        const Function* user = nullptr; ///< May be null.
    };

    std::unordered_map<const Function*, UsePlace> usePlaces;
    /// Where code outside of the library needed the function that is checked now.
    const UsePlace* outerUse() const;
    /// The name of a type where it is declared.
    static SourceRange placeOfType(const TypeInfo& info);

    /// What surrounds a short function.
    struct LambdaContext
    {
        TypeInfo* type = nullptr;
        std::vector<Local*> locals;
        std::vector<PlacePath> present;
        /// What it uses, and where it does so first.
        std::vector<std::pair<Local*, SourceRange>> captures;
    };

    std::map<const Function*, LambdaContext> lambdaContexts;
    std::unordered_map<const Node*, FunctionDecl*> lambdaDeclarations;

    /// The arguments of a call that were checked before it was known what the
    /// function wants. Null for those that need to know it.
    using Arguments = std::vector<Expr*>;

    struct PendingArray
    {
        const Type* type;
        SourceRange range;
        Module* module;
    };

    /// Array types met before all structs were known, whose size is still to be
    /// checked.
    std::vector<PendingArray> pendingArrays;
    bool structsDone = false;
    std::map<std::vector<const Type*>, const Type*> errorSets;
    /// How many bodies are being checked, each because the last one needs its errors.
    int bodyDepth = 0;
    std::map<std::string_view, const Function*> exported;
    TypeInfo* currentType = nullptr;
    /// The arguments of the generic function or alias around the code.
    const GenericArguments* currentArguments = nullptr;
    /// The expression that is being called, rather than used as a value.
    const Node* calledNode = nullptr;
    /// The place that is being replaced, rather than read.
    const Node* assignedNode = nullptr;

    // ---- helpers
    SourceRange rangeOf(const Node* node) const;

    SourceRange rangeOf(const Name& name) const { return module->tree.source.tokens[name.token].range; }

    template <typename... Parts>
    Report error(SourceRange range, std::format_string<Parts...> message, Parts&&... parts)
    {
        return errorWithHint(range, std::format(message, std::forward<Parts>(parts)...), {});
    }

    Report errorWithHint(SourceRange range, std::string message, std::string hint);
    /// The generic code being checked with real arguments, or an empty text.
    std::string instanceName() const;
    void unsupported(const Node* node, std::string_view what);

    static std::string quoted(const Type* type) { return std::format("'{}'", toString(type)); }

    Expr* make(ExprKind kind, const Type* type, SourceRange range);
    Expr* make(ExprKind kind, const Type* type, SourceRange range, Expr* a, Expr* b = nullptr);
    /// Stands for code that was already reported.
    Expr* errorExpr(SourceRange range);
    Expr* convert(Expr* value, Conversion conversion, const Type* type);
    Expr* integerExpr(APSInt value, const Type* type, SourceRange range);
    Expr* realExpr(APFloat value, const Type* type, SourceRange range);
    Expr* booleanExpr(bool value, SourceRange range);
    Stmt* makeStmt(StmtKind kind, SourceRange range);

    // ---- names for editors
    /// Where a name is declared in the file of a module. The name must be a part of its text.
    static SourceRange placeOf(std::string_view name, const Module* where);
    /// Notes what a name in the current module means.
    void noteUse(SourceRange range, Definition definition);
    void noteLocal(SourceRange range, const Local& local);
    Definition definitionOf(std::string_view name, const Symbol& symbol, Module* where);
    void noteSymbol(const Name& name, const Symbol& symbol, Module* where);
    void noteArgument(const Name& name, const GenericArgument& argument);
    Definition definitionOf(const Function& method);
    void noteMethod(const Name& name, const Function& method);
    static Definition definitionOf(const Field& field, const TypeInfo& info);
    void noteField(const Name& name, const Field& field, const TypeInfo& info, bool isShort = false);
    static Definition definitionOf(const Variant& variant);
    void noteVariant(const Name& name, const Variant& variant);
    /// The name of what comes with a variant.
    void noteData(SourceRange range, const Variant& variant, size_t index);
    void noteBuiltin(const Name& name, NameKind kind, const Type* type);
    /// The name of an argument stands for the parameter.
    void noteParameter(SourceRange range, const Function& function, size_t index);
    /// Whether this name is the one that the editor wants suggestions for, and
    /// has not got any.
    bool isSuggested(const Name& name) const;
    /// Everything that has a name here.
    void suggestNames(Suggestions::Place place, const Type* wanted);
    void suggestSymbols(Module& where, bool onlyPublic);
    void suggestMethods(const TypeInfo& info, bool wantsSelf);
    /// The functions that can be called on a value of this type as if they were methods.
    void suggestExtensions(const Type* type);
    /// Whether a value may be what the first parameter of such a function wants, judged by how that is written.
    bool mayStandFor(const Function& function, const Node* wanted, const Type* type);
    void suggestVariants(const Type* type);
    void suggestFields(const StructInfo& info, Suggestions::Place place);
    /// Suggests what may come after the dot.
    void suggestMembers(const MemberExpr& node);

    // ---- declarations
    void declare(const Name& name, Symbol symbol);
    static bool hasAttribute(const Modifiers& modifiers, std::string_view name);
    /// `known` has the attributes that mean something here.
    void checkModifiers(const Modifiers& modifiers, std::initializer_list<std::string_view> known = {});
    /// The text after `extern`. No other language has its rules here.
    void checkLanguage(uint32_t token);
    void declareItem(const Node* item, bool isExtern);
    /// A test is a function that returns `!void`, and whose name is a text.
    void declareTest(const TestDecl& test);
    void describeProject();
    /// `expect(a == b)` tells the library what both sides are, if that is false.
    Expr* checkExpect(const CallExpr& node);
    /// A text with only this value in it, or an empty one for null.
    Expr* formatOf(Expr* value, SourceRange range);

    // ---- generic code
    // Generic code is checked twice. The first time its parameters stand for
    // themselves, so mistakes in it are found even if nobody uses it, and it can
    // use only what the interfaces of a parameter promise. Then it is checked
    // again for each set of real arguments, which gives the code that runs.
    /// Reads the interfaces that all modules know.
    void loadCore();
    size_t declarationCount() const;
    static bool isAbstractArgument(const GenericArgument& argument);
    /// Whether a type depends on a parameter that is not filled in.
    static bool isAbstract(const Type* type);
    /// What a generic parameter stands for here, or null.
    const GenericArgument* findArgument(std::string_view name) const;
    static std::string toText(const GenericArgument& argument);
    static std::string argumentList(const GenericArguments& arguments);
    /// Tells sets of arguments apart. Types with the same name can differ.
    static std::string keyOf(const GenericArguments& arguments);
    /// Whether types are nested deeper than this, or have more parts than are left.
    static bool isLarge(const GenericArguments& arguments, int depth, int& parts);
    static bool isLarge(const Type* type, int depth, int& parts);
    /// Stops generic code that needs itself with ever larger arguments. They can
    /// double each time, as in `T(T)`, and then only their size tells soon enough.
    bool isDeep(const GenericArguments& arguments, SourceRange range, std::string_view name);

    template <typename Declaration>
    void declareTemplate(const Node* item, const Declaration& declaration)
    {
        Template& made = templates.emplace_back(Template{item, module, declaration.generics, {}, false});
        if (declaration.name)
        {
            declare(declaration.name, {.generic = &made, .access = declaration.modifiers.access});
        }
    }

    template <typename Declaration>
    void declareType(const Node* item, const Declaration& declaration)
    {
        if (!declaration.generics.empty())
        {
            declareTemplate(item, declaration);
        }
        else if (const Type* type = makeType(item, {}, false); declaration.name)
        {
            declare(declaration.name, {.type = type, .access = declaration.modifiers.access});
        }
    }

    /// Creates a type from its declaration in the current module.
    const Type* makeType(const Node* node, const GenericArguments& arguments, bool isIdentity);
    /// The type that a generic type or alias gives for some arguments.
    const Type* instantiate(Template& generic, List<Node*> nodes, SourceRange range);
    const Type* instantiate(Template& generic, const GenericArguments& arguments, bool isIdentity);
    static std::string_view nameOf(const Node* node);
    static std::string parameterNames(List<GenericParameter> parameters);
    /// Resolves written arguments. They are code of the current module, and the
    /// parameters belong to `owner`, or to a declaration in `home`.
    bool resolveArguments(List<GenericParameter> parameters, List<Node*> nodes, Module* home, TypeInfo* owner, std::string_view name,
        SourceRange range, GenericArguments& arguments);
    bool resolveArgument(const GenericParameter& parameter, const Node* node, Module* home, TypeInfo* owner, GenericArguments& arguments);
    /// Adds the argument behind those that are there, which the parameter has as its default.
    bool addDefault(const GenericParameter& parameter, Module* home, TypeInfo* owner, GenericArguments& arguments);

    struct PendingDefaults
    {
        List<GenericParameter> parameters;
        Module* module;
        TypeInfo* owner;
        GenericArguments arguments; ///< That stand for any others.
    };

    std::vector<PendingDefaults> pendingDefaults; ///< Those that are not checked yet.
    void checkDefaults(const PendingDefaults& pending);
    /// Checks the defaults in a declaration, as soon as all types are known.
    void noteDefaults(List<GenericParameter> parameters, TypeInfo* owner, const GenericArguments& arguments);
    std::set<const GenericParameter*> busyDefaults; ///< Those that are being found out.
    const Type* valueParameterType(const GenericParameter& parameter, Module* home, TypeInfo* owner, const GenericArguments& arguments);
    const Node* asExpression(const NamedType& named);
    /// Whether every type has the interfaces that its parameter asks for.
    bool checkBounds(
        List<GenericParameter> parameters, const GenericArguments& arguments, Module* home, TypeInfo* owner, SourceRange range);
    /// An interface after ':'. Null after an error.
    const Type* resolveBound(const Node* node);
    /// Arguments that stand for any others.
    GenericArguments abstractArguments(List<GenericParameter> parameters, TypeInfo* owner);
    /// Checks a generic type once with parameters that stand for themselves.
    void makeIdentity(Template& generic);
    /// The bounds of one parameter may name the others.
    void giveScope(const GenericArguments& arguments, const TypeInfo* owner);
    void makeIdentity(Function& generic);
    Function* instantiate(Function& generic, const GenericArguments& arguments);
    /// The function for written arguments, or null after an error.
    Function* withArguments(Function& function, List<Node*> nodes, SourceRange range);
    /// Works out the arguments of a generic function from a call. Returns null
    /// after an error.
    Function* inferArguments(Function& generic, const CallExpr& node, List<Node*> written, const Type* wanted, Arguments& given);
    void learnFromArguments(
        const Function& generic, const CallExpr& node, const Type* wanted, Arguments& given, GenericArguments& arguments);
    /// Whether a type is known, although not all arguments are.
    static bool isSettled(const Node* pattern, const GenericArguments& arguments);
    /// A type that has `Maker<int32>` tells what `R` is in `M : Maker<R>`.
    void learnFromBounds(const Function& generic, GenericArguments& arguments);
    /// Fills in arguments so that the type written as `pattern` becomes
    /// `actual`. What does not fit is reported later, when the call is checked.
    void unify(const Node* pattern, const Type* actual, GenericArguments& arguments);
    void unifyLength(const Node* pattern, const Type* actual, GenericArguments& arguments);
    static void unifyValue(const Node* pattern, const GenericArgument& known, GenericArguments& arguments);
    /// The generic type that a name in the current module stands for, or null.
    const Template* findTemplate(const NamedType& named);

    // ---- interfaces
    /// Finds out which interfaces a type declares, without looking at the rest
    /// of it.
    void resolveBases(TypeInfo& info);
    bool isCore(const TypeInfo& interface, std::string_view name) const;
    bool isMap(const Type* type) const;
    bool hasInterface(TypeInfo& info, std::string_view name);

    bool isOrdered(const Type* type) const
    {
        return type->isNumber() || type->is(TypeKind::Character) || (type->is(TypeKind::Slice) && type->element == types.char8);
    }

    // A parameter of generic code counts as a number if it says so.
    bool isNumeric(const Type* type);
    bool isIntegral(const Type* type);
    bool isReal(const Type* type);
    bool implements(const Type* type, const TypeInfo& interface);
    /// Whether a pointer to a value of the type can become one to the interface.
    bool hasMethodsOf(const Type* type, const TypeInfo& interface);
    /// Whether a type is `Owned`, which is the interface here.
    bool isIndependent(const Type* type, const TypeInfo& interface);
    /// Whether the declaration of the type names the interface.
    bool declares(const Type* type, const TypeInfo& interface);
    /// Whether a value may exist twice. That is not known of a parameter that
    /// does not say so.
    bool isCopyable(const Type* type);
    bool isCopyable(const Type* type, std::set<const Type*>& visited);
    /// Whether a value may have pointers into something that belongs to others.
    bool holdsBorrow(const Type* type);
    bool holdsBorrow(const Type* type, std::set<const Type*>& visited);
    /// The methods that an interface asks of `owner`, so with `Self` as that type.
    std::vector<Function*> requirementsOf(InterfaceInfo& interface, TypeInfo& owner);
    void resolveInterface(InterfaceInfo& info);
    void resolveParameter(ParameterInfo& info);
    void addRequirements(InterfaceInfo& interface, TypeInfo& owner, std::vector<Function*>* slots);
    /// Reports the methods that a type lacks for the interfaces it declares.
    void checkConformance(TypeInfo& info);
    /// The signature that a method must have, for a hint.
    static std::string describe(const Function& function);
    static std::string signatureOf(const Function& function);
    /// Whether a method can stand in for another one that callers know, apart
    /// from the types of its parameters.
    static bool keepsPromises(const Function& method, const Function& wanted);
    /// Gives a type the methods that its interfaces already have a body for.
    void addDefaults(TypeInfo& info);
    /// The code of a function. For `clone`, and for `format` of an enum, the compiler writes it.
    const Node* writtenBody(const Function& function);
    template <typename Code>
    Node* writtenFormat(const Code& code, const Variant& variant, const std::vector<Binding>& values);
    bool declaresCloneable(const Type* type);
    /// Reports why `clone` cannot be written for a type.
    bool checkCloneable(const TypeInfo& info, SourceRange range);
    /// What is wrong with a part of such a type, or nothing.
    std::string whyNotCloned(const Type* type, std::set<const Type*>& visited);
    /// The method of a type or its base classes that fits an interface. If none
    /// fits, the one that is closest. Null if there is none with the name.
    Function* findImplementation(const TypeInfo& info, const Function& wanted);
    Function* findForTable(const Type* type, const Function& slot);
    /// Handles `unsafe` before an interface of a type.
    void noteVouched(TypeInfo& info, TypeInfo& interface, const NamedType& node);
    void setBase(StructInfo& info, StructInfo& base, const Node* node);
    /// Why a method cannot be called when only the interface is known, or an
    /// empty text.
    static std::string_view whyStatic(const Function& function);
    static bool mentionsSelf(const Node* node);
    const MethodTable* tableOf(const Type* type, const Type* interface);
    Function* declareFunction(const FunctionDecl& declaration, TypeInfo* owner, bool isExtern);

    // ---- types
    const Type* resolveType(const Node* node);
    /// An owned pointer that is written as the type of a parameter is always
    /// taken over.
    static PassMode modeOf(PassMode written, const Node* type);
    const Type* resolveErrorType(const Node* node);
    /// Resolves a type that must have values, so not `void` or `never`.
    const Type* resolveValueType(const Node* node, std::string_view use);

    /// Whether something of C needs no `unsafe` here.
    bool isVouchedFor(const void* symbol) const { return vouchedFor.contains({module, symbol}); }

    /// The same for a function, which in C++ belongs to a type and not only to a header.
    bool isVouchedFor(const Function& function);

    bool isOpaque(const Type* type);
    /// An object of C++ in place of a pointer to it, because it takes part in expressions like
    /// a value. Other values stay as they are.
    Expr* objectOf(Expr* value);
    /// Whether a value is a text of C++, such as `std::string`.
    bool isCppText(Expr* value);

    const Type* targetOf(const AliasDecl& alias);
    Expr* typeExpr(const Type* type, SourceRange range);
    /// `struct { ... }` as a value.
    Expr* checkStructType(const StructExpr& node);
    void resolveAlias(std::string_view name, Symbol& symbol);

    // ---- other modules
    /// The module that an import in the current one stands for. Null if the
    /// import failed, which was reported then.
    Module* follow(Symbol& symbol);
    /// Finds a public name of another module, or reports that there is none.
    Symbol* findIn(Module& other, const Name& name);
    /// The same, but returns null without a report.
    Symbol* lookIn(Module& other, std::string_view name);
    /// What a template of C++ gives with these arguments.
    Symbol* instantiateCpp(Symbol& generic, const Name& name, Module* where, List<Node*> arguments);
    static Symbol symbolFor(CSymbol found);

    /// What an expression such as `user` or `app.user` says about modules.
    struct ModulePath
    {
        bool isModule = false;
        Module* module = nullptr; ///< Null after an error.
    };

    /// `wanted` is the name that is looked for in the module.
    ModulePath asModule(const Node* node, std::string_view wanted = {});
    /// Whether `name.member` means a type of an imported module, although a variable or a
    /// member has the name of the module too, as in `Look look = look.Look(1);`.
    bool meansModule(std::string_view name, std::string_view member);

    /// Something that `node` names in another module.
    struct Outside
    {
        bool isOutside = false; ///< Whether it names anything there.
        Symbol* symbol = nullptr; ///< Null after an error.
        Module* module = nullptr;
    };

    Outside asOutside(const Node* node);
    const Type* typeOf(Symbol& symbol, const Name& name, Module* where, List<Node*> arguments = {});
    /// `module.Type`
    const Type* resolvePath(const NamedType& named);
    /// Whether an interface of the type asks for this method, so everybody may call it.
    bool isPromised(const TypeInfo& info, std::string_view name);
    /// Whether code in the current module may use a name of another one.
    bool isVisible(Access access, const Module& where) const;
    void reportHidden(Access access, const Name& name, const std::string& where);
    /// Reports the use of a field or method where it is hidden.
    void checkAccess(Access access, const TypeInfo& info, const Name& name);
    /// Whether a class is another one or has it as a base class.
    bool derivesFrom(const Type* type, const Type* base);
    /// `vector<T, n>`
    const Type* resolveVector(const NamedType& named);
    const Type* resolveNamed(const NamedType& named);
    /// Helps people who come from C and similar languages.
    /// What helps if a type, a value or a member does not exist: a similar name, or what
    /// stands here for the name in another language.
    std::string suggestType(std::string_view name);
    std::string meantName(std::string_view name);
    std::string meantMember(const Type* type, std::string_view name);
    static std::string meantField(const Type* type, std::string_view name);
    static std::string meantVariant(const EnumInfo& info, std::string_view name);
    static std::string meantOf(std::string_view name, const std::set<std::string_view>& names);
    static std::string nearestOf(std::string_view name, const std::set<std::string_view>& names);
    /// The names behind a '.' after a value of a type.
    void addMembers(const Type* type, std::set<std::string_view>& names);
    /// Code as it can stand in a message, or "..." if it is long.
    std::string shown(SourceRange range) const;
    /// Remembers who asks for generic code with arguments. `made` is what stands for it then.
    void noteUse(const void* made, SourceRange range);
    /// Who asked for the generic code that is checked now. Null if there is none.
    const FirstUse* currentUse() const;

    static bool isOfLibrary(const Module& where) { return where.isLibrary || where.name == "core"; }

    /// Adds a place in the program to an error, unless it is in the library or in a header.
    Report pointTo(Report report, const Module* where, SourceRange range, std::string text);
    Report pointTo(Report report, const Function& function, std::string text);
    /// Keeps every size and offset inside what LLVM and the target can count.
    bool checkArraySize(const Type* type, SourceRange range);
    Expr* lengthOf(const Type* array, SourceRange range);
    std::optional<uint64_t> arrayLength(const Node* node);
    void declareMethod(const FunctionDecl& declaration, TypeInfo& info);
    /// What declares the methods of a type, or null if it has none.
    TypeInfo* infoOf(const Type* type);
    void resolveEnum(EnumInfo& info);
    void declareVariant(
        const VariantDecl& declaration, EnumInfo& info, const Type* named, std::vector<Variant>& variants, std::vector<APSInt>& values);
    /// Chooses how the variants are told apart in memory.
    void finishEnum(EnumInfo& info, std::vector<Variant>& variants, std::vector<APSInt>& values, const Type* named);
    /// One type for all errors of several enums.
    const Type* errorSet(std::vector<const Type*> members);
    /// The enums that an error type stands for.
    static std::vector<const Type*> membersOf(const Type* failure);
    void resolveStruct(StructInfo& info);
    /// What '@align' says, or 1.
    uint64_t wantedAlignment(const Modifiers& modifiers);
    /// Makes sure that the size of a struct used by value is known, or reports
    /// that it cannot be.
    /// Makes a raw function, or a type that may hold one, into one that Windows calls.
    const Type* calledByWindows(const Type* type);
    bool isFinite(const Type* type, const Node* node);
    void checkFieldDefaults(StructInfo& info);
    void resolveSignature(Function& function);
    void resolveResult(Function& function);
    void declareThis(Function& function);
    void declareParameter(Function& function, const Parameter& parameter);
    /// Finds out into what the result of a function may point.
    void findSources(Function& function);
    /// Whether the type of a result says itself that it points into something.
    bool writesReference(const Node* node);
    void checkField(const StructInfo& info, const FieldDecl& declaration, Field& field);
    /// Gives the virtual methods of a class their places in its table.
    void checkSlots(StructInfo& info);
    void giveSlot(StructInfo& info, Function& method);

    /// `@section` and `@name` of a function or a global.
    template <typename Item>
    void applyPlaces(const Modifiers& modifiers, Item& item)
    {
        for (const Attribute& attribute : modifiers.attributes)
        {
            const std::string_view name = attribute.name.text;
            if (name != "@section" && name != "@name")
            {
                continue;
            }
            const Expr* value = attribute.arguments.size() == 1 ? checkConstant(attribute.arguments[0], types.text, "this name") : nullptr;
            if (value == nullptr || (value->kind == ExprKind::String && value->text.empty()))
            {
                error(rangeOf(attribute.name), "'{}' needs a name, as in '{}(\"{}\")'", name, name,
                    name == "@name" ? "_start" : ".text.boot");
            }
            else if (value->kind != ExprKind::String)
            {
                continue; // Reported already.
            }
            else if (name == "@section" && program.target.operatingSystem == "MacOs" && !value->text.contains(','))
            {
                error(rangeOf(attribute.name),
                    "a section of macOS needs two names, separated by a comma, as in '@section(\"__TEXT,__fast\")'");
            }
            else if (name == "@section")
            {
                item.section = value->text;
            }
            else if (!item.isExtern && !item.isExported)
            {
                errorWithHint(rangeOf(attribute.name), "'@name' is only for functions and variables that C can see",
                    "write 'extern \"C\"' in front of the declaration");
            }
            else
            {
                item.linkName = value->text;
            }
        }
    }

    /// A function that runs when a check fails.
    void checkTrapHandler(Function& function);
    void checkExternSignature(Function& function);
    bool isPlainEnum(const Type* type);
    void resolveGlobal(Global& global);
    /// Whether a name stands before a dot anywhere, also in code for other systems that was left out.
    static bool isMentioned(const Module& module, std::string_view name);
    /// Whether somebody here can change the file, so that warnings about it help.
    bool isWatched(const Module& item) const;
    /// Whether a variable of this type may be there only for what happens at its end.
    bool cleansUp(const Type* type);
    /// Whether the name at a token only gets a value.
    static bool isAssigned(std::span<const Token> tokens, size_t index);
    void reportUnusedImports();
    void reportUnusedLocals();
    void reportUnusedParameters();
    void reportUnusedNames();
    void reportWarnings();
    /// Whether overloads differ in what they take.
    void checkOverloads();
    void checkOverloads(const std::vector<Function*>& functions);
    void checkMain();

    // ---- constants
    static bool isConstant(const Expr* expr);
    /// Whether the address of a place is known before the program runs.
    static bool isConstantPlace(const Expr* expr);
    /// Whether a value depends on a parameter of the generic code around it.
    static bool hasUnknown(const Expr* expr);
    static bool isZero(const Expr* expr);
    /// Whether a constant would take more than 16 MiB of the program.
    bool isHugeConstant(const Expr* expr);
    /// Checks a value that must be known while compiling. `wanted` may be null.
    /// With `mayOwn`, the value never ends, so it may own memory.
    Expr* checkConstant(const Node* node, const Type* wanted, std::string_view what, bool mayOwn = false);
    /// Code that runs while compiling stands outside of the function around it,
    /// but it can use constants from there.
    Body enterComptime();
    Expr* computeConstant(Expr* value, const Node* node, std::string_view what, bool mayOwn = false);
    /// Reports why code could not run while compiling.
    bool isGood(const Evaluation& result, SourceRange range, std::string_view what);
    ComptimeSetup& setUpComptime();
    bool prepareToRun(Function& function);
    /// `comptime { ... }`
    void runBlock(const Block& block);
    /// Gives a constant a place, so its address can be taken.
    Global* makeGlobal(std::string_view name, Expr* value);

    // ---- scopes and flow
    using Facts = std::vector<PlacePath>;
    /// Null if what is there could change without a trace.
    static std::optional<PlacePath> pathOf(const Expr* place);
    /// Drops what is known about a place and what is in it, because it may change.
    /// With `isInside`, only what is in the value can change, and not whether there is one.
    void forget(const Expr* place, bool isInside = false);
    /// The same for everything that some code may change.
    void forgetChanged(const Node* node);
    static Facts unite(Facts a, const Facts& b);
    static Facts common(const Facts& a, const Facts& b);

    struct ConditionFacts
    {
        Facts whenTrue;
        Facts whenFalse;
    };

    static ConditionFacts factsOf(const Expr* condition);
    /// What holds after two branches, given how each of them ended.
    void joinBranches(bool firstReachable, const Facts& first);
    Local* findLocal(std::string_view name) const;
    Local* declareLocal(const Name& name, const Type* type, bool isMutable);

    // ---- bodies
    /// The first statement that is not just assembly, or null.
    static const Stmt* findOther(const Stmt* stmt);
    void checkBody(Function& function);
    const Type* typeOf(const Function& function);
    /// `=> value`
    Stmt* checkShortBody(Function& function, const Node* node);
    /// `: base(...)` and `: this(...)`
    void checkDelegation(Function& function);
    Stmt* checkBlock(const Block& block);
    /// Returns null for a statement that is not usable because of an error.
    Stmt* checkStatement(const Node* node);
    Stmt* checkDiscard(SourceRange range);
    Stmt* checkComptime(const ComptimeStmt& node);
    /// Repeats the body for each element. The element is a constant, so the
    /// body can do something else for each, even with other types.
    Stmt* checkComptimeFor(const ForStmt& node);
    void declareConstant(const Name& name, Expr* value);
    /// Finds out what a compile-time loop goes over. Returns false if that is
    /// not known, because of an error or because the code is generic.
    bool listElements(const ForStmt& node, std::vector<Expr*>& elements);

    // ---- reflection
    std::vector<const Type*> reflected; ///< The structs that a FieldInfo can belong to.
    std::map<const Type*, Global*> infos;
    std::unordered_map<const Type*, bool> copyable;
    /// One of the names that need no import, or null.
    Symbol* coreSymbol(std::string_view name);
    /// Where that symbol is.
    Module* coreModuleOf(std::string_view name);

    const Type* coreType(std::string_view name) { return symbolsOf[&set.core].at(name).type; }

    Function* coreFunction(std::string_view name) { return symbolsOf[&set.core].at(name).functions[0]; }

    Expr* numberExpr(uint64_t value, const Type* type) { return typedInteger(APSInt(APInt(64, value), true), type, {}); }

    Expr* structExpr(const Type* type, const std::vector<Expr*>& items);
    /// A slice of constants that stay in the program.
    Expr* listExpr(const Type* element, const std::vector<Expr*>& items);
    /// `typeInfo<T>()`
    Expr* describeType(const Type* type, SourceRange range);
    /// The place of a kind in the enum of `core.tempra`.
    static uint64_t kindOf(const Type* type);
    /// The struct and the field that a constant of type FieldInfo describes.
    /// The struct is null after an error, or if they are not known.
    std::pair<const Type*, size_t> describedField(const Local* local, SourceRange range);
    /// The local constant with this name, if it is a FieldInfo.
    const Local* findFieldInfo(std::string_view name);
    /// `field.of(pointer)`
    Expr* checkFieldOf(const CallExpr& node, const Local* local);
    /// `field.getDefault()`
    Expr* checkFieldDefault(const CallExpr& node, const Local* local);
    /// Only the branch that is taken is checked, so the other one may use what
    /// does not exist on this system or for this type.
    Stmt* checkComptimeIf(const IfStmt& first);
    Stmt* checkLocal(const LocalStmt& node);
    /// `val (x, y) = point;`
    Stmt* checkTakeApart(const TakeApartStmt& node);
    /// `val .Circle(r) = shape else return;`
    Stmt* checkUnpack(const UnpackStmt& node);
    /// The same loop with one name for each element, which its body takes apart.
    const ForStmt& withOneName(const ForStmt& node);
    Stmt* checkAssign(const AssignStmt& node);
    /// The text of a string token.
    std::string_view textOf(uint32_t token);
    /// `asm("code") { in("reg") value, ... }`
    Stmt* checkAssembly(const AsmStmt& node);
    /// Whether every `{0}` stands for an operand.
    bool checkAssemblyText(const Stmt& stmt, SourceRange range);
    Stmt* checkCallStatement(const CallStmt& node);
    Expr* checkCondition(const Node* node);
    Stmt* checkIf(const IfStmt& first);
    void checkLabel(const Name& label);
    Stmt* checkWhile(const WhileStmt& node);
    Stmt* checkFor(const ForStmt& node);
    const Type* checkRange(const ForStmt& node, Stmt& stmt);
    /// How far a loop goes in each round, or null if it is always 1.
    Expr* checkStep(const ForStmt& node, const Type* type);
    /// Reports that something can only be read from its start to its end.
    void requireForward(const ForStmt& node, const Expr* sequence);
    /// Whether the type declares 'Iterable', or is a pointer to one that does.
    bool givesItems(const Type* type);
    /// A local that the code cannot name.
    Stmt* declareHidden(Expr* value, bool isMutable, const Name& place);
    Expr* localValue(Local* local, SourceRange range);
    /// 'for (item in iterator) { ... }' is
    /// '{ var it = iterator; while (true) { val next = it.next(); if (next == null) { break; } ... } }'.
    Stmt* checkIteration(const ForStmt& node, Expr* sequence);
    /// A loop over a class of C++ that has `begin` and `end`. Null for everything else.
    Stmt* checkWalk(const ForStmt& node, Expr* sequence);
    /// A loop over the keys and values of a map. Null if this is none.
    Stmt* checkPairs(const ForStmt& node, Expr* sequence);
    /// A loop over a range, or over a slice. `keys` is the slice with the keys of a map, or null.
    Stmt* checkElements(const ForStmt& node, Expr* sequence, Expr* keys);
    const Type* checkSequence(const ForStmt& node, Stmt& stmt, Expr* sequence);
    Stmt* checkJump(const JumpExpr& node);
    Stmt* checkReturn(const JumpExpr& node);
    Stmt* returnValue(Expr* value, SourceRange range);
    Stmt* returnFirst(const JumpExpr& node, SourceRange range);
    /// Whether this place may leave the function with an error.
    bool canFail(SourceRange range, std::string_view word);
    /// Converts an error to the error type of the function, or notes that the
    /// function can fail with it. Returns false after reporting that it may not.
    bool passError(const Type* failure, SourceRange range);
    Stmt* checkFail(const JumpExpr& node);
    Stmt* checkLoopJump(const JumpExpr& node);

    // ---- conversions
    /// Gives a literal its type if nothing else decides it.
    Expr* settle(Expr* value);

    static APSInt widened(const APSInt& value) { return APSInt(value.extend(std::max(LiteralBits, value.getBitWidth() + 1)), false); }

    /// `value` must have the width of a literal.
    static bool fits(const APSInt& value, const Type* type);
    Expr* typedInteger(const APSInt& value, const Type* type, SourceRange range);
    /// The lexer has checked the form of the digits.
    static APFloat parseReal(const std::string& digits, const llvm::fltSemantics& semantics);
    Expr* coerceLiteral(Expr* value, const Type* type);
    static bool widens(const Type* from, const Type* to);
    /// Whether a pointer or slice becomes the other type by promising less.
    static bool relaxes(const Type* from, const Type* to);
    /// Converts to a type where that needs no cast. Returns null if it does.
    Expr* tryCoerce(Expr* value, const Type* type);
    Expr* relax(Expr* value, const Type* type);
    /// A pointer to an object as one to its base class or an interface, or null.
    Expr* upcast(Expr* value, const Type* type);
    /// Between `str`, `string` and literals.
    Expr* coerceText(Expr* value, const Type* type);
    Expr* coerce(Expr* value, const Type* type);
    static std::string describeLiteral(const Expr* value);
    /// What a message calls a value: its type, or the kind of its literal.
    static std::string describe(const Expr* value);
    bool isText(const Type* type);
    /// What to write instead of an operator that a type does not have. `right` is null if the
    /// operator has only one side.
    void explainOperator(Report report, std::string_view sign, const Expr* left, const Expr* right);
    bool castable(const Type* from, const Type* to);
    /// Brings two operands to one type, or reports that this is impossible.
    bool unify(Expr*& left, Expr*& right);
    Expr* asReal(Expr* integer);

    // ---- places
    static bool isPlace(const Expr* expr);

    /// Whether this is the value in an optional, after a test showed that there is one.
    static bool isNarrowed(const Expr* expr);
    /// Whether a place is in a packed struct whose layout is not known yet.
    static bool isInPacked(const Expr* place);
    /// The alignment that a place is sure to have.
    uint64_t alignmentOf(const Expr* place);
    bool isAlignedPlace(const Expr* place);
    /// Reports a pointer into a packed struct. All pointers are aligned.
    bool requireAligned(const Expr* place);
    /// Reports a known number that a bit-field cannot hold. The program checks
    /// all others when it runs.
    bool checkBits(const Field& field, const Expr* value);
    /// Why a place cannot be changed, or an empty string if it can.
    std::string whyImmutable(const Expr* place);
    /// Whether nobody else can use what a pointer in this place points to.
    static bool isExclusive(const Expr* place);
    /// Uses the operators that give a pointer for changes.
    void makeChangeable(Expr* place);
    /// The method with 'var' that belongs to the one that only reads and is called here, if any.
    Function* changerFor(const Expr* call);
    /// What cannot be changed through such a call, because it is immutable itself.
    const Expr* ownerBehind(const Expr* call);
    /// Makes the result of `view()` one through which items can change.
    bool requireChangeableView(Expr* view);
    bool requireMutable(Expr* place, std::string_view action);
    /// Checks an expression whose address or declared type matters.
    Expr* checkPlace(const Node* node);

    // ---- expressions
    /// Checks an expression. `wanted` is the type the surrounding code would
    /// like, or null. It only helps to give literals a type: the result may
    /// have another type, and the caller must still call coerce.
    Expr* checkValue(const Node* node, const Type* wanted);
    Expr* checkExpr(const Node* node, const Type* wanted);
    /// The type whose generic parameters are known inside of a function.
    TypeInfo* typeAround(const Function& function) const;
    std::string described(const Function& function) const;
    /// Makes what is around an inline function known inside of it.
    void enterLambdaContext(const Function& function);
    /// `(a, b) => ...` as a value. `parameters` has the types that are known,
    /// and may be empty. `result` may be null.
    Expr* checkLambda(const LambdaExpr& node, const std::vector<const Type*>& parameters, const Type* result, List<PassMode> modes = {});
    /// The same where a type is wanted, which may be null.
    Expr* checkLambda(const LambdaExpr& node, const Type* wanted);
    bool declareLambda(Function& function, const LambdaExpr& node, const std::vector<const Type*>& parameters, List<PassMode> modes);
    /// `new T(...)`, `new [...]` and the same with `new?`.
    Expr* checkNew(const NewExpr& node, const Type* wanted);
    /// What `new .(1)` makes where a type is wanted. Null if nothing is wanted, and an error if that is no pointer to it.
    const Type* newType(const NewExpr& node, const Type* wanted);
    /// Whether a name without anything before it is a field or method of the
    /// type around the code.
    bool isMember(std::string_view name);
    /// Whether a name alone means anything here.
    bool isKnownName(std::string_view name);
    /// `this`, or a base class of it.
    Expr* thisValue(SourceRange range, bool isBase = false);
    /// `.Name` or `.Name(...)` as a value of an enum. `type` may be null.
    Expr* checkVariant(const Name& name, const Type* type, const CallExpr* call, SourceRange range);
    /// The place of a variant in an enum, or -1 after reporting an error.
    int findVariant(const EnumInfo& info, const Name& name);
    Expr* checkTry(const UnaryExpr& node, const Type* wanted);
    Expr* checkCatch(const CatchExpr& node, const Type* wanted);

    // ---- switch
    /// Keeps track of the numbers that earlier cases match.
    class Coverage
    {
    public:
        /// Returns false if all of them were matched before.
        bool add(const APSInt& low, const APSInt& high)
        {
            if (isCovered(low, high))
            {
                return false;
            }
            APSInt first = low;
            APSInt last = high;
            // Joins every range that overlaps or touches the new one.
            std::erase_if(ranges,
                [&](const std::pair<APSInt, APSInt>& range)
                {
                    if (range.first > next(last) || first > next(range.second))
                    {
                        return false;
                    }
                    first = std::min(first, range.first);
                    last = std::max(last, range.second);
                    return true;
                });
            ranges.emplace_back(first, last);
            return true;
        }

        bool isCovered(const APSInt& low, const APSInt& high) const
        {
            return std::ranges::any_of(ranges, [&](const auto& range) { return range.first <= low && high <= range.second; });
        }

    private:
        std::vector<std::pair<APSInt, APSInt>> ranges;

        static APSInt next(APSInt value) { return ++value; }
    };

    struct SwitchState
    {
        const Type* type; ///< Of the subject.
        Coverage coverage;
        std::vector<std::string_view> texts;
        std::vector<bool> variants; ///< Those that the cases up to now take in any form.
        std::vector<std::pair<size_t, const Pattern*>> narrow; ///< Cases that take a variant only with some data.
        std::vector<size_t> guarded; ///< Variants with a case that has a condition.
        bool isGuarded = false; ///< Whether the case that is being checked has a condition.
        bool hasElse = false;
        bool isBroken = false; ///< Whether a case has an error, so that nobody knows which values are left.
        bool isTaken = false; ///< Whether the names in the cases own what they stand for.
    };

    Expr* checkSwitch(const SwitchExpr& node, const Type* wanted, bool isStatement);
    /// The value that a `switch` or an `is` looks at.
    Expr* checkSubject(const Node* node, bool isTaken, bool pointsIntoIt);

    /// `shape is .Circle(radius)`. With `isUnpacked`, it comes from `val .Circle(radius) = shape`.
    Expr* checkIs(const IsExpr& node, bool isUnpacked = false);
    /// `val found = find(x)` in a condition.
    Expr* checkNamedValue(const NamedValue& node);
    /// `c in 'a'..='z'`
    Expr* checkInRange(const InRange& node);
    /// Lets the names count that `is` declares in a condition: in what follows after `&&`, and until
    /// the caller ends their scope.
    void allowNames(const Node* condition);
    std::set<const Node*> namingConditions; ///< Where names may be declared.

    static APSInt literal(uint64_t value) { return APSInt(APInt(LiteralBits, value), false); }

    SwitchBranch checkArm(const SwitchArm& arm, SwitchState& state, Expr* subject, const Type* wanted, bool isStatement);
    SourceRange patternRange(const Pattern& pattern, const SwitchArm& arm) const;
    void checkPattern(const Pattern& pattern, const SwitchArm& arm, SwitchState& state, Expr* subject, std::vector<SwitchCase>& cases,
        std::vector<SwitchBinding>& bindings);
    void addVariant(size_t index, SourceRange range, SwitchState& state, std::vector<SwitchCase>& cases, const Pattern* narrow);

    /// The enum that a pattern looks at.
    struct PatternPlace
    {
        const Type* type;
        uint32_t part = 0; ///< As in SwitchBinding.
        bool isBorrowed = false; ///< Whether a pointer leads there that does not own it.
        bool isReadOnly = false; ///< Whether such a pointer can only read.
    };

    /// Declares the names that a case gives to the data of a variant, and looks into it with the
    /// patterns inside.
    void bindData(const Pattern& pattern, int index, SwitchState& state, Expr* subject, const PatternPlace& place,
        std::vector<SwitchPart>& parts, std::vector<SwitchBinding>& bindings);
    void checkInner(const Pattern& pattern, const Type* type, SwitchPart part, SwitchState& state, Expr* subject, const PatternPlace& place,
        std::vector<SwitchPart>& parts, std::vector<SwitchBinding>& bindings);
    /// Checks the condition of a case, with names for the data that can only read it.
    void checkGuard(const SwitchArm& arm, SwitchBranch& branch, size_t scope);

    /// What each part of some data has to be. Null stands for anything.
    using PatternRow = std::vector<const Pattern*>;
    /// Whether there is data that a row takes and none of the others. Also true if that would take
    /// too long to find out.
    static bool isUseful(
        const std::vector<const Type*>& columns, const std::vector<PatternRow>& others, const PatternRow& row, int64_t& budget);
    /// The same for data of one variant, after the cases up to now.
    static bool isUseful(const SwitchState& state, size_t index, const Pattern* pattern);
    /// The simplest value of a type, as it can be written.
    std::string emptyValue(const Type* type);
    void checkCoverage(const SwitchState& state, SourceRange range);
    /// Gives all arms that have a value one type.
    const Type* joinArms(List<SwitchBranch> branches, const Type* wanted, SourceRange range);
    Expr* checkLiteral(const LiteralExpr& node);
    /// Replaces the escapes of a literal. The lexer has checked that they are valid.
    static std::string unescape(std::string_view text);
    static void appendUtf8(std::string& out, uint32_t code);

    // ---- text with values
    static bool isText(const LiteralExpr& node);

    /// What stands between the braces of a text, or the text between them.
    struct TextPiece
    {
        std::string text{};
        const Node* value = nullptr;
        SourceRange range{}; ///< With the braces.
        uint64_t alignment = 0; ///< In the order of the enum of `core.tempra`.
        uint64_t notation = 0;
        uint32_t width = 0;
        int32_t precision = -1;
        std::string label{}; ///< `count = ` for `{count=}`.
    };

    struct TextPieces
    {
        std::vector<TextPiece> all;
        bool isBroken = false;
    };

    std::unordered_map<const Node*, TextPieces> textPieces;
    /// Reads a text with values. The same one may be checked several times.
    const TextPieces& piecesOf(const LiteralExpr& node);

    /// Reads '{value:options}' and returns where the text goes on.
    template <typename Fail>
    uint32_t readValue(uint32_t begin, uint32_t end, TextPieces& pieces, const Fail& fail)
    {
        Diagnostics& diagnostics = module->diagnostics;
        std::vector<Token>& tokens = module->tree.source.tokens;
        const auto first = static_cast<uint32_t>(tokens.size());
        const size_t errorCount = diagnostics.count();
        const auto failedBefore = [&]
        {
            if (diagnostics.count() == errorCount)
            {
                return false;
            }
            ++errorsFound;
            return pieces.isBroken = true;
        };
        uint32_t at = lexInText(*module->file, diagnostics, begin + 1, end, tokens);
        if (failedBefore())
        {
            return end;
        }
        if (at == end)
        {
            fail({begin, begin + 1}, "this '{' has no matching '}'", "add a '}' after the value, or write '{{' for a brace in the text");
            return end;
        }
        if (tokens[first].range.begin == at)
        {
            fail({begin, at + 1}, "there is no value in these braces",
                "write the value between them, as in \"{count}\", or '{{' for a brace in the text");
            return end;
        }
        TextPiece piece{.value = parseInText(*module->file, diagnostics, module->tree, first)};
        if (failedBefore())
        {
            return end;
        }
        const std::string_view source = module->file->text();
        // The last tokens are the '=', what follows it, and the end.
        if (const size_t sign = tokens.size() - 3; sign > first && tokens[sign].kind == TokenKind::Assign)
        {
            piece.label =
                std::string(source.substr(tokens[first].range.begin, tokens[sign - 1].range.end - tokens[first].range.begin)) + " = ";
        }
        if (source[at] == ':')
        {
            const uint32_t options = ++at;
            const auto isAt = [&](std::string_view letters) { return at < end && letters.contains(source[at]); };
            const auto number = [&]
            {
                uint32_t value = 0;
                for (; isAt("0123456789"); ++at)
                {
                    value = std::min(value * 10 + static_cast<uint32_t>(source[at] - '0'), 100'000u);
                }
                return value;
            };
            if (isAt("<^>"))
            {
                piece.alignment = 1 + std::string_view("<^>").find(source[at++]);
            }
            if (isAt("0"))
            {
                ++at;
                if (piece.alignment != 0 || !isAt("123456789"))
                {
                    fail({options, at},
                        piece.alignment != 0 ? "zeros cannot be combined with '<', '^' or '>'" : "a width must follow this '0'",
                        "write it as in '{value:04}', which fills up with zeros to a width of 4");
                    return end;
                }
                piece.alignment = 4;
            }
            const uint32_t widthStart = at;
            piece.width = number();
            if (piece.width > maxTextWidth)
            {
                fail({widthStart, at}, std::format("a width can be at most {}", maxTextWidth), "use a smaller width");
                return end;
            }
            if (isAt("."))
            {
                const uint32_t start = ++at;
                piece.precision = static_cast<int32_t>(number());
                if (at == start)
                {
                    fail(
                        {start - 1, at}, "a number must follow this '.'", "write how many digits come after the point, as in '{value:.2}'");
                    return end;
                }
                if (piece.precision > maxPrecision)
                {
                    fail({start, at}, std::format("a precision can be at most {}", maxPrecision), "use fewer digits");
                    return end;
                }
            }
            if (isAt("xbe"))
            {
                piece.notation = 1 + std::string_view("xbe").find(source[at++]);
            }
            if (!isAt("}"))
            {
                const size_t close = source.find('}', at);
                fail({options, close < end ? static_cast<uint32_t>(close) : end}, "these are not valid options for a value in a text",
                    "write them as in '{name:<10}', '{price:.2}', '{number:04}' or '{number:x}'");
                return end;
            }
            if (at == options)
            {
                fail({options - 1, at}, "options must follow this ':'", "remove the ':', or write options as in '{price:.2}'");
                return end;
            }
        }
        piece.range = {begin, at + 1};
        pieces.all.push_back(std::move(piece));
        return at + 1;
    }

    static constexpr uint32_t maxTextWidth = 10'000;
    static constexpr int32_t maxPrecision = 800; ///< `core.tempra` has space for as many.
    /// A text. With values in it, it is a `string`, unless a `Format` is wanted.
    Expr* checkText(const LiteralExpr& node, const Type* wanted);
    /// A text where a `Format` is wanted.
    Expr* checkFormat(const LiteralExpr& node);
    /// Keeps a value in memory while the statement around it runs.
    Expr* temporary(Expr* value, std::string_view name = "a value of this text");
    Expr* variantExpr(const Type* type, std::string_view name, const std::vector<Expr*>& items, SourceRange range);
    Expr* partExpr(std::string_view name, const std::vector<Expr*>& items, SourceRange range);
    /// Calls a function of the core library.
    Expr* coreCall(Function& function, const std::vector<Expr*>& arguments, SourceRange range);
    Expr* optionsExpr(const TextPiece& piece);
    /// Reports options that mean nothing for a value.
    bool allowsOptions(const Expr* value, const TextPiece& piece);
    /// Whether the compiler knows how to write values of this type as text.
    bool isWritable(const Type* type);

    bool declaresFormattable(const Type* type) { return declares(type, *coreType("Formattable")->info); }

    /// The part of a text that writes a value, or null after an error.
    Expr* formatPart(Expr* value, Expr* options);
    /// Changes a number or character to an integer type that has all its values.
    Expr* coerceNumber(Expr* value, const Type* type);
    /// `value.format(writer, options)` on a type that the compiler can write.
    Expr* checkFormatCall(const CallExpr& node, Expr* base, const Type* type);
    /// Reports the use of a variable by code that runs while compiling.
    /// Finds out whether code can use a local. An inline function captures it
    /// if it belongs to the function around it.
    bool isUsable(Local* local, SourceRange range);
    Expr* checkName(const NameExpr& node);
    Expr* symbolValue(Symbol& symbol, const Name& name, const Node* node, List<Node*> arguments);
    bool foundUse = false; ///< Whether there may be functions that have to be checked now.
    void markUsed(Function& function, SourceRange range);
    Expr* functionValue(Function& function, SourceRange range, bool isCalled);
    Expr* globalValue(Global& global, SourceRange range);
    /// Follows a pointer to a struct, array or slice, so that x.y works on it.
    Expr* followPointer(Expr* value);
    /// The value in an optional place, if it is known not to be null here.
    Expr* known(Expr* place);
    /// A field or method of the type around the code, without `this`.
    Expr* memberByName(const Name& name, List<Node*> arguments, bool isCalled, SourceRange range);
    Expr* checkMember(const MemberExpr& node);
    Expr* memberOf(Expr* base, const Name& name, List<Node*> arguments, SourceRange range);
    Expr* fieldOf(Expr* base, size_t index, const Name& name, SourceRange range);
    /// Whether several threads can use a value of this type at once.
    bool isSharedSafely(const Type* type);
    /// The type that a name stands for, or null if it stands for a value.
    const Type* asTypeName(const Node* node);
    Expr* checkIndex(const IndexExpr& node);
    Expr* checkIndexValue(const Node* node);
    Expr* checkSlice(const SliceExpr& node, bool isMutable);

    // ---- calls
    static bool isBuiltinFunction(std::string_view name);
    Expr* checkCall(const CallExpr& node, const Type* wanted);
    Expr* checkMemberCall(const CallExpr& node, const MemberExpr& member, const Type* wanted);
    /// Calls what an expression gives, rather than something with a name.
    Expr* callValue(const CallExpr& node, Expr* callee);
    /// A call of a type.
    Expr* checkConstruction(const CallExpr& node, const Type* type, SourceRange name);

    /// What a call may mean.
    struct Candidates
    {
        std::vector<Function*> functions{};
        Expr* self = nullptr; ///< What the method works on. Null for functions.
        List<Node*> written{}; ///< Generic arguments.
        std::string name;
        SourceRange range; ///< Of the name.
        bool isVirtual = true; ///< False after `base.`.
        Expr* receiver = nullptr; ///< The first argument of a function that is called like a method.
    };

    /// Calls the function that fits best.
    Expr* callBest(Candidates candidates, const CallExpr& node, const Type* wanted);
    Expr* callFunction(Function& function, const Candidates& candidates, const CallExpr& node, Arguments& given);
    /// Picks one of several overloads, or reports why that is not possible.
    /// Gives back the function, and the call with an argument for each of its parameters.
    std::pair<Function*, const CallExpr*> pickOverload(
        const Candidates& candidates, const CallExpr& node, const Type* wanted, Arguments& given);
    /// Puts the arguments with names where the parameters of a function are, with an OmittedArgument
    /// for each default in between. Null after an error, or if they do not fit and nothing is reported.
    const CallExpr* arrange(const CallExpr& node, Function& function, Arguments& given, bool reports);
    static bool hasNames(const CallExpr& node);
    /// Whether a short function fits these modes. Where it writes the type of a
    /// parameter, it has written `var` and `own` as well, or left them out for a reason.
    static bool hasModes(const LambdaExpr& lambda, std::span<const PassMode> modes);
    /// Whether the short functions in a call can be what a generic function wants.
    static bool mayTake(const FunctionDecl& generic, const CallExpr& node);
    /// How well an argument goes with a parameter: 0 if it has that type. Below
    /// 0 if it does not fit.
    int distanceTo(const Node* node, const Expr* value, const Local& parameter, bool isReceiver);
    /// Checks the arguments that can be understood without the function.
    Arguments checkEarly(const CallExpr& node, Expr* receiver);
    /// The functions with `this` that can be called on a value here. They come from this
    /// module, from those that it imports, and from the core library.
    Candidates findExtensions(Expr* base, const MemberExpr& member);
    /// The elements of a value that has them next to each other, such as a `List`. Null if it
    /// has none. What only reads becomes `varView` when something is changed.
    Expr* viewOf(Expr* value);
    /// The items of an array, or of a type that works like a slice.
    Expr* itemsOf(Expr* base, bool isMutable);
    /// The type of those elements, or null.
    const Type* itemOf(const Type* type);
    bool hasField(const Type* type, std::string_view name);
    /// Finds the methods with a name in a type and its base classes.
    std::vector<Function*> methodsOf(const Type* type, std::string_view name);
    /// Makes sure that a method may be called on a value.
    bool allowsThis(const Function& method, Expr* self, SourceRange range);
    /// `T(...)`
    Expr* construct(TypeInfo& info, const CallExpr& node, SourceRange name);
    /// `a + b` and the like, if one of the types has an operator for it. Null
    /// if there is none.
    Expr* callOperator(std::string_view name, Expr* self, const std::vector<Expr*>& arguments, SourceRange range);
    bool checkArguments(
        const CallExpr& node, const Type* type, const Function* function, std::vector<Expr*>& arguments, const Arguments& given);
    /// Turns what was written for a parameter into what is passed.
    /// A string for a parameter that is only read, without a copy of the text. Null if this is something else.
    Expr* lendText(Expr* value, const Type* type);
    Expr* passArgument(const Node* node, Expr* value, const Type* type, PassMode mode);
    /// Converts as C does for the arguments behind `...`.
    Expr* variadicArgument(Expr* value);
    Expr* checkBuiltinCall(const CallExpr& node, const NameExpr& callee);
    Expr* textExpr(std::string text, const Type* type, SourceRange range);
    Expr* checkComptimeCall(const CallExpr& node, const NameExpr& callee, std::string_view name);
    void requireUnsafe(SourceRange range, std::string_view name);
    /// `offset(pointer, count)` and `sliceFrom(pointer, length)`
    Expr* checkPointerCall(const CallExpr& node, std::string_view name);
    /// `moveOut(pointer)`, `moveInto(pointer, value)` and `destroy(pointer)`
    Expr* checkMemoryCall(const CallExpr& node, std::string_view name);
    Expr* checkHashCall(const CallExpr& node);
    Expr* checkVolatile(const CallExpr& node, std::string_view name);
    static Expr* place(Expr* expr, SourceRange range);

    Layouts layouts{program.types};
    ComptimeSetup comptime{program, layouts};
    /// Size and alignment on the target.
    Layout layoutOf(const Type* type);

    // ---- operators
    static bool isShift(BinaryOperator op);
    static bool isComparison(BinaryOperator op);
    static bool isBitwise(BinaryOperator op);
    static bool isWrapping(BinaryOperator op);
    Expr* checkUnary(const UnaryExpr& node, const Type* wanted);
    Expr* checkAddress(const UnaryExpr& node, bool isMutable);
    /// Whether an expression is `.Name` or `.Name(...)`.
    static bool needsType(const Node* node);
    /// The dot of `.{ x = 1 }`, `.(1)` or `new .(1)`. Null for everything else.
    static const ImpliedType* dotOf(const Node* node);
    /// The type that the dot in `.{ x = 1 }` or `.(1)` stands for, or an error.
    const Type* impliedType(const ImpliedType& node, const Type* wanted);
    /// Whether `.{ x = 1 }`, `.(1)` or `new .(1)` could make a value of a type.
    bool mayImply(const Node* node, const Type* type);
    Expr* checkBinary(const BinaryExpr& node, const Type* wanted);
    Expr* binaryOperation(BinaryOperator op, Expr* left, Expr* right, SourceRange range);
    /// The call of an operator that the program declares, or null.
    Expr* callOverloaded(BinaryOperator op, Expr* left, Expr* right, SourceRange range);
    Expr* shift(BinaryOperator op, Expr* left, Expr* right, SourceRange range);
    Expr* literalOperation(BinaryOperator op, Expr* left, Expr* right, SourceRange range);
    /// Computes with two constants, and reports a result that does not fit.
    Expr* foldIntegers(
        BinaryOperator op, const APSInt& left, const APSInt& right, const Type* type, SourceRange range, bool isLiteral = false);
    /// Whether '==' works on a type.
    bool isComparable(const Type* type);
    bool isComparable(const Type* type, std::set<const Type*>& visited);
    /// Whether other threads can use values of the type, without a chance that one reads
    /// what another one changes.
    bool isSendable(const Type* type);
    /// The rest of a sentence, or empty if they can.
    std::string whyNotSendable(const Type* type);
    std::string whyNotSendable(const Type* type, const std::string& subject, std::set<const Type*>& visited);
    std::string whyNotSendable(const StructInfo& info, std::set<const Type*>& visited);
    /// Compares what a type says about itself with its fields.
    void checkSendable(const TypeInfo& info, const Name& name);
    /// Looks at what an argument brings to another thread. Reports it if that is not safe.
    bool checkThreads(const Local& parameter, const Expr* value);
    bool checkSent(SourceRange range, std::string_view what, const Type* type);
    /// Whether equal values of the type give the same number, so that they can be keys.
    bool isHashable(const Type* type);
    bool isHashable(const Type* type, std::set<const Type*>& visited);
    /// The `==` that a struct or enum declares for two of its values, or null.
    Function* equalityOf(const Type* type);
    /// For methods that only the functions for `==`, `hashOf` and the like call.
    void markMethodsUsed(const Type* type, std::string_view name);

    /// Checks two branches of which only one runs, and joins what they prove.
    template <typename First, typename Second>
    void checkBranches(const ConditionFacts& facts, First first, Second second)
    {
        const Facts before = body.present;
        const bool reachable = body.isReachable;
        body.present = unite(before, facts.whenTrue);
        first();
        const bool firstReachable = body.isReachable;
        const Facts firstPresent = body.present;
        body.isReachable = reachable;
        body.present = unite(before, facts.whenFalse);
        second();
        joinBranches(firstReachable, firstPresent);
    }

    Expr* checkCoalesce(const BinaryExpr& node, const Type* wanted);
    /// Whether views of new values in branches would end before the value of the whole expression.
    bool wouldEndEarly(std::span<Expr* const> values, const Type* wanted);
    Expr* checkIfExpr(const IfExpr& node, const Type* wanted);

    // ---- compound values
    /// `List<int32> numbers = [1, 2, 3];` Null if another type is wanted.
    Expr* checkCollection(const ArrayLiteral& node, const Type* wanted);
    /// `["Ada": 36, "Bob": 41]`, where the type of the map is known.
    Expr* checkMap(const ArrayLiteral& node, const Type* type);
    /// The error for keys where no map is wanted.
    Expr* refuseKeys(const ArrayLiteral& node, const Type* wanted);
    /// The error for a key that a map would get twice.
    bool checkKeys(const std::vector<const Expr*>& keys);
    Expr* checkArray(const ArrayLiteral& node, const Type* wanted);
    Expr* checkFill(const ArrayFill& node, const Type* wanted);
    /// Whether zero bytes are a value of a type from C.
    static bool allowsZero(const Type* type);
    Expr* checkStruct(const StructLiteral& node, const Type* wanted);
    /// `Style { width = 20, ..other }`: fills in the fields that are not given. Returns false after an error.
    bool takeRest(const StructLiteral& node, const Type* type, std::vector<Expr*>& given);
};

} // namespace tempra
