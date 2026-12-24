#pragma once

#include "semantic/Ir.h"

namespace tempra
{

/// Whether C can have a value of this type.
bool existsInC(const Type* type);

/// Whether a value has a pointer in it, which C could use in any way.
bool holdsPointer(const Type* type);

} // namespace tempra
