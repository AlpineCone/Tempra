#pragma once

#include "backend/CodeGenerator.h"
#include "c/Clang.h"
#include "c/Progress.h"

#include <memory>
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
/// went into them changes.
class SourceCompiler
{
public:
    /// Finds out which files have to be compiled. `messages` gets the warnings of
    /// sources that are not in `quiet`.
    SourceCompiler(std::vector<CSource> sources, std::set<std::string> quiet, std::vector<COptions> options, const TargetOptions& target);
    ~SourceCompiler();
    SourceCompiler(const SourceCompiler&) = delete;
    SourceCompiler& operator=(const SourceCompiler&) = delete;

    /// How many files have to be compiled.
    size_t missingCount() const;

    /// Compiles them. `objects` gets one path for each source, and nobody may change or remove
    /// those files. `messages` gets errors and warnings.
    bool compile(Progress& progress, std::vector<std::string>& objects, std::string& messages);

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace tempra
