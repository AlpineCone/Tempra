#pragma once

#include "middle/Graph.h"
#include "middle/Properties.h"

#include <string>

namespace tempra
{

/// Reports an error in a function, unless there is one at that place already.
/// Generic code comes here once for each use.
void report(const Graph& graph, SourceRange range, std::string message, std::string hint);

/// The line of a place in the code, for hints.
uint32_t lineOf(const Graph& graph, SourceRange range);

/// Whether a block can be reached, for each block.
std::vector<bool> reachable(const Graph& graph);

/// Checks that every value that is used is there: that its variable was set, and
/// that nobody else has taken it over. After that, writes out which values end
/// at each `Drop`, so that none of them needs to be looked at again.
void checkMoves(Program& program, Properties& properties, Graph& graph);

} // namespace tempra
