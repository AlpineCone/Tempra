#pragma once

#include "backend/CodeGenerator.h"
#include "backend/Target.h"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/Module.h>

#include <functional>
#include <string>
#include <vector>

namespace tempra
{

/// A part of a program that is compiled on its own, as LLVM keeps it in files.
struct Piece
{
    llvm::SmallVector<char, 0> code;
    std::string module; ///< The one whose code this is. Empty for what belongs to none.
    bool isWhole = false; ///< Whether it is the whole program.
};

/// Divides a program, so that a change in one file does not touch the code of most others,
/// and so that several processors can work on it. The same code always gives the same pieces.
///
/// Without optimization, each function is in one piece. Otherwise, a piece also gets copies of
/// generic code that it uses, as in C++, and of short functions of other pieces. The most speed
/// and the least size need the whole program at once, which stays in one piece then.
std::vector<Piece> divide(llvm::Module& whole, const Homes& homes, const TargetOptions& options);

/// Finds out which pieces have to be compiled. The object files stay in the user's folder for
/// such files, and `missing` gets the numbers of those that are not there. `objects` gets the
/// paths of all of them, and nobody may change or remove those files.
bool findPieces(const std::vector<Piece>& pieces, const TargetOptions& options, std::vector<std::string>& objects,
    std::vector<size_t>& missing, std::string& problem);

/// Compiles the missing pieces on all processors. Calls `start` with each of them when its turn
/// comes, on any thread.
bool compilePieces(const std::vector<Piece>& pieces, const TargetOptions& options, const std::vector<std::string>& objects,
    const std::vector<size_t>& missing, const std::function<void(const Piece&)>& start, std::string& problem);

} // namespace tempra
