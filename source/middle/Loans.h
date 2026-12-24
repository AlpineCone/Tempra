#pragma once

#include "middle/Graph.h"
#include "middle/Properties.h"

#include <set>

namespace tempra
{

/// Checks that no reference outlives what it points to, and that nothing changes
/// while somebody else has a reference to it. `methods` are those that an
/// interface may call: who calls them cannot see what they keep.
void checkLoans(Properties& properties, const Graph& graph, const std::set<const Function*>& methods);

} // namespace tempra
