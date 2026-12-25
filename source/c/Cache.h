#pragma once

#include <llvm/ADT/StringRef.h>

#include <string>

namespace tempra
{

/// The folder for results of one kind that are kept for the next time. Gives an
/// empty text if no such folder can be made.
std::string findCacheFolder(const std::string& kind);

std::string hashOf(llvm::StringRef text);

/// Everything around a command that decides about what Clang makes: this compiler,
/// the variables that Clang reads, and the current folder. With `isAnywhere`, no path in the
/// command begins there, so that folder only matters if one of those variables is set.
std::string surroundings(bool isAnywhere = false);

/// Keeps a file from being removed because nobody used it for a long time.
void markAsUsed(const std::string& path);

/// Removes the files that nobody used for a long time.
void removeUnused(const std::string& folder);

} // namespace tempra
