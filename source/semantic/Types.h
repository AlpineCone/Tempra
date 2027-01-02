#pragma once

#include "syntax/Arena.h"
#include "syntax/Ast.h"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace tempra
{

struct StructInfo;
struct EnumInfo;
struct TypeInfo;

enum class TypeKind : uint8_t
{
    Error, ///< Stands for code that was already reported. Goes with anything.
    Void,
    Never,
    Bool,
    Integer,
    Float,
    Character,
    Pointer,
    Slice,
    Array,
    Vector, ///< Numbers or bools that are computed with all at once.
    Optional,
    Function, ///< Code, together with the variables that it uses.
    Struct, ///< Also a class, which exists only behind a pointer, and a union.
    Enum,
    Result, ///< A value or an error.
    Interface, ///< Only behind a pointer, as the next one.
    InterfacePointer, ///< The address of a value and the methods of its type.
    Parameter, ///< Stands for any type, while generic code is checked.
    Type, ///< What a function that builds a type returns. Exists only while compiling.
};

/// An array whose length is a parameter of generic code has a length from here
/// on, so that different parameters give different types.
constexpr uint64_t UnknownLength = uint64_t{1} << 62;

/// Types are unique: two types are the same exactly when their pointers are.
struct Type
{
    TypeKind kind = TypeKind::Error;
    uint16_t bits = 0; ///< Integer, Float and Character.
    bool isSigned = false; ///< Integer.
    bool isPointerSized = false; ///< usize and isize.
    bool isBrain = false; ///< bfloat16, which has the exponent of float32.
    bool isMutable = false; ///< Pointer, InterfacePointer and Slice: whether it can be written through.
    /// Pointer, InterfacePointer, Slice and Function. An owned one can always
    /// be written through. A raw function is an address of C, without variables.
    Ownership ownership = Ownership::Borrowed;
    const Type* element = nullptr; ///< Pointer, Slice, Array, Vector, Optional and Result; result of a Function.
    uint64_t length = 0; ///< Array and Vector.
    std::span<const Type* const> parameters{}; ///< Function.
    std::span<const PassMode> modes{}; ///< Function: one for each parameter.
    bool isOfWindows = false; ///< Function: called as most functions of Windows are on x86, where C has another way.
    StructInfo* structure = nullptr; ///< Struct.
    EnumInfo* enumeration = nullptr; ///< Enum.
    const Type* failure = nullptr; ///< Result: the enum of its errors.
    TypeInfo* info = nullptr; ///< Interface and Parameter.
    std::string_view name{}; ///< Built-in types and those with a declaration.

    bool is(TypeKind wanted) const { return kind == wanted; }

    /// Has elements in a row, in its own memory.
    bool isRow() const { return kind == TypeKind::Array || kind == TypeKind::Vector; }

    bool isError() const { return kind == TypeKind::Error; }

    bool isNumber() const { return kind == TypeKind::Integer || kind == TypeKind::Float; }

    /// Something that refers to memory elsewhere.
    bool isReference() const
    {
        return kind == TypeKind::Pointer || kind == TypeKind::Slice || kind == TypeKind::InterfacePointer || kind == TypeKind::Function;
    }

    bool isOwned() const { return ownership == Ownership::Owned; }

    bool isRaw() const { return ownership == Ownership::Raw; }

    /// An optional that needs no flag, because an address of 0 can stand for
    /// "absent".
    bool isNullable() const { return kind == TypeKind::Optional && element->isReference(); }
};

/// The widest numbers that code can name.
constexpr uint32_t LargestIntegerBits = 65'535;
constexpr uint32_t SmallestFloatBits = 8;
constexpr uint32_t LargestFloatBits = 128;

/// How many bits of a float are for the exponent. Between the formats of IEEE
/// 754 both parts only ever grow, so a smaller float fits into a larger one.
uint32_t exponentBitsOf(const Type* type);

/// Creates types and keeps them unique.
class TypeTable
{
public:
    TypeTable();
    TypeTable(const TypeTable&) = delete;
    TypeTable& operator=(const TypeTable&) = delete;

    const Type* error;
    const Type* voidType;
    const Type* typeType;
    const Type* never;
    const Type* boolean;
    const Type* int32;
    const Type* int64;
    const Type* usize;
    const Type* isize;
    const Type* float64;
    const Type* char8;
    const Type* char32;
    const Type* text; ///< `str`, which is `[]char8`.

    /// How many bytes an address takes.
    uint32_t addressSize() const { return usize->bits / 8; }

    /// What the address of a number with 8 bytes is a multiple of.
    uint64_t alignmentOfEight = 8;

    /// Gives addresses 32 bits, before anything is made of the types.
    void shortenAddresses();

    /// A built-in type by name, or null.
    const Type* find(std::string_view name) const;
    const Type* integer(uint32_t bits, bool isSigned) const;

    const Type* pointer(const Type* target, bool isMutable, Ownership ownership = Ownership::Borrowed);
    const Type* slice(const Type* element, bool isMutable, Ownership ownership = Ownership::Borrowed);
    const Type* array(const Type* element, uint64_t length);
    const Type* vector(const Type* element, uint64_t length);
    const Type* optional(const Type* value);
    const Type* function(const Type* result, const std::vector<const Type*>& parameters, const std::vector<PassMode>& modes,
        Ownership ownership = Ownership::Borrowed, bool isOfWindows = false);
    const Type* result(const Type* value, const Type* failure);
    /// Every call makes a new type, because these are told apart by name.
    const Type* structure(std::string_view name, StructInfo* info);
    const Type* enumeration(std::string_view name, EnumInfo* info);
    const Type* interface(std::string_view name, TypeInfo* info);
    const Type* parameter(std::string_view name, TypeInfo* info);
    const Type* interfacePointer(const Type* interface, bool isMutable, Ownership ownership = Ownership::Borrowed);
    /// The same pointer, slice or function with another owner.
    const Type* withOwnership(const Type* type, Ownership ownership);

private:
    // Numbers of any width are made when somebody asks for them.
    mutable Arena arena;
    mutable std::map<std::string_view, const Type*> builtins;
    using Key = std::tuple<TypeKind, bool, Ownership, const Type*, uint64_t>;
    std::map<Key, const Type*> compound;
    std::map<std::tuple<const Type*, std::vector<const Type*>, std::vector<PassMode>, Ownership, bool>, const Type*> functions;
    std::map<std::pair<const Type*, const Type*>, const Type*> results;

    const Type* builtin(std::string_view name, Type type) const;
    const Type* unique(TypeKind kind, bool isMutable, Ownership ownership, const Type* element, uint64_t length);
};

/// What an operator works on: the element of a vector, or any other type itself.
inline const Type* laneOf(const Type* type)
{
    return type->is(TypeKind::Vector) ? type->element : type;
}

/// The type as it is written in code.
std::string toString(const Type* type);

/// The same with 'a' or 'an' in front.
std::string withArticle(const Type* type);

} // namespace tempra
