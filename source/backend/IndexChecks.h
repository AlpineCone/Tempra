#pragma once

#include <llvm/IR/PassManager.h>

namespace tempra
{

/// Takes the checks of indexes out of loops. In front of a loop it finds out whether all of
/// them will hold. If so, a copy of the loop without the checks runs, which LLVM can turn into
/// vectors, and otherwise the loop as it was.
struct IndexCheckPass : llvm::PassInfoMixin<IndexCheckPass>
{
    llvm::PreservedAnalyses run(llvm::Function& function, llvm::FunctionAnalysisManager& analyses);
};

} // namespace tempra
