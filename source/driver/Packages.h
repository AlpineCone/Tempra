#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace tempra
{

/// A number for the content of a file, which is SHA-256. Empty if it cannot be read.
std::string fileHash(const std::filesystem::path& path);

/// Takes out `name` from the arguments, and what follows it. Prints an error if nothing does.
bool takeOption(std::vector<std::string>& arguments, std::string_view name, std::string& value);

/// A number for the content of all files in the folder of a package. Those that Tempra makes or gets later do not
/// count: the folder `build`, and the libraries next to a `prebuilt.txt`, which has the hash of each.
std::string contentHash(const std::filesystem::path& folder);

/// Copies a package from a Git repository into the folder `libraries` of the project, with
/// what it needs from there, or uses a folder on this computer. Then the project lists it.
int addPackage(const std::vector<std::string>& arguments);

/// The same with the arguments `<address> <version> [folder in it]`.
int vendor(const std::vector<std::string>& arguments);

/// Gets newer versions of packages from where they are from.
int updatePackages(const std::vector<std::string>& arguments);

/// Prints a line for each package: name, version, folder and address, with tabs between them.
int listPackages(const std::vector<std::string>& arguments);

/// Takes a package out of the project.
int removePackage(const std::vector<std::string>& arguments);

} // namespace tempra
