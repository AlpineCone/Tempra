#include "driver/Unchanged.h"

#include "c/Cache.h"
#include "semantic/Module.h"

#include <llvm/ADT/STLExtras.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <set>

namespace tempra
{

namespace
{

/// Changes whenever the files in the folder mean something else.
constexpr const char* Format = "2";

std::string hashOfFile(const std::string& path)
{
    const auto file = llvm::MemoryBuffer::getFile(path, false, false);
    return file ? hashOf((*file)->getBuffer()) : std::string();
}

/// Everything that decides about the output except for what is in the files.
std::string describe(const Options& options)
{
    std::string text = std::string(Format) + "\n" + surroundings();
    const auto add = [&](const std::string& part) { text += std::format("{}:{}\n", part.size(), part); };
    const auto addAll = [&](const auto& parts)
    {
        add(std::to_string(parts.size()));
        llvm::for_each(parts, add);
    };
    for (const std::string* part : {&options.source, &options.output, &options.targetName, &options.sysroot, &options.linkerScript,
             &options.givenTriple, &options.target.triple, &options.target.processor})
    {
        add(*part);
    }
    addAll(options.cSources);
    addAll(options.quietSources);
    add(std::to_string(options.groups.size()));
    for (const SourceGroup& group : options.groups)
    {
        addAll(group.files);
        addAll(group.includePaths);
        addAll(group.defines);
        addAll(group.flags);
        add(group.standards.c);
        add(group.standards.cpp);
    }
    addAll(options.objects);
    addAll(options.wholeLibraries);
    addAll(options.libraries);
    addAll(options.frameworks);
    addAll(options.includePaths);
    addAll(options.defines);
    add(options.standards.c);
    add(options.standards.cpp);
    const TargetOptions& target = options.target;
    text += std::format("{} {} {} {} {}\n", static_cast<int>(target.optimization), static_cast<int>(target.kind), target.checksOverflow,
        target.hasDebugInfo, target.runsTests);
    text += std::format("{} {} {} {} {} {} {}\n", options.isStripped, options.isDynamic, options.usesCpp, options.isSelfContained,
        options.hasConsole, static_cast<int>(options.warnings.value_or(WarningLevel::Usual)), options.warningsAreErrors);
    // Where the imports lead. Packages can use each other's packages.
    std::vector<const Package*> packages;
    if (options.package != nullptr)
    {
        packages.push_back(options.package);
    }
    for (size_t i = 0; i < packages.size(); ++i)
    {
        const Package& package = *packages[i];
        add(package.name);
        add(package.mainModule);
        add(package.folder.generic_string());
        for (const auto& [name, used] : package.dependencies)
        {
            add(name);
            add(used->name);
            if (!llvm::is_contained(packages, used))
            {
                packages.push_back(used);
            }
        }
    }
    return text;
}

} // namespace

BuildRecord::BuildRecord(const Options& options) : outputs{options.output}, start(std::chrono::system_clock::now())
{
    const std::string folder = findCacheFolder("builds");
    if (!folder.empty())
    {
        path = folder + "/" + hashOf(describe(options)) + ".txt";
    }
    const llvm::Triple triple(tripleOf(options));
    llvm::SmallString<128> other(options.output);
    llvm::sys::path::replace_extension(other, "");
    if (isWeb(triple) && options.target.kind == OutputKind::Executable)
    {
        outputs.push_back(std::string(other) + ".wasm");
        outputs.push_back(std::string(other) + ".html");
        for (const std::string& object : options.objects)
        {
            if (llvm::StringRef(object).ends_with(".js"))
            {
                outputs.push_back(std::string(other) + "." + llvm::sys::path::filename(object).str());
            }
        }
    }
    else if (triple.isOSWindows() && options.target.kind == OutputKind::SharedLibrary)
    {
        outputs.push_back(std::string(other) + ".lib");
    }
}

bool BuildRecord::isCurrent(std::string& messages) const
{
    const auto file = path.empty() ? std::errc::no_such_file_or_directory : llvm::MemoryBuffer::getFile(path, false, false);
    if (!file)
    {
        return false;
    }
    llvm::StringRef rest = (*file)->getBuffer();
    while (!rest.starts_with("\n"))
    {
        llvm::StringRef line;
        std::tie(line, rest) = rest.split('\n');
        const auto [hash, name] = line.split(' ');
        if (name.empty() || hashOfFile(name.str()) != hash)
        {
            return false;
        }
    }
    messages = rest.drop_front().str();
    markAsUsed(path);
    return true;
}

void BuildRecord::write(const std::vector<std::string>& files, const std::string& messages) const
{
    if (path.empty())
    {
        return;
    }
    std::string text;
    const auto add = [&](const std::string& name, bool isInput)
    {
        llvm::sys::fs::file_status status;
        const std::string hash = hashOfFile(name);
        text += hash + " " + name + "\n";
        // Of a file that changed meanwhile, nobody knows which content was compiled.
        return !hash.empty() && name.find('\n') == std::string::npos && !llvm::sys::fs::status(name, status) &&
            (!isInput || status.getLastModificationTime() < start);
    };
    // Without a record, the output is built again the next time, so a problem here does not matter.
    if (std::ranges::all_of(outputs, [&](const std::string& each) { return add(each, false); }) &&
        std::ranges::all_of(std::set<std::string>(files.begin(), files.end()), [&](const std::string& each) { return add(each, true); }))
    {
        llvm::consumeError(llvm::writeToOutput(path,
            [&](llvm::raw_ostream& stream)
            {
                stream << text << "\n" << messages;
                return llvm::Error::success();
            }));
        removeUnused(llvm::sys::path::parent_path(path).str());
    }
}

} // namespace tempra
