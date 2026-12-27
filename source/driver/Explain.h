#pragma once

#include <string>
#include <vector>

namespace tempra
{

/// Shows what `docs/errors.md` says about an error, by the name that stands behind it in
/// brackets. Without a name, it lists all of them.
int explainError(const std::vector<std::string>& arguments);

} // namespace tempra
