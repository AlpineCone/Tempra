#pragma once

#include "driver/Options.h"

#include <filesystem>
#include <string>
#include <vector>

namespace tempra
{

/// Whether the library of a package contains this file, so that the package goes without it. Shared
/// libraries and JavaScript stay outside.
bool isInPrebuilt(const std::string& path);

/// Reads `prebuilt.txt`, which stands next to the `project.tempra` of a package that comes with
/// libraries in place of its files in C. Returns false if there is none.
bool readPrebuilt(const std::filesystem::path& folder, Prebuilt& prebuilt);

/// The name of the target that a library is made for, such as `x64-linux`. For Windows, this
/// depends on where the C library comes from, and `chooseLibrary` has to be done before.
/// Empty if there never are any.
std::string prebuiltTarget(const Options& options);

/// The same for a target as somebody writes it, on this computer. An empty name is this computer.
std::string prebuiltTarget(const std::string& name);

/// Where the library for a target is.
std::string prebuiltPath(const Prebuilt& prebuilt, const std::string& target);

/// The first of these macros that would have changed the library. Empty if there is none.
std::string settingAmong(const std::vector<std::string>& defines, const Prebuilt& prebuilt);

/// Adds the libraries of all packages to what is linked. Prints what is wrong if one does not fit.
bool usePrebuilts(Options& options);

/// Where the archives of a package are, or nothing if there cannot be any. `number` is the one that Git has for its folder.
std::string prebuiltAddress(const std::string& repository, const std::string& name, const std::string& number);

/// Gets a package with its headers and without libraries into a folder that is there already.
/// Returns false and says nothing if nobody has made one.
bool getPrebuilt(const std::string& address, const std::filesystem::path& folder);

/// Gets those libraries of a package that are not there or were changed. `count` gets how many that were.
/// Those that nobody has made are left out, and the build says so.
bool getLibraries(const std::string& address, const std::filesystem::path& folder, const std::vector<std::string>& targets, size_t& count);

/// Compiles the package in this folder for one target, for others to download.
int packPackage(const std::vector<std::string>& arguments);

} // namespace tempra
