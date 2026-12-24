#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace tempra
{

/// Puts files into the usual style, or with `--check` only names those that are not.
int formatFiles(const std::vector<std::string>& arguments);

/// Adds the Tempra files in a folder, without those that builds made or that are hidden.
void addFiles(const std::filesystem::path& folder, std::vector<std::string>& paths);

} // namespace tempra
