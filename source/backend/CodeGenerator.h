#pragma once

#include "backend/Target.h"
#include "middle/Analyze.h"

#include <llvm/IR/LLVMContext.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tempra
{

/// Compiles C and C++ code that helps with calls. `isWanted` tells whether something calls
/// one of these functions. Sets `problem` if that fails.
using MakeBridges = std::function<std::vector<std::unique_ptr<llvm::Module>>(
    const std::string& text, bool usesHeaders, const std::function<bool(const std::string&)>& isWanted, std::string& problem)>;

/// Turns the graphs of a program without errors into code of LLVM, which is not
/// optimized yet. Returns null and sets `problem` if the result is not valid.
std::unique_ptr<llvm::Module> generate(Program& program, Middle& middle, llvm::LLVMContext& context, const MakeBridges& makeBridges,
    llvm::TargetMachine& target, const TargetOptions& options, std::string& problem);

} // namespace tempra
