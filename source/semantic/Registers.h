#pragma once

#include "semantic/Types.h"

#include <string>
#include <string_view>

namespace tempra
{

/// A register that inline assembly names.
struct Register
{
    std::string name; ///< For LLVM, and as wide as the value.
    std::string family; ///< The same for all names of one register: `rax` for `al`.
    std::string problem{}; ///< Why it cannot be used. Empty if it can.
};

/// The kinds of processors, each with other registers.
enum class RegisterSet : uint8_t
{
    X64,
    Arm64,
    X86,
    Arm32,
    Thumb, ///< An ARM32 whose instructions have 16 bits, which keeps another register for itself.
};

/// Whether some register can hold a value of this type.
bool fitsRegister(const Type* type, RegisterSet set);

/// Finds the register for a value.
Register findRegister(std::string_view name, const Type* type, RegisterSet set);

/// Finds a register that the code only changes.
Register findChanged(std::string_view name, RegisterSet set);

} // namespace tempra
