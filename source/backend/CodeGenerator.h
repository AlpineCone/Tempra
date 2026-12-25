#pragma once

#include "backend/Target.h"
#include "middle/Analyze.h"

#include <llvm/IR/LLVMContext.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tempra
{

/// Compiles C and C++ code that helps with calls. `isWanted` tells whether something calls
/// one of these functions. Sets `problem` if that fails.
using MakeBridges = std::function<std::vector<std::unique_ptr<llvm::Module>>(
    const std::string& text, bool usesHeaders, const std::function<bool(const std::string&)>& isWanted, std::string& problem)>;

/// Where code comes from, which decides about what is compiled together.
struct Home
{
    std::string_view module; ///< Empty for what belongs to none.
    bool isShared = false; ///< Whether each part of the program that uses it can have its own copy.
};

using Homes = std::unordered_map<const llvm::GlobalValue*, Home>;

/// Turns the graphs of a program without errors into code of LLVM, which is not
/// optimized yet. Returns null and sets `problem` if the result is not valid.
std::unique_ptr<llvm::Module> generate(Program& program, Middle& middle, llvm::LLVMContext& context, const MakeBridges& makeBridges,
    llvm::TargetMachine& target, const TargetOptions& options, Homes& homes, std::string& problem);

} // namespace tempra
