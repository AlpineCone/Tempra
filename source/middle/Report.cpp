#include "middle/Report.h"

#include "semantic/Module.h"

#include <algorithm>
#include <format>

namespace tempra
{

void report(const Graph& graph, SourceRange range, std::string message, std::string hint)
{
    Diagnostics& diagnostics = graph.function->module->diagnostics;
    if (!diagnostics.hasErrorAt(range))
    {
        diagnostics.error(range, std::move(message), std::move(hint));
    }
}

uint32_t lineOf(const Graph& graph, SourceRange range)
{
    return graph.function->file->lineColumn(range.begin).line;
}

std::vector<bool> reachable(const Graph& graph)
{
    std::vector<bool> result(graph.blocks.size());
    std::vector<uint32_t> open{0};
    result[0] = true;
    while (!open.empty())
    {
        const uint32_t block = open.back();
        open.pop_back();
        for (const uint32_t next : graph.blocks[block].exit.targets)
        {
            if (!result[next])
            {
                result[next] = true;
                open.push_back(next);
            }
        }
    }
    return result;
}

std::string nameOf(const Graph& graph, const Place& place)
{
    if (place.global != nullptr)
    {
        return std::string(place.global->name);
    }
    const Variable& variable = graph.variables[place.variable];
    std::string result = variable.name;
    size_t start = 0;
    if (isCapture(graph, place) && place.steps.size() > 1)
    {
        result = graph.function->captures[place.steps[1].index]->name;
        start = graph.ownsCaptures ? 2 : 3;
    }
    const bool isThis = variable.local != nullptr && variable.local->isThis;
    if (isThis && std::ranges::contains(place.steps, StepKind::Field, &Step::kind))
    {
        result.clear();
    }
    const Type* type = variable.type;
    for (size_t i = 0; i < place.steps.size(); ++i)
    {
        const Step& step = place.steps[i];
        if (i >= start && step.kind == StepKind::Field)
        {
            result += (result.empty() ? "" : ".") + std::string(type->structure->fields[step.index].name);
        }
        type = step.type;
    }
    return result;
}

std::string quotedName(const Graph& graph, const Place& place)
{
    const std::string name = nameOf(graph, place);
    return name.empty() ? "this value" : std::format("'{}'", name);
}

} // namespace tempra
