#include "driver/Prebuilt.h"

#include "c/Compile.h"
#include "driver/Build.h"
#include "driver/Packages.h"
#include "driver/Project.h"
#include "driver/Tools.h"

#include <llvm/ADT/ScopeExit.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/GlobPattern.h>

#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

namespace tempra
{

namespace fs = std::filesystem;

namespace
{

/// Describes the libraries of a package, with a word at the start of each line.
constexpr const char* ListName = "prebuilt.txt";

/// The folder in a package that has the libraries.
constexpr const char* LibraryFolder = "prebuilt";

bool writeList(const fs::path& folder, const Prebuilt& prebuilt)
{
    const fs::path path = folder / ListName;
    std::ofstream stream(path, std::ios::binary);
    for (const auto& [target, library] : prebuilt.libraries)
    {
        stream << "library " << target << " " << library.hash << (library.usesCpp ? " c++" : "") << "\n";
    }
    for (const std::string& setting : prebuilt.settings)
    {
        stream << "setting " << setting << "\n";
    }
    return stream.flush().good() || fail("cannot write '" + path.generic_string() + "'");
}

/// Whether a path has a folder or a file whose name says that it is about a license. Those have to go with a library.
bool isLicense(const fs::path& path)
{
    return std::ranges::any_of(path,
        [](const fs::path& part)
        {
            const std::string name = llvm::StringRef(part.string()).lower();
            return std::ranges::any_of(
                std::initializer_list<std::string_view>{"license", "licence", "copying", "copyright", "notice", "patents"},
                [&](std::string_view word) { return name.contains(word); });
        });
}

/// Copies those files of a package that programs need besides the library.
bool copyRest(const Project& project, const fs::path& goal)
{
    std::vector<std::string> wanted; ///< Folders with headers, and with files in Tempra.
    std::vector<std::string> whole; ///< Packages inside of this one, which are compiled with the program.
    const auto inside = [&](const fs::path& path) { return path.lexically_relative(project.folder).generic_string(); };
    for (const std::string& folder : project.includeFolders)
    {
        wanted.push_back(inside(folder));
    }
    wanted.push_back(inside(project.sourceFolder));
    for (const ProjectPackage& package : project.packages)
    {
        whole.push_back(inside(package.path));
    }
    const auto isBelow = [](const std::string& path, const std::string& folder)
    { return folder == "." || (path.starts_with(folder) && path.size() > folder.size() && path[folder.size()] == '/'); };
    std::error_code failure;
    for (fs::recursive_directory_iterator at(project.folder, failure), end; !failure && at != end; at.increment(failure))
    {
        const std::string name = at->path().filename().string();
        if (at->is_directory(failure))
        {
            const bool isSkipped = at.depth() == 0 && (name == "build" || name == "tests" || name == LibraryFolder);
            if (isSkipped || name.starts_with(".") || fs::equivalent(at->path(), goal, failure))
            {
                at.disable_recursion_pending();
            }
            failure.clear();
            continue;
        }
        const std::string path = inside(at->path());
        const auto isIn = [&](const std::vector<std::string>& folders)
        { return std::ranges::any_of(folders, [&](const std::string& folder) { return isBelow(path, folder); }); };
        const bool isListed = std::ranges::any_of(project.groups, [&](const SourceGroup& group)
                                  { return std::ranges::contains(group.files, at->path().generic_string()); }) ||
            std::ranges::contains(project.files, at->path().generic_string());
        const bool isWanted = at.depth() == 0 || isIn(wanted) || isListed || isLicense(path) || hasEnding(path, {".java"});
        if (!isIn(whole) && (!isWanted || isInPrebuilt(path)))
        {
            continue;
        }
        const fs::path copy = goal / path;
        fs::create_directories(copy.parent_path(), failure);
        fs::copy_file(at->path(), copy, fs::copy_options::overwrite_existing, failure);
    }
    return !failure || fail("cannot copy the files of the package: " + failure.message());
}

} // namespace

bool isInPrebuilt(const std::string& path)
{
    return isCSource(path) || hasEnding(path, {".o", ".obj", ".a", ".lib"});
}

bool readPrebuilt(const fs::path& folder, Prebuilt& prebuilt)
{
    std::string text;
    if (!readFile((folder / ListName).string(), text))
    {
        return false;
    }
    prebuilt.name = folder.filename().string();
    prebuilt.folder = folder.generic_string();
    llvm::SmallVector<llvm::StringRef> lines;
    llvm::StringRef(text).split(lines, '\n', -1, false);
    for (const llvm::StringRef line : lines)
    {
        const auto [word, rest] = line.trim().split(' ');
        const auto [first, second] = rest.split(' ');
        if (word == "library")
        {
            const auto [hash, language] = second.split(' ');
            prebuilt.libraries[first.str()] = {.hash = hash.str(), .usesCpp = language == "c++"};
        }
        else if (word == "setting")
        {
            prebuilt.settings.push_back(first.str());
        }
    }
    return true;
}

std::string prebuiltTarget(const Options& options)
{
    const llvm::Triple triple(tripleOf(options));
    if (triple.getOS() == llvm::Triple::Emscripten)
    {
        return "web";
    }
    const std::string processor = triple.getArch() == llvm::Triple::x86_64 ? "x64-"
        : triple.getArch() == llvm::Triple::aarch64                        ? "arm64-"
        : triple.getArch() == llvm::Triple::x86                            ? "x86-"
        : triple.getArch() == llvm::Triple::arm                            ? "arm32-"
                                                                           : "";
    const std::string system = triple.isAndroid() ? "android"
        : triple.isOSLinux() && !triple.isMusl()  ? "linux"
        : triple.isMacOSX()                       ? "macos"
        : triple.isWindowsMSVCEnvironment()       ? "windows"
        : triple.isWindowsGNUEnvironment()        ? "windows-gnu"
                                                  : "";
    return processor.empty() || system.empty() ? "" : processor + system;
}

std::string prebuiltTarget(const std::string& name)
{
    Options options;
    options.target.triple = name.empty() ? "" : fullTriple(name);
    options.isDynamic = true;
    chooseLibrary(options);
    return prebuiltTarget(options);
}

std::string prebuiltPath(const Prebuilt& prebuilt, const std::string& target)
{
    return std::format("{}/{}/{}/{}", prebuilt.folder, LibraryFolder, target, target.contains("windows") ? "library.lib" : "library.a");
}

std::string settingAmong(const std::vector<std::string>& defines, const Prebuilt& prebuilt)
{
    for (const std::string& define : defines)
    {
        const std::string name = define.substr(0, define.find('='));
        for (const std::string& setting : prebuilt.settings)
        {
            llvm::Expected<llvm::GlobPattern> pattern = llvm::GlobPattern::create(setting);
            if (!pattern)
            {
                llvm::consumeError(pattern.takeError());
            }
            else if (pattern->match(name))
            {
                return name;
            }
        }
    }
    return {};
}

bool usePrebuilts(Options& options)
{
    if (options.prebuilts.empty())
    {
        return true;
    }
    const std::string target = prebuiltTarget(options);
    const std::string shown = target.empty() ? tripleOf(options) : target;
    options.usesCpp |= std::ranges::any_of(options.prebuilts,
        [&](const Prebuilt& each)
        {
            const auto known = each.libraries.find(target);
            return known != each.libraries.end() && known->second.usesCpp;
        });
    chooseLibrary(options);
    for (const Prebuilt& each : options.prebuilts)
    {
        const std::string sources =
            std::format("'tempra update {} --sources' gets its source files, which are compiled with the program", each.name);
        if (const std::string setting = settingAmong(options.defines, each); !setting.empty())
        {
            return fail(
                std::format("'{}' changes the package '{}', but its library was compiled without that", setting, each.name), sources);
        }
        const auto known = each.libraries.find(target);
        if (known == each.libraries.end())
        {
            return fail(std::format("the package '{}' has no library for {}", each.name, shown), sources);
        }
        if (known->second.usesCpp && !options.isSelfContained && llvm::Triple(tripleOf(options)).isOSLinux())
        {
            // That one is made for the library of C++ that the compiler brings along.
            return fail(std::format("the library of the package '{}' has C++ in it, and does not fit the one of C++ that this system has",
                            each.name),
                sources);
        }
        const std::string path = prebuiltPath(each, target);
        const std::string hash = fileHash(path);
        if (hash.empty())
        {
            return fail(std::format("the library of the package '{}' for {} is not here", each.name, shown),
                std::format("'tempra update --missing{}' gets it", options.targetName.empty() ? "" : " --target " + options.targetName));
        }
        if (hash != known->second.hash)
        {
            return fail(std::format("'{}' was changed, and is not the library of the package '{}' anymore", path, each.name),
                std::format(
                    "'tempra update --missing{}' gets the right one", options.targetName.empty() ? "" : " --target " + options.targetName));
        }
        options.wholeLibraries.push_back(path);
    }
    return true;
}

std::string prebuiltAddress(const std::string& repository, const std::string& name, const std::string& number)
{
    std::string releases;
    if (const char* const other = std::getenv("TEMPRA_PREBUILT"))
    {
        releases = other;
    }
    else if (llvm::StringRef address = repository; address.starts_with("https://github.com/"))
    {
        address.consume_back("/");
        address.consume_back(".git");
        releases = address.str() + "/releases/download";
    }
    return releases.empty() || number.empty() ? "" : std::format("{}/prebuilt-{}-{}", releases, name, number.substr(0, 12));
}

bool getPrebuilt(const std::string& address, const fs::path& folder)
{
    const fs::path archive = folder / "package.tar.gz";
    if (!download(address + "/package.tar.gz", archive, false) || !unpackArchive(archive, folder))
    {
        return false;
    }
    std::error_code failure;
    fs::remove(archive, failure);
    return fs::is_regular_file(folder / ListName, failure);
}

bool getLibraries(const std::string& address, const fs::path& folder, const std::vector<std::string>& targets, size_t& count)
{
    Prebuilt prebuilt;
    readPrebuilt(folder, prebuilt);
    for (const std::string& target : targets)
    {
        const auto known = prebuilt.libraries.find(target);
        const std::string path = prebuiltPath(prebuilt, target);
        if (known == prebuilt.libraries.end() || fileHash(path) == known->second.hash)
        {
            continue;
        }
        const fs::path archive = folder / LibraryFolder / (target + ".tar.gz");
        std::error_code failure;
        fs::create_directories(archive.parent_path(), failure);
        const llvm::scope_exit cleanup([&] { fs::remove(archive, failure); });
        std::cout << std::format("Getting the library of '{}' for {}.\n", prebuilt.name, target) << std::flush;
        if (!download(address + "/" + target + ".tar.gz", archive, true) || !unpackArchive(archive, folder))
        {
            return fail(std::format("cannot get the library of '{}' for {}", prebuilt.name, target),
                "check the connection to the internet and try again");
        }
        if (fileHash(path) != known->second.hash)
        {
            fs::remove(path, failure);
            return fail(std::format("the library of '{}' for {} is not the one that belongs to the package", prebuilt.name, target),
                "tell the authors of the package");
        }
        ++count;
    }
    return true;
}

int packPackage(const std::vector<std::string>& given)
{
    std::vector<std::string> arguments = given;
    std::string target;
    std::string output;
    std::vector<std::string> settings;
    while (std::ranges::contains(arguments, "--setting"))
    {
        if (!takeOption(arguments, "--setting", settings.emplace_back()))
        {
            return 2;
        }
    }
    if (!takeOption(arguments, "--target", target) || !takeOption(arguments, "-o", output))
    {
        return 2;
    }
    if (!arguments.empty())
    {
        fail("'tempra pack' does not take these arguments",
            "write 'tempra pack [--target <target>] [-o <folder>]' in the folder of the package. '--setting <macro>' names one that would "
            "change it");
        return 2;
    }
    Options wanted;
    wanted.targetName = target;
    wanted.target.triple = target.empty() ? "" : fullTriple(target);
    wanted.target.optimization = Optimization::More;
    ProjectGraph graph;
    Project own;
    if (!openProject(".", wanted.target, graph) || !readProject(graph.project.folder, wanted.target, own))
    {
        return 1;
    }
    if (!own.prebuilts.empty())
    {
        fail("this package has libraries already, and not its source files");
        return 1;
    }
    // The other packages are only there for their headers. They have libraries of their own.
    if (const ProjectOutput* const library = libraryOf(own))
    {
        own.files.insert(own.files.end(), library->files.begin(), library->files.end());
        if (isCSource(library->source) && !std::ranges::contains(own.files, library->source))
        {
            own.files.push_back(library->source);
        }
    }
    graph.project.files = own.files;
    graph.project.groups = own.groups;
    graph.project.prebuilts.clear();
    graph.project.libraries.clear();
    graph.project.frameworks.clear();
    graph.project.loadsLibraries = true;
    ProjectOutput all;
    all.name = own.name;
    Options made = optionsFor(wanted, graph, all);
    made.quietSources.insert(made.cSources.begin(), made.cSources.end());
    std::erase_if(made.objects, [](const std::string& path) { return !isInPrebuilt(path); });
    if (made.cSources.empty() && made.objects.empty())
    {
        fail("the package '" + own.name + "' has no files in C or C++, so there is nothing to compile");
        return 1;
    }
    const std::string name = prebuiltTarget(made);
    if (name.empty())
    {
        fail("there are no libraries of packages for '" + tripleOf(made) + "'",
            "use Linux, Windows, macOS, Android or the web, on x64 or arm64");
        return 2;
    }
    const fs::path goal = output.empty() ? own.folder / "build" / "pack" : fs::absolute(output);
    Prebuilt prebuilt;
    readPrebuilt(goal, prebuilt); // From another target.
    prebuilt.folder = goal.generic_string();
    made.output = prebuiltPath(prebuilt, name);
    std::error_code failure;
    fs::create_directories(fs::path(made.output).parent_path(), failure);
    if (failure)
    {
        fail("cannot create the folder '" + goal.generic_string() + "': " + failure.message());
        return 1;
    }
    if (!buildSources(made) || !copyRest(own, goal))
    {
        return 1;
    }
    prebuilt.libraries[name] = {.hash = fileHash(made.output), .usesCpp = std::ranges::any_of(made.cSources, isCppSource)};
    prebuilt.settings.insert(prebuilt.settings.end(), settings.begin(), settings.end());
    std::ranges::sort(prebuilt.settings);
    prebuilt.settings.erase(std::ranges::unique(prebuilt.settings).begin(), prebuilt.settings.end());
    // The project of those who use the package can always get the libraries again.
    std::ofstream(goal / ".gitignore", std::ios::binary) << "/" << LibraryFolder << "/\n";
    if (!writeList(goal, prebuilt))
    {
        return 1;
    }
    std::cout << std::format("Packed '{}' for {} into '{}'.\n", own.name, name, goal.generic_string());
    return 0;
}

} // namespace tempra
