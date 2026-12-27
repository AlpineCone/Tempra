#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace tempra
{

/// Runs a program that has to be there. Returns whether it ended well.
bool runTool(const char* name, const std::vector<std::string>& arguments, bool isSilent = false);

/// Gets a file from the internet. Says nothing if it is not there.
bool download(const std::string& address, const std::filesystem::path& to, bool showsProgress);

/// Puts what is in an archive into a folder that is there already.
bool unpackArchive(const std::filesystem::path& archive, const std::filesystem::path& folder);

} // namespace tempra
