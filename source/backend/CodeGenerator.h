#pragma once

#include "backend/Target.h"
#include "middle/Analyze.h"

#include <llvm/IR/LLVMContext.h>

#include <memory>
#include <string>

namespace tempra
{

/// Turns the graphs of a program without errors into code of LLVM, which is not
/// optimized yet. Returns null and sets `problem` if the result is not valid.
std::unique_ptr<llvm::Module> generate(Program& program, Middle& middle, llvm::LLVMContext& context, llvm::TargetMachine& target,
    const TargetOptions& options, std::string& problem);

} // namespace tempra
