#pragma once

#include "c/Headers.h"

#include <clang/AST/ASTContext.h>
#include <clang/AST/Decl.h>
#include <clang/AST/Expr.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendAction.h>
#include <clang/Lex/MacroInfo.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tempra
{

/// Reads the C headers of a program and finds what the names in them mean.
class HeaderReader
{
public:
    virtual ~HeaderReader() = default;
    HeaderReader(const HeaderReader&) = delete;
    HeaderReader& operator=(const HeaderReader&) = delete;

    HeaderReader(const COptions& options, Program& program) : options(options), program(program), types(program.types) {}

    void addNamesInText(std::string_view text);
    /// Reads the headers of this language.
    void read(ModuleSet& set);
    virtual std::optional<CSymbol> find(const Module& header, std::string_view name);
    std::optional<Headers::Description> describe(const Module& header, std::string_view name);
    /// A struct, union or enum with everything in it.
    std::string insideOf(const clang::TagDecl& definition, const std::string& name, const clang::PrintingPolicy& policy,
        const std::function<std::string(const clang::Decl*)>& commentOf);
    std::vector<Headers::Listed> list(const Module& header);
    /// `isWanted` tells whether the program calls the bridge with a name.
    virtual std::unique_ptr<llvm::Module> makeBridges(llvm::LLVMContext& context, bool isOptimized, const std::string& more,
        bool usesHeaders, const std::function<bool(const std::string&)>& isWanted, std::string& problem);

protected:
    struct Diagnostics;
    struct Includes;
    struct Probe;
    struct Action;
    struct SnapshotAction;

    const COptions options;
    Program& program;
    TypeTable& types;

    std::string imports; ///< A C file that includes all headers.
    std::vector<Module*> roots; ///< The header on each line of it.
    std::set<std::string, std::less<>> wantedNames; ///< Every name that follows a dot in the program.
    std::map<const Module*, std::string> problems; ///< The first error in each header.

    std::unique_ptr<clang::DiagnosticConsumer> consumer;
    std::unique_ptr<clang::CompilerInstance> compiler;
    std::unique_ptr<clang::FrontendAction> action;
    bool isRead = false;

    struct Names
    {
        clang::NamedDecl* ordinary = nullptr;
        clang::TagDecl* tag = nullptr; ///< A struct, union or enum.
        const clang::TypedefDecl* probe = nullptr;
    };

    std::unordered_map<std::string_view, Names> names;
    std::map<const clang::FileEntry*, std::set<const clang::FileEntry*>> includes;
    std::map<const Module*, const clang::FileEntry*> files;
    std::map<const Module*, std::set<const clang::FileEntry*>> reachable;

    std::map<const clang::Decl*, CSymbol> symbols;
    std::map<const clang::RecordDecl*, StructInfo*> records;
    std::vector<const clang::FunctionDecl*> bridged;
    std::string macros; ///< C functions with the values of macros.
    Module* current = nullptr; ///< The header that a name is looked up in.

    clang::ASTContext& ast() { return compiler->getASTContext(); }

    virtual bool isCpp() const { return false; }

    /// Everything that the headers declare, in the format of Clang, which reads only the parts
    /// that are needed. It is kept for the next time, and Clang notices if a header changed.
    struct Snapshot
    {
        std::string path = {}; ///< Empty if there is none.
        std::vector<std::pair<std::string, std::string>> files =
            {}; ///< Which file includes which. The first one may be a line of `imports`.
    };

    /// The file that says which snapshot belongs to these headers. The snapshot itself may be in use
    /// when a new one takes its place, so that one gets another name. `level` is `-O0` or `-O2`,
    /// because headers can ask for it. Empty if there is no folder for it.
    std::string recordOf(const std::string& level) const;

    static Snapshot keptSnapshot(const std::string& record);
    Snapshot makeSnapshot(const std::string& level, const std::string& record) const;

    /// Lets Clang start with a snapshot instead of the headers.
    static void startWith(const Snapshot& snapshot, clang::CompilerInvocation& invocation);

    /// Runs Clang over the headers, or over a snapshot of them.
    bool readAll(const Snapshot& snapshot);

    /// The arguments for Clang, with a file of the virtual folder at the end.
    std::vector<std::string> commandFor(const std::string& name) const;

    static std::string_view view(llvm::StringRef text) { return {text.data(), text.size()}; }

    // ------------------------------------------------------------ reading

    /// The line of the import that brought a place in a header.
    std::optional<size_t> importOf(const clang::SourceManager& manager, clang::SourceLocation place) const;

    /// More code to read after the headers.
    virtual std::string_view addition() const { return ""; }

    /// Prepares what is needed once everything was read.
    virtual void index();

    /// Compiles code that Clang adds to the program.
    std::unique_ptr<llvm::Module> compileText(
        llvm::LLVMContext& context, bool isOptimized, const std::string& text, const Snapshot& snapshot, std::string& problem);

    /// Whether a header is, or includes, the file with this place.
    bool isReachable(const Module& header, clang::SourceLocation place);

    bool isReachable(const Module& header, const clang::Decl* decl);

    // ------------------------------------------------------------ types

    /// The type that stands for one of C. Null if there is none, and then
    /// `problem` says why.
    virtual const Type* map(clang::QualType type, std::string& problem);

    /// `size_t` and similar, which have types of their own here.
    virtual const Type* sizeType(clang::QualType type);

    const Type* mapBuiltin(const clang::BuiltinType& type, std::string& problem);

    /// What a pointer leads to: a pointer type, or a function type.
    const Type* mapPointee(clang::QualType target, std::string& problem);

    /// Function pointers.
    const Type* mapFunction(const clang::FunctionType& function, std::string& problem);

    static bool isAggregate(const Type* type) { return type->is(TypeKind::Struct) || type->is(TypeKind::Array); }

    // ------------------------------------------------------------ structs

    virtual StructInfo& structOf(const clang::RecordDecl& declaration);

    /// The struct behind a pointer, about which nothing has to be known yet.
    virtual StructInfo& structBehind(const clang::RecordDecl& declaration) { return structOf(declaration); }

    void fill(StructInfo& info, const clang::RecordDecl& declaration);

    /// Adds the fields of a record, and of the unnamed ones in it.
    void addFields(StructInfo& info, const clang::RecordDecl& record, uint64_t start, bool isShared, std::vector<Field>& fields);

    // ------------------------------------------------------------ names

    std::optional<CSymbol> find(const Module& header, std::string_view name, int depth);

    /// What has a name in a header, with the most important one first.
    virtual std::vector<const clang::NamedDecl*> declarationsOf(const Module& header, std::string_view name);
    /// Everything that a header has a name for.
    virtual std::vector<const clang::NamedDecl*> declarationsIn(const Module& header);

    /// Finds something that is not a macro.
    virtual std::optional<CSymbol> findDeclared(const Module& header, std::string_view name);

    /// The name that a macro stands for, if it is nothing but a name, maybe in parentheses.
    static std::string_view soleName(const clang::MacroInfo& macro);

    CSymbol typeSymbol(clang::QualType type);

    const CSymbol& symbolOf(const clang::NamedDecl& declaration);

    CSymbol makeSymbol(const clang::NamedDecl& declaration);

    CSymbol makeGlobal(const clang::VarDecl& variable);

    static std::string linkName(const clang::NamedDecl& declaration);

    CSymbol makeFunction(const clang::FunctionDecl& function);

    // ------------------------------------------------------------ constants

    Expr* make(ExprKind kind, const Type* type);

    /// A number that fits itself to the code around it, like a literal.
    Expr* integer(const llvm::APSInt& value, const Type* natural);

    CSymbol macroSymbol(std::string_view name, const clang::TypedefDecl* probe, const clang::MacroInfo& macro);

    /// A macro whose value only C can work out, such as `errno`. A function does
    /// that, which Clang makes. It gives an address if the macro stands for a place.
    CSymbol computed(std::string_view macro, const clang::Expr& expression, std::string_view otherwise);

    CSymbol constant(const clang::Expr& expression, std::string_view otherwise);

    // ------------------------------------------------------------ bridges

    /// A C function that calls another. Structs go through pointers, as this
    /// compiler passes them everywhere.
    std::string bridgeTo(const clang::FunctionDecl& function);
};

} // namespace tempra
