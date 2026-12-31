#pragma once

#include "c/Clang.h"
#include "semantic/Ir.h"
#include "semantic/Module.h"

#include <llvm/IR/Module.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace clang
{
class NamedDecl;
}

namespace tempra
{

class HeaderReader;
class CppReader;

/// What the functions that Clang makes for calls to C start with.
inline constexpr const char* BridgePrefix = "tempraBridge_";

/// What a name in a C header stands for. A name can be a type and something
/// else at the same time, such as `stat`.
struct CSymbol
{
    const Type* type = nullptr;
    std::vector<Function*> functions{}; ///< C++ can have several with one name.
    Global* global = nullptr;
    Expr* value = nullptr; ///< A constant, or a variable of C++.
    bool isChangeable = false; ///< Whether that is a variable that every thread can change.
    const Module* scope = nullptr; ///< A namespace, a class or an enum of C++, where more names are.
    const clang::NamedDecl* generic = nullptr; ///< A template of C++.
    std::string problem{}; ///< Why the name cannot be used, when all others are null.
};

/// The C and C++ headers of a program. Clang reads all headers of one language as one
/// file, so a type that two of them mention is the same type. The program refers to names
/// in here, so this must outlive it.
class Headers
{
public:
    Headers(const COptions& options, Program& program);
    ~Headers();
    Headers(const Headers&) = delete;
    Headers& operator=(const Headers&) = delete;

    /// Reads all headers. Reports the ones that are missing or broken where
    /// they are imported.
    void read(ModuleSet& set);

    /// Finds a name in a header or in one that it includes. Creates what it
    /// stands for in the program. Nothing if there is no such name.
    std::optional<CSymbol> find(const Module& header, std::string_view name);

    /// What an editor shows for a name in a header.
    struct Description
    {
        std::string declaration; ///< In C, without a body.
        std::string comment; ///< Without its slashes and stars.
        std::string path; ///< Of the file that it is in.
        LineColumn place;
        bool isType = false;
        std::optional<uint64_t> size{}; ///< Of a value of a type, in bytes. Nothing if C hides it.
        uint64_t alignment = 1;
        uint64_t unused = 0; ///< How many of its bytes lie between the fields or after them.
    };

    std::optional<Description> describe(const Module& header, std::string_view name);

    /// A name in a header, and what it is at first glance.
    struct Listed
    {
        enum class Kind : uint8_t
        {
            Constant,
            Variable,
            Function,
            Type,
            Scope, ///< A namespace of C++.
        };
        std::string name;
        Kind kind = Kind::Constant;
    };

    /// All names that a header or one that it includes declares, or that a namespace or
    /// class of C++ has.
    std::vector<Listed> list(const Module& header);

    /// C functions which this compiler cannot call directly are called through functions that
    /// Clang makes, together with those in `text`. All functions of C++ are called that way.
    /// `isWanted` tells whether the program calls one of them. Sets `problem` if that fails.
    std::vector<std::unique_ptr<llvm::Module>> makeBridges(llvm::LLVMContext& context, bool isOptimized, const std::string& text,
        bool usesHeaders, const std::function<bool(const std::string&)>& isWanted, std::string& problem);

    // ---- only for C++

    /// Values that a class has next to each other in memory, as `std::vector` does.
    struct Items
    {
        const Type* element = nullptr;
        bool isMutable = false; ///< Whether an object that can be changed gives them for changing.
    };

    /// Finds out what is in a class that was only mentioned until now.
    void complete(StructInfo& info);
    /// Adds the methods with a name, or the operators that start with a token.
    void addMethods(StructInfo& info, std::string_view name);
    void addConstructors(StructInfo& info);
    /// Adds the methods with any name, for an editor that shows them all.
    void addAllMethods(StructInfo& info);
    /// Null if the class is not like a list.
    const Items* itemsOf(const StructInfo& info);
    /// Whether an argument of a template is a type, and not a number.
    bool takesType(const clang::NamedDecl& generic, size_t index) const;
    CSymbol instantiate(const Module& header, const clang::NamedDecl& generic, const std::vector<GenericArgument>& arguments);
    /// Whether a header has a function, also through the headers that it includes.
    bool declares(const Module& header, const Function& function);
    /// How to find a type of the core, which stands for errors and orders of C++.
    void setCore(std::function<const Type*(std::string_view)> coreType);

private:
    std::unique_ptr<HeaderReader> c;
    std::unique_ptr<CppReader> cpp;

    HeaderReader& readerOf(const Module& header) const;
};

} // namespace tempra
