#pragma once

#include "backend/Target.h"
#include "c/Clang.h"

#include <string>
#include <vector>

namespace tempra
{

/// What the user asks for on the command line.
struct Options
{
    std::string source; ///< The file where the program starts.
    std::string output;
    TargetOptions target;
    std::string sysroot;
    std::string linkerScript;
    std::string runner; ///< An emulator that runs the program.
    std::vector<std::string> cSources;
    std::vector<std::string> objects; ///< Also libraries that have a path.
    std::vector<std::string> libraries; ///< Names, as in `-lm`.
    std::vector<std::string> frameworks;
    std::vector<std::string> includePaths;
    std::vector<std::string> defines;
    std::vector<std::string> programArguments;
    bool isStripped = false;
    /// Whether the program for Linux uses the C library of the system where it runs.
    bool isDynamic = false;
    bool isSelfContained = false; ///< Whether nothing comes from the system where the program is built.
    bool hasConsole = true;
};

/// Prints an error. Always returns false.
bool fail(const std::string& message);

/// Whether the name of a file has one of these endings.
bool hasEnding(const std::string& path, std::initializer_list<std::string_view> endings);

/// Reads the arguments of a command. With `runs`, what follows the file is for the program.
bool parseOptions(const std::vector<std::string>& arguments, bool runs, Options& options);

std::string tripleOf(const Options& options);
COptions cOptions(const Options& options);

} // namespace tempra
