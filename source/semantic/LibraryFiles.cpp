#include "semantic/LibraryFiles.h"

#include "Library.h"

#include <llvm/ADT/SmallString.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Process.h>
#include <llvm/Support/xxhash.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace tempra
{

namespace fs = std::filesystem;

namespace
{

std::string writeLibrary()
{
    std::string core;
    for (const char* const* part = CoreSources; *part != nullptr; ++part)
    {
        core += *part;
    }
    std::string all = core + DebuggerScript;
    for (const LibraryModule* each = LibraryModules; each->name != nullptr; ++each)
    {
        all += each->text;
    }
    llvm::SmallString<128> cache;
    if (!llvm::sys::path::cache_directory(cache))
    {
        llvm::sys::path::system_temp_directory(false, cache);
    }
    llvm::sys::path::append(cache, "tempra", "library-" + llvm::utohexstr(llvm::xxh3_64bits(all), true, 16));
    const std::string folder = fs::path(cache.str().str()).generic_string();
    const auto write = [&](const std::string& name, std::string_view text)
    {
        const fs::path file = fs::path(folder) / name;
        std::error_code failure;
        if (!fs::exists(file, failure))
        {
            fs::create_directories(file.parent_path(), failure);
            // Another compiler may do the same now.
            const fs::path made = file.string() + "." + std::to_string(llvm::sys::Process::getProcessId());
            std::ofstream(made, std::ios::binary) << text;
            fs::rename(made, file, failure);
        }
    };
    write("core.tempra", core);
    write("debugger.py", DebuggerScript);
    for (const LibraryModule* each = LibraryModules; each->name != nullptr; ++each)
    {
        std::string name = each->name;
        std::ranges::replace(name, '.', '/');
        write(name + ".tempra", each->text);
    }
    return folder;
}

} // namespace

const std::string& folderOfLibrary()
{
    static const std::string folder = writeLibrary();
    return folder;
}

std::string pathOf(const Module& module)
{
    const std::string& path = module.file->path();
    return module.isLibrary && fs::path(path).is_relative() ? folderOfLibrary() + "/" + path : path;
}

std::string debuggerScript()
{
    return folderOfLibrary() + "/debugger.py";
}

} // namespace tempra
