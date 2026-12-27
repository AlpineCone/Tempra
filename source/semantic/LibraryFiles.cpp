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

/// Whether a value can stand for a parameter, as far as the words tell that. `generic` is what
/// stands behind the name of the function, such as `<R : Real>`.
bool fits(std::string_view parameter, std::string_view generic, std::string_view type)
{
    if (parameter == type)
    {
        return true;
    }
    if (!generic.starts_with(std::string("<") + std::string(parameter)))
    {
        return false;
    }
    const bool isFloat = type.starts_with("float") || type.starts_with("bfloat");
    const bool isInteger = type.starts_with("int") || type.starts_with("uint") || type == "usize";
    return generic.contains(": Real") ? isFloat
        : generic.contains(": Integer") ? isInteger
        : generic.contains(": Number")  ? isFloat || isInteger
                                        : !generic.contains(':');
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

std::string libraryModuleWith(std::string_view method, std::string_view type)
{
    for (const LibraryModule* each = LibraryModules; each->name != nullptr; ++each)
    {
        // Such as `public T round<T : Real>(this T x)`. The files are well known, so looking at
        // the words is enough.
        const std::string_view text = each->text;
        for (size_t place = text.find(method); place != std::string_view::npos; place = text.find(method, place + 1))
        {
            const size_t lineStart = text.rfind('\n', place) + 1;
            std::string_view rest = text.substr(place + method.size());
            rest = rest.substr(0, rest.find('\n'));
            const size_t parameters = rest.find("(this ");
            const std::string_view generic = rest.substr(0, std::min(parameters, rest.size()));
            if (text[place - 1] != ' ' || !text.substr(lineStart).starts_with("public ") || parameters == std::string_view::npos ||
                (!generic.empty() && !generic.starts_with("<")))
            {
                continue;
            }
            rest.remove_prefix(parameters + 6);
            if (rest.starts_with("var "))
            {
                rest.remove_prefix(4);
            }
            if (fits(rest.substr(0, rest.find(' ')), generic, type))
            {
                return each->name;
            }
        }
    }
    return {};
}

std::string libraryModuleNamed(std::string_view name)
{
    for (const LibraryModule* each = LibraryModules; each->name != nullptr; ++each)
    {
        const std::string_view full = each->name;
        if (full.ends_with(name) && full.size() > name.size() && full[full.size() - name.size() - 1] == '.')
        {
            return each->name;
        }
    }
    return {};
}

std::string debuggerScript()
{
    return folderOfLibrary() + "/debugger.py";
}

} // namespace tempra
