#pragma once

#include "middle/Builder.h"
#include "middle/Properties.h"
#include "semantic/Module.h"

namespace tempra
{

/// A checked program as graphs.
struct Middle
{
    Properties properties;
    Builder::Graphs graphs;
};

/// Turns all functions of a checked program into graphs, and checks the rules
/// about memory. Errors go to the files where they are.
void analyze(Program& program, Middle& middle);

} // namespace tempra
