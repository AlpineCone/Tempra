#pragma once

#include <llvm/ADT/StringRef.h>

#include <string>
#include <vector>

namespace tempra
{

/// The folder for results of one kind that are kept for the next time. Gives an
/// empty text if no such folder can be made.
std::string findCacheFolder(const std::string& kind);

std::string hashOf(llvm::StringRef text);

/// What makes this compiler different from others, without reading all of it.
std::string compilerId();

/// Everything around a command that decides about what Clang makes: this compiler,
/// the variables that Clang reads, and the current folder. With `isAnywhere`, no path in the
/// command begins there, so that folder only matters if one of those variables is set.
std::string surroundings(bool isAnywhere = false);

/// While this lives, it collects the files that are read for a program, for all threads. There can
/// only be one at a time.
class InputWatch
{
public:
    InputWatch();
    ~InputWatch();
    InputWatch(const InputWatch&) = delete;
    InputWatch& operator=(const InputWatch&) = delete;

    std::vector<std::string> files() const;
};

/// Says that a file was read for a program.
void noteInput(const std::string& path);

/// Keeps a file from being removed because nobody used it for a long time.
void markAsUsed(const std::string& path);

/// Removes the files and folders that nobody used for a long time.
void removeUnused(const std::string& folder);

} // namespace tempra
