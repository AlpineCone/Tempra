#pragma once

#include "middle/Builder.h"
#include "semantic/Ir.h"
#include "semantic/Layout.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace tempra
{

/// What running a part of a program while compiling came to.
struct Evaluation
{
    enum class Status : uint8_t
    {
        Done,
        Unknown, ///< It depends on a parameter of generic code.
        Failed, ///< See `problem`.
        Broken, ///< It uses code with an error that was reported already.
    };
    Status status = Status::Done;
    Expr* value = nullptr; ///< A constant, if a value was asked for.
    std::string problem;
    std::string trace; ///< Where it happened, if that is inside a function.
};

/// A graph with a place on the stack for each variable.
struct Code
{
    const Graph* graph = nullptr;
    std::vector<uint64_t> offsets;
    uint64_t size = 0;
    bool isBroken = false; ///< An error about memory was reported.
};

/// What the interpreter needs, and what it keeps from one use to the next.
struct ComptimeSetup
{
    ComptimeSetup(Program& program, Layouts& layouts) : program(program), layouts(layouts) {}

    Program& program;
    Layouts& layouts;
    /// Makes sure that a function is checked. Returns false if it cannot run,
    /// because it has errors or is being checked at the moment.
    std::function<bool(Function&)> prepare;

    Builder::Graphs graphs;
    std::map<const Function*, Code> codes;
    std::map<const Type*, Layout> known; ///< The layouts of types that are finished.
};

/// An address near the end of the stack that is in use.
uintptr_t stackAddress();

/// Computes a checked expression that stands outside of every function of the
/// module. The result behaves exactly as it would in the program, except that
/// everything that would stop the program is a failure. With `mayOwn`, the value
/// never ends, so it may own memory.
Evaluation evaluate(ComptimeSetup& setup, Module& module, Expr& expr, bool mayOwn);

/// Runs a checked block.
Evaluation execute(ComptimeSetup& setup, Function& block);

} // namespace tempra
