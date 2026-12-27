#include "driver/CompileCommands.h"

#include "c/Compile.h"
#include "driver/Options.h"
#include "driver/Project.h"

#include <llvm/ADT/STLExtras.h>
#include <llvm/Support/FormatVariadic.h>
#include <llvm/Support/JSON.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

namespace tempra
{

namespace fs = std::filesystem;
namespace json = llvm::json;

namespace
{

/// Adds a command for each file of a program that is not there yet. Returns false if the headers
/// that they need cannot be written.
bool addCommands(const Options& options, const fs::path& folder, std::set<std::string>& known, json::Array& commands)
{
    for (const std::string& path : options.cSources)
    {
        const std::string whole = fs::absolute(path).lexically_normal().generic_string();
        // Editors would read all of a large package, whose files nobody changes here.
        if (isAssembly(path) || options.quietSources.contains(path) || !known.insert(whole).second)
        {
            continue;
        }
        COptions own = cOptions(options);
        for (const SourceGroup& group : options.groups)
        {
            if (std::ranges::contains(group.files, path))
            {
                own.includePaths.insert(own.includePaths.begin(), group.includePaths.begin(), group.includePaths.end());
                own.defines.insert(own.defines.end(), group.defines.begin(), group.defines.end());
                own.flags = group.flags;
                break;
            }
        }
        const std::vector<std::string> command = commandForOthers(whole, own, options.target);
        if (command.empty())
        {
            return fail("the headers of the C library could not be written to the folder for caches");
        }
        commands.push_back(json::Object{{"directory", folder.generic_string()}, {"file", whole}, {"arguments", json::Array(command)}});
    }
    return true;
}

std::string textOf(json::Array commands)
{
    return llvm::formatv("{0:2}\n", json::Value(std::move(commands))).str();
}

} // namespace

int writeCompileCommands(const std::vector<std::string>& arguments)
{
    Options options;
    if (!parseOptions(arguments, false, options))
    {
        return 2;
    }
    std::set<std::string> known;
    json::Array commands;
    if (!options.source.empty())
    {
        if (!addCommands(options, fs::current_path(), known, commands))
        {
            return 1;
        }
        std::cout << textOf(std::move(commands));
        return 0;
    }
    ProjectGraph graph;
    if (!openProject(".", options.target, graph))
    {
        return 1;
    }
    for (const ProjectOutput& output : graph.project.outputs)
    {
        if (!addCommands(optionsFor(options, graph, output), graph.project.folder, known, commands))
        {
            return 1;
        }
    }
    const fs::path path = graph.project.folder / "build" / "compile_commands.json";
    std::string before;
    const bool isThere = readFile(path.string(), before);
    if (commands.empty() && !isThere)
    {
        return 0;
    }
    const std::string text = textOf(std::move(commands));
    if (isThere && before == text)
    {
        return 0; // Whoever watches the file would read everything again.
    }
    std::error_code failure;
    fs::create_directories(path.parent_path(), failure);
    // clangd keeps what it knows about the project here, which nobody wants in a repository.
    const fs::path kept = graph.project.folder / ".cache" / "clangd";
    fs::create_directories(kept, failure);
    std::ofstream(kept / ".gitignore", std::ios::binary) << "*\n";
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    if (!file)
    {
        fail("cannot write '" + path.generic_string() + "'");
        return 1;
    }
    return 0;
}

} // namespace tempra
