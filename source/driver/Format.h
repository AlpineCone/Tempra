#pragma once

#include <string>
#include <vector>

namespace tempra
{

/// Puts files into the usual style, or with `--check` only names those that are not.
int formatFiles(const std::vector<std::string>& arguments);

} // namespace tempra
