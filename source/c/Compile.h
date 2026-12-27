#pragma once

#include "backend/Target.h"
#include "c/Clang.h"

#include <string>
#include <vector>

namespace tempra
{

/// Whether a path names a C, C++, Objective-C or assembly file, by its ending.
bool isCSource(const std::string& path);
bool isCppSource(const std::string& path);
bool isObjectiveC(const std::string& path); ///< Also together with C++.
bool isAssembly(const std::string& path);

/// Compiles a C, C++ or Objective-C file to an object file inside this process.
/// Returns false if that fails. `messages` gets errors, and warnings unless `isQuiet`.
/// `readFiles` gets the paths of the file and all headers, and `usesTime` whether the result depends on
/// the time. A shared library shows only the names that the file itself marks for that.
bool compileC(const std::string& source, bool isQuiet, const COptions& options, const TargetOptions& target, const std::string& output,
    std::string& messages, std::vector<std::string>& readFiles, bool& usesTime);

/// What `compileC` tells Clang about every file. The same command and the same files
/// give the same result.
std::vector<std::string> commandForC(const COptions& options, const TargetOptions& target);

/// A command that does nearly the same as `compileC`, for a program outside of this one that works
/// like Clang. The headers of this compiler are real files for it. Empty if they cannot be written.
std::vector<std::string> commandForOthers(const std::string& source, const COptions& options, const TargetOptions& target);

/// Makes an object file out of assembly that has gone through the preprocessor.
bool assemble(
    const std::string& text, const std::string& name, const std::string& triple, const std::string& output, std::string& messages);

/// The same as `compileC` for a file in the virtual folder, with these flags for Clang.
bool compileInternal(const std::string& source, const COptions& options, const std::vector<std::string>& flags, const std::string& output,
    std::string& messages);

/// Compiles the parts of a program that come from this compiler and not from a library of the
/// system: functions that LLVM calls and that the system lacks, and the allocator for code
/// in Tempra. `objects` gets the paths of the object files, which stay in the user's folder for such
/// files.
bool compileRuntime(const COptions& options, const TargetOptions& target, bool hasTempra, bool hasC, std::vector<std::string>& objects,
    std::string& messages);

} // namespace tempra
