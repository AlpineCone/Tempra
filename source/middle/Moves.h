#pragma once

#include "middle/Graph.h"
#include "middle/Properties.h"

namespace tempra
{

/// Checks that every value that is used is there: that its variable was set, and
/// that nobody else has taken it over. After that, writes out which values end
/// at each `Drop`, so that none of them needs to be looked at again.
void checkMoves(Program& program, Properties& properties, Graph& graph);

} // namespace tempra
