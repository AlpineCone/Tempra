#pragma once

#include "semantic/Types.h"

#include <llvm/ADT/APFloat.h>

namespace tempra
{

/// Whether a float has a format of its own in LLVM. All others are computed in
/// the next larger format and rounded after each step.
bool hasFormat(const Type* type);

/// The format in which numbers of a type are computed.
const llvm::fltSemantics& semanticsOf(const Type* type);

/// How many bits of a float are for the fraction.
uint32_t fractionBitsOf(const Type* type);

/// The smallest number above 0 is 2 to this power.
int lowestPowerOf(const Type* type);

/// Rounds a number to one that the type can hold, which may be infinite. The
/// number has any format, and the result has the one of `semanticsOf`.
llvm::APFloat roundedTo(const Type* type, llvm::APFloat value);

/// The bits of a rounded number, in the format of its type.
llvm::APInt packedBits(const llvm::APFloat& value, const Type* type);

/// The number that these bits stand for.
llvm::APFloat unpackedBits(const llvm::APInt& bits, const Type* type);

} // namespace tempra
