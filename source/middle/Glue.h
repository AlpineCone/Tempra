#pragma once

#include "middle/Graph.h"
#include "middle/Properties.h"

#include <memory>

namespace tempra
{

/// Whether `==` on two values is one step, and needs no function.
bool isCompared(const Type* type);

/// Whether an owned reference ends in a way that only what it points to knows.
bool isEndedByTable(const Type* type);

/// The `==` that a type declares for two of its values, or null.
const Function* equalityOf(const Type* type);

/// The function that ends values of a type, or that compares two of them. For
/// ends, the type must not be one with `isEndedByTable`.
std::unique_ptr<Graph> buildGlue(Program& program, Properties& properties, GlueKind kind, const Type* type);

} // namespace tempra
