#pragma once

#include <llvm/IR/Module.h>
#include <llvm/TargetParser/Triple.h>

#include <string>
#include <vector>

namespace tempra
{

struct LinkOptions
{
    std::vector<std::string> objects;
    std::vector<std::string> wholeLibraries; ///< Static ones, whose object files count as if they stood in `objects`.
    std::string numberLibrary; ///< From `findNumberLibrary`, or empty.
    std::vector<std::string> libraries; ///< Names, as in `-lm`.
    std::vector<std::string> frameworks; ///< Those of macOS, such as `Cocoa`.
    std::string output;
    std::string sysroot; ///< May be empty.
    std::string script; ///< Says where everything goes in memory. May be empty.
    bool keepsDebugInfo = false;
    bool usesCpp = false; ///< Whether the C++ library is needed.
    bool hasConsole = true; ///< Whether Windows opens a console for the program.
    bool isShared = false; ///< Whether this makes a shared library.
    bool isSelfContained = false; ///< Whether nothing comes from the system.
};

/// Whether the C library for a system is installed, and what programs for it need
/// besides. Only for Linux.
bool hasSystemLibrary(const llvm::Triple& triple);

/// Links an executable or a shared library inside this process. Returns false and sets `problem` if that fails.
bool link(const LinkOptions& options, const llvm::Triple& triple, std::string& problem);

/// Makes a shared library for Linux that only says which names the real one has. `name`
/// is what programs look for, and `script` has the versions of the names.
bool linkNames(
    const std::string& object, const std::string& script, const std::string& name, const std::string& output, std::string& problem);

/// Libraries of the system that code needs. A static library cannot contain them, so its
/// object files name them for the linker of the program.
struct SystemParts
{
    std::vector<std::string> libraries;
    std::vector<std::string> frameworks;
};

/// Writes the names into a module.
void nameSystemParts(const SystemParts& parts, llvm::Module& module);

/// Adds what the object files in a static library name in this way. A file that cannot be
/// read has nothing; the linker says what is wrong with it.
void readSystemParts(const std::string& library, SystemParts& parts);

/// Puts object files into a static library, and what is in other static libraries. `members`
/// has the name of each one there. Returns false and sets `problem` if that fails.
bool makeArchive(const std::vector<std::pair<std::string, std::string>>& members, const std::string& output, const llvm::Triple& triple,
    std::string& problem);

} // namespace tempra
