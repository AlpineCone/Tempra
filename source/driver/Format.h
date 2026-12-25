#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tempra
{

/// Puts files into the usual style, or with `--check` only names those that are not.
int formatFiles(const std::vector<std::string>& arguments);

/// The text of a file in the style of Tempra, or nothing if it has errors, which this prints.
std::optional<std::string> formatText(const std::string& path, const std::string& text);

/// Adds the Tempra files in a folder, without those that builds made or that are hidden.
void addFiles(const std::filesystem::path& folder, std::vector<std::string>& paths);

} // namespace tempra
