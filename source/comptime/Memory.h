#pragma once

#include "semantic/Ir.h"

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

namespace tempra
{

/// An address in the memory of code that runs while compiling. It is not one of
/// the compiler, so wrong code cannot do any harm.
using Address = uint64_t;

/// Memory that was made in one go.
struct Object
{
    std::unique_ptr<uint8_t[]> bytes;
    uint64_t size = 0;
    uint64_t alignment = 1;
    bool isAllocated = false; ///< On the heap, so it has to be released.
    bool isReadOnly = false;
    const Global* global = nullptr; ///< Whose value this is.
    const Type* captures = nullptr; ///< The variables of a short function are in here.
};

/// Something that has an address, but no bytes that code can look at.
struct Handle
{
    enum class Kind : uint8_t
    {
        Function, ///< Code that C could call
        Value, ///< The code of a function value, which also gets its variables
        Table, ///< A MethodTable
        Class, ///< The methods of a class, as its StructInfo
        Type,
    };
    Kind kind = Kind::Function;
    const void* what = nullptr;
};

/// The memory of one evaluation: a stack, a heap and handles. Addresses are never
/// used twice, except for those on the stack.
class Memory
{
public:
    explicit Memory(uint64_t addressSize);

    enum class Problem : uint8_t
    {
        None,
        Null,
        Nowhere, ///< Not the address of anything.
        Gone, ///< Was released, or belonged to a call that is over.
        PastEnd,
        ReadOnly,
        Changing, ///< A global that only the program itself knows.
    };

    /// The memory itself, or null, and then `problem` is set.
    uint8_t* at(Address address, uint64_t size, bool isWritten);
    Problem problem = Problem::None;

    // ---- the heap
    Address create(uint64_t size, uint64_t alignment, bool isReadOnly = false);
    /// The object in which an address is, or null. `offset` is where in it.
    Object* find(Address address, uint64_t& offset);
    /// Returns false if this memory was not allocated.
    bool release(Address address);
    uint64_t heapSize = 0;
    /// Whether there are addresses left for this much more. Never false for 64 bits.
    bool hasSpace(uint64_t size) const { return size < end - nextObject && nextObject < end - 4096; }

    // ---- handles
    Address handle(Handle::Kind kind, const void* what);
    /// Null if there is no such handle.
    const Handle* handleAt(Address address) const;

    // ---- the stack
    Address stackTop() const { return stackStart + used; }

    void setStackTop(Address top) { used = top - stackStart; }

    /// Returns false if the stack is full.
    bool reserve(Address stackEnd);

    bool isOnStack(Address address) const { return address >= stackStart && address < handleStart; }

    /// Whether this looks like an address from here.
    bool isAddress(uint64_t number) const { return number >= stackStart && number < end; }

    // ---- where addresses are
    // Those of 64 bits start with bits that nothing else is likely to have. Those of 32
    // bits look like any other number, so there the places are noted that hold one.
    const bool isNoted;

    /// Whether the address that these bytes look like really is one.
    bool holdsAddress(const uint8_t* place) const { return !isNoted || notes.contains(place); }

    /// A number was written to a place, which may be an address.
    void note(const uint8_t* place, uint64_t number);
    /// Other bytes were written.
    void forget(const uint8_t* start, uint64_t size);
    /// The addresses in some bytes, as distances from the start.
    std::vector<uint64_t> notesIn(const uint8_t* start, uint64_t size) const;
    /// Copies bytes, and what is known about addresses in them.
    void copy(uint8_t* to, const uint8_t* from, uint64_t size);

private:
    const Address stackStart;
    const Address handleStart;
    const Address heapStart;
    const Address end;
    /// Between objects, so that an address right after one is not in the next.
    static constexpr uint64_t space = 16;
    static constexpr uint64_t largestStack = uint64_t{64} << 20;

    std::vector<uint8_t> stack;
    uint64_t used = 0;
    std::map<Address, Object> objects;
    Address nextObject;
    std::pair<Address, Object*> last{}; ///< The object that was found the last time.
    std::vector<Handle> handles;
    std::map<std::pair<Handle::Kind, const void*>, Address> handleOf;
    std::set<const uint8_t*, std::less<>> notes;
};

} // namespace tempra
