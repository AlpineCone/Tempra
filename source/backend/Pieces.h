#pragma once

#include "backend/CodeGenerator.h"
#include "backend/Target.h"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/Module.h>

#include <string>
#include <vector>

namespace tempra
{

/// A part of a program that is compiled on its own, as LLVM keeps it in files.
using Piece = llvm::SmallVector<char, 0>;

/// Divides a program, so that a change in one file does not touch the code of most others,
/// and so that several processors can work on it. The same code always gives the same pieces.
///
/// Without optimization, each function is in one piece. Otherwise, a piece also gets copies of
/// generic code that it uses, as in C++, and of short functions of other pieces. The most speed
/// and the least size need the whole program at once, which stays in one piece then.
std::vector<Piece> divide(llvm::Module& whole, const Homes& homes, const TargetOptions& options);

/// Compiles the pieces on all processors. The object files stay in the user's folder for such
/// files, and a piece that was there before is not compiled again. `objects` gets their paths,
/// and nobody may change or remove those files.
bool compilePieces(
    const std::vector<Piece>& pieces, const TargetOptions& options, std::vector<std::string>& objects, std::string& problem);

} // namespace tempra
