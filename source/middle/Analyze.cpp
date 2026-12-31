#include "middle/Analyze.h"

#include "middle/Loans.h"
#include "middle/Moves.h"
#include "middle/Nulls.h"

namespace tempra
{

namespace
{

/// Generic code is looked at once on its own, and again for each use.
bool hasGraph(const Function& function)
{
    return function.body != nullptr && function.check == State::Done && !function.isBroken && !function.isUncertain && !function.isTemplate &&
        !function.isNaked && (!function.isAbstract || function.isIdentity);
}

} // namespace

void analyze(Program& program, Middle& middle)
{
    // More functions may come while this runs.
    for (size_t i = 0; i < program.functions.size(); ++i)
    {
        const Function& function = program.functions[i];
        if (hasGraph(function) && middle.graphs[&function] == nullptr)
        {
            auto made = Builder(program, middle.properties, middle.graphs).build(function);
            middle.graphs[&function] = std::move(made);
        }
    }
    std::set<const Function*> methods;
    for (const MethodTable& table : program.tables)
    {
        methods.insert(table.methods.begin(), table.methods.end());
    }
    checkNulls(middle.graphs);
    for (auto& [function, graph] : middle.graphs)
    {
        checkMoves(program, middle.properties, *graph);
    }
    std::set<const Graph*> checked;
    const auto check = [&](const auto& self, Graph& graph) -> void
    {
        if (!checked.insert(&graph).second)
        {
            return;
        }
        // What a short function does with the variables around it counts where it is made.
        for (const GraphBlock& block : graph.blocks)
        {
            for (const Action& action : block.actions)
            {
                if (action.value.kind != ValueKind::Closure)
                {
                    continue;
                }
                if (const auto inner = middle.graphs.find(action.value.function); inner != middle.graphs.end())
                {
                    self(self, *inner->second);
                }
            }
        }
        checkLoans(middle.properties, graph, middle.graphs, methods);
    };
    for (auto& [function, graph] : middle.graphs)
    {
        check(check, *graph);
    }
}

} // namespace tempra
