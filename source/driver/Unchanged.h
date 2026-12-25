#pragma once

#include "driver/Options.h"

#include <llvm/Support/Chrono.h>

#include <string>
#include <vector>

namespace tempra
{

/// What went into an output the last time. If all of that still is the same, there is nothing to
/// build.
class BuildRecord
{
public:
    explicit BuildRecord(const Options& options);

    /// Whether the output is there already. `messages` gets the warnings from when it was made.
    bool isCurrent(std::string& messages) const;

    /// Remembers what the output was made of. `files` are those that the compiler has read.
    void write(const std::vector<std::string>& files, const std::string& messages) const;

private:
    std::string path; ///< Empty if there is no folder for it.
    std::vector<std::string> outputs;
    llvm::sys::TimePoint<> start;
};

} // namespace tempra
