#pragma once

#include "middle/Builder.h"
#include "middle/Graph.h"
#include "middle/Properties.h"

#include <set>

namespace tempra
{

/// Checks that no reference outlives what it points to, and that nothing changes
/// while somebody else has a reference to it. `methods` are those that an
/// interface may call: who calls them cannot see what they keep.
/// The short functions in the graph, which `graphs` has as well, have to be checked before it.
void checkLoans(Properties& properties, Graph& graph, const Builder::Graphs& graphs, const std::set<const Function*>& methods);

} // namespace tempra
