#pragma once

#include "backend/CodeGenerator.h"
#include "c/Clang.h"

#include <set>
#include <string>
#include <vector>

namespace tempra
{

/// A file, and which of the options are for it.
struct CSource
{
    std::string path;
    size_t options = 0;
};

/// Compiles C, C++, Objective-C and assembly files on all processors. The results
/// stay in the user's folder for such files, and are used again until a file that
/// went into them changes. `objects` gets one path for each source, and nobody may
/// change or remove those files. The error output names each file that is compiled. `messages` gets errors, and
/// also warnings if a source is not in `quiet`.
bool compileSources(const std::vector<CSource>& sources, const std::set<std::string>& quiet, const std::vector<COptions>& options,
    const TargetOptions& target, std::vector<std::string>& objects, std::string& messages);

} // namespace tempra
