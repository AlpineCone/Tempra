#pragma once

#include "middle/Graph.h"
#include "text/Diagnostics.h"

#include <string>
#include <vector>

namespace tempra
{

/// Reports an error in a function, unless there is one at that place already.
/// Generic code comes here once for each use.
/// What comes back adds notes and related places to it.
Report report(const Graph& graph, SourceRange range, std::string message, std::string hint);

/// The line of a place in the code, for hints.
uint32_t lineOf(const Graph& graph, SourceRange range);

/// Whether a block can be reached, for each block.
std::vector<bool> reachable(const Graph& graph);

/// Whether a place is what a short function uses from outside.
inline bool isCapture(const Graph& graph, const Place& place)
{
    return graph.captures != nullptr && place.variable == graph.parameters[0];
}

/// A place as the program calls it. Empty for a value without a name.
std::string nameOf(const Graph& graph, const Place& place);

/// The same in quotes, or "this value".
std::string quotedName(const Graph& graph, const Place& place);

/// How to write a copy of a value, such as 'name.clone()' in quotes. Empty if its type has no
/// method for that.
std::string copyOf(const Graph& graph, const Place& place, const Type* type);

} // namespace tempra
