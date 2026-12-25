#pragma once

#include <string>
#include <vector>

namespace tempra
{

/// Prints what this compiler is.
int showVersion();

/// Replaces this compiler with the newest release, and also the editor if that is next to it.
int upgrade(const std::vector<std::string>& arguments);

} // namespace tempra
