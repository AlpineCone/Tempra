#include "c/Progress.h"

#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>

#include <format>
#include <iostream>

namespace tempra
{

namespace
{

/// The path from the current folder, if the file is somewhere in there.
std::string shownPath(const std::string& path)
{
    llvm::SmallString<128> folder;
    if (!llvm::sys::path::is_absolute(path) || llvm::sys::fs::current_path(folder))
    {
        return path;
    }
    const std::string start = llvm::sys::path::convert_to_slash(folder) + "/";
    const std::string whole = llvm::sys::path::convert_to_slash(path);
    return whole.starts_with(start) ? whole.substr(start.size()) : path;
}

} // namespace

bool Progress::isShown = true;

void Progress::start(const std::string& path)
{
    if (!isShown)
    {
        return;
    }
    const std::string shown = shownPath(path);
    const std::scoped_lock guard(lock);
    std::cerr << std::format("[{}/{}] {}\n", ++started, count, shown);
}

} // namespace tempra
