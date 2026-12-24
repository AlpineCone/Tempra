#include "middle/Analyze.h"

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
}

} // namespace tempra
