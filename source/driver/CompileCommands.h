#pragma once

#include <string>
#include <vector>

namespace tempra
{

/// Tells other programs, above all clangd, how the C and C++ files of the project in this folder are
/// compiled. That goes to `build/compile_commands.json`, which stays as it is if nothing has changed.
/// With files, it prints the same for those, as if they were built without a project.
int writeCompileCommands(const std::vector<std::string>& arguments);

} // namespace tempra
