#pragma once

#include "middle/Builder.h"

namespace tempra
{

/// Checks that whatever is used without its '?' has been compared with null, and that nothing
/// could change it since then. The checker goes through the code as it is written, and this
/// check through it as it runs: with what a `defer`, a short function or an argument does.
void checkNulls(const Builder::Graphs& graphs);

} // namespace tempra
