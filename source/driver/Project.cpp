#include "driver/Project.h"

#include "c/Compile.h"
#include "driver/Build.h"

#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/GlobPattern.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/SHA256.h>

#include <algorithm>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <utility>

namespace tempra
{

namespace
{

namespace fs = std::filesystem;

bool isPlainName(std::string_view name)
{
    return !name.empty() && std::ranges::all_of(name, [](char c) { return llvm::isAlnum(c) || c == '_' || c == '-'; });
}

/// Whether a package can be imported with this name.
bool isImportName(std::string_view name)
{
    return isPlainName(name) && !name.contains('-') && !llvm::isDigit(name[0]) && keywordKind(name) == TokenKind::Name && name != "std";
}

/// Turns what `std.projects` wrote about a project into the project.
class ProjectReader
{
public:
    ProjectReader(const fs::path& folder, Project& project) : folder(folder), project(project) {}

    bool read(std::string_view text)
    {
        project.folder = folder;
        while (!text.empty())
        {
            const std::string_view name = next(text);
            if (!accept(name, std::string(next(text))))
            {
                return false;
            }
        }
        if (project.outputs.empty())
        {
            project.outputs.emplace_back().name = project.name;
        }
        for (ProjectOutput& output : project.outputs)
        {
            const std::string own = output.kind == OutputKind::Executable ? "main.tempra" : output.name + ".tempra";
            output.source = output.source.empty() ? (project.sourceFolder / own).generic_string() : inFolder(output.source);
        }
        return true;
    }

private:
    const fs::path& folder;
    Project& project;

    static std::string_view next(std::string_view& text)
    {
        const size_t end = text.find('\0');
        const std::string_view found = text.substr(0, end);
        text.remove_prefix(end + 1);
        return found;
    }

    bool wrong(const std::string& message) const { return fail((folder / "project.tempra").generic_string() + ": " + message); }

    std::string inFolder(const std::string& path) const
    {
        const std::string whole = (folder / path).lexically_normal().generic_string();
        return whole.ends_with('/') && whole.size() > 1 ? whole.substr(0, whole.size() - 1) : whole;
    }

    bool accept(std::string_view name, std::string value)
    {
        // Those of the project come first.
        const bool isOfOutput = !project.outputs.empty();
        ProjectParts& parts = isOfOutput ? static_cast<ProjectParts&>(project.outputs.back()) : project;
        if (name == "name" || name == "output")
        {
            if (!isPlainName(value))
            {
                return wrong(std::format(
                    "the name of {} has letters, digits, '-' and '_', and not '{}'", name == "name" ? "a project" : "an output", value));
            }
            if (name == "name")
            {
                project.name = value;
                return true;
            }
            if (std::ranges::contains(project.outputs, value, &ProjectOutput::name))
            {
                return wrong("two outputs have the name '" + value + "'");
            }
            project.outputs.emplace_back().name = value;
            return true;
        }
        if (name == "file")
        {
            return addFiles(value, parts.files);
        }
        if (name == "package")
        {
            if (!isImportName(value))
            {
                return wrong("a package cannot be imported with the name '" + value + "'");
            }
            if (std::ranges::contains(project.packages, value, &ProjectPackage::name))
            {
                return wrong("two packages have the name '" + value + "'");
            }
            project.packages.push_back({.name = value, .path = {}, .hash = {}});
        }
        else if (name == "path")
        {
            project.packages.back().path = inFolder(value);
        }
        else if (name == "hash")
        {
            project.packages.back().hash = value;
        }
        else if (name == "version")
        {
            project.version = value;
        }
        else if (name == "sourceFolder")
        {
            project.sourceFolder = inFolder(value);
        }
        else if (name == "target")
        {
            project.targets.push_back(value);
        }
        else if (name == "library")
        {
            parts.libraries.push_back(value);
        }
        else if (name == "framework")
        {
            parts.frameworks.push_back(value);
        }
        else if (name == "includeFolder")
        {
            project.includeFolders.push_back(inFolder(value));
        }
        else if (name == "definition")
        {
            project.definitions.push_back(value);
        }
        else if (name == "loadsLibraries")
        {
            project.loadsLibraries = value == "true";
        }
        else if (name == "kind")
        {
            project.outputs.back().kind = value == "static-library" ? OutputKind::StaticLibrary
                : value == "shared-library"                         ? OutputKind::SharedLibrary
                : value == "object"                                 ? OutputKind::Object
                                                                    : OutputKind::Executable;
        }
        else if (name == "source")
        {
            project.outputs.back().source = value;
        }
        else if (name == "hasConsole")
        {
            project.outputs.back().hasConsole = value == "true";
        }
        else if (name == "linkerScript" && !value.empty())
        {
            project.outputs.back().linkerScript = inFolder(value);
        }
        return true;
    }

    /// A path, or all files in a folder whose names match.
    bool addFiles(const std::string& path, std::vector<std::string>& files)
    {
        const fs::path whole(inFolder(path));
        const std::string pattern = whole.filename().string();
        if (whole.parent_path().generic_string().contains('*'))
        {
            return wrong("only the last part of '" + path + "' can have a '*'");
        }
        if (!pattern.contains('*'))
        {
            files.push_back(whole.generic_string());
            return true;
        }
        llvm::Expected<llvm::GlobPattern> glob = llvm::GlobPattern::create(pattern);
        if (!glob)
        {
            return wrong("'" + path + "' is not a pattern for files: " + llvm::toString(glob.takeError()));
        }
        std::vector<std::string> found;
        std::error_code failure;
        for (fs::directory_iterator at(whole.parent_path(), failure), end; !failure && at != end; at.increment(failure))
        {
            if (at->is_regular_file(failure) && glob->match(at->path().filename().string()))
            {
                found.push_back(at->path().generic_string());
            }
        }
        if (found.empty())
        {
            return wrong("there are no files '" + path + "'");
        }
        std::ranges::sort(found); // Each system has another order.
        files.insert(files.end(), found.begin(), found.end());
        return true;
    }
};

bool readProject(const fs::path& folder, const TargetOptions& target, Project& project)
{
    Options options;
    options.source = (folder / "project.tempra").generic_string();
    options.target = target;
    Analysis analysis;
    return analyze(options, analysis) && ProjectReader(folder, project).read(analysis.program.project);
}

/// A number for the content of all files in a folder.
std::string hashOf(const fs::path& folder)
{
    std::map<std::string, std::string> files;
    std::error_code failure;
    for (fs::recursive_directory_iterator at(folder, failure), end; !failure && at != end; at.increment(failure))
    {
        if (at.depth() == 0 && at->path().filename() == "build")
        {
            at.disable_recursion_pending(); // Somebody built the package here.
        }
        else if (at->is_regular_file(failure))
        {
            std::ifstream file(at->path(), std::ios::binary);
            std::string text(std::istreambuf_iterator<char>(file), {});
            // Git may write other ends of lines on Windows.
            std::erase(text, '\r');
            files[at->path().lexically_relative(folder).generic_string()] = std::move(text);
        }
    }
    llvm::SHA256 hash;
    for (const auto& [name, text] : files)
    {
        hash.update(std::format("{} {}\n", name, text.size()));
        hash.update(text);
    }
    return llvm::toHex(hash.final(), true);
}

/// Reads the packages of a project, which must list all that they need themselves.
bool addPackages(const TargetOptions& target, ProjectGraph& graph)
{
    Project& project = graph.project;
    graph.packages.push_back({.name = "", .mainModule = project.name, .folder = project.sourceFolder});
    std::deque<Project> packages;
    for (const ProjectPackage& listed : project.packages)
    {
        std::error_code failure;
        if (!fs::is_regular_file(fs::path(listed.path) / "project.tempra", failure))
        {
            return fail(std::format("the package '{}' has no file '{}/project.tempra'", listed.name, listed.path));
        }
        if (!listed.hash.empty() && hashOf(listed.path) != listed.hash)
        {
            return fail(std::format(
                "the files in '{}' are not those that 'project.tempra' names with the hash of the package '{}'", listed.path, listed.name));
        }
        Project& package = packages.emplace_back();
        if (!readProject(listed.path, target, package))
        {
            return false;
        }
        graph.packages.push_back({.name = listed.name, .mainModule = package.name, .folder = package.sourceFolder});
    }
    const auto packageOf = [&](const std::string& name)
    { return std::ranges::find(graph.packages.begin() + 1, graph.packages.end(), name, &Package::name); };
    for (const ProjectPackage& listed : project.packages)
    {
        graph.packages.front().dependencies[listed.name] = &*packageOf(listed.name);
    }
    for (size_t i = 0; i < packages.size(); ++i)
    {
        Package& package = graph.packages[i + 1];
        for (const ProjectPackage& needed : packages[i].packages)
        {
            const auto found = packageOf(needed.name);
            if (found == graph.packages.end())
            {
                return fail(std::format("the package '{0}' uses '{1}', which this project does not list; put 'Package {{ name = \"{1}\", "
                                        "path = \"...\" }}' into 'packages' if you want that",
                    package.name, needed.name));
            }
            package.dependencies[needed.name] = &*found;
        }
        const auto append = [](std::vector<std::string>& all, const std::vector<std::string>& more) {
            std::ranges::copy_if(more, std::back_inserter(all), [&](const std::string& each) { return !std::ranges::contains(all, each); });
        };
        append(project.files, packages[i].files);
        project.packageFiles.insert(packages[i].files.begin(), packages[i].files.end());
        append(project.libraries, packages[i].libraries);
        append(project.frameworks, packages[i].frameworks);
        append(project.includeFolders, packages[i].includeFolders);
        append(project.definitions, packages[i].definitions);
        project.loadsLibraries |= packages[i].loadsLibraries;
    }
    return true;
}

/// Runs Git, which shows its own errors.
bool runGit(const std::vector<std::string>& arguments)
{
    const llvm::ErrorOr<std::string> git = llvm::sys::findProgramByName("git");
    if (!git)
    {
        return fail("'tempra vendor' needs the program 'git', which was not found");
    }
    std::vector<llvm::StringRef> command = {"git"};
    command.insert(command.end(), arguments.begin(), arguments.end());
    return llvm::sys::ExecuteAndWait(*git, command) == 0;
}

bool writeFile(const fs::path& path, std::string_view text)
{
    std::ofstream stream(path, std::ios::binary);
    stream << text;
    return stream.good() || fail("cannot write '" + path.generic_string() + "'");
}

} // namespace

std::optional<fs::path> findProject(const fs::path& start)
{
    std::error_code failure;
    fs::path folder = fs::absolute(start, failure).lexically_normal();
    while (!failure)
    {
        if (fs::is_regular_file(folder / "project.tempra", failure))
        {
            return folder;
        }
        if (!folder.has_relative_path())
        {
            break;
        }
        failure.clear();
        folder = folder.parent_path();
    }
    return std::nullopt;
}

bool loadProject(const fs::path& folder, const TargetOptions& target, ProjectGraph& graph)
{
    return readProject(folder, target, graph.project) && addPackages(target, graph);
}

bool openProject(const fs::path& start, const TargetOptions& target, ProjectGraph& graph)
{
    const std::optional<fs::path> folder = findProject(start);
    if (!folder)
    {
        return fail("give a Tempra file, or go to a folder with a 'project.tempra'; 'tempra new <folder>' makes one");
    }
    return loadProject(*folder, target, graph);
}

Options optionsFor(const Options& options, const ProjectGraph& graph, const ProjectOutput& output)
{
    const Project& project = graph.project;
    Options made = options;
    made.package = &graph.packages.front();
    made.source = output.source;
    made.target.kind = output.kind;
    made.linkerScript = output.linkerScript.empty() ? options.linkerScript : output.linkerScript;
    made.hasConsole = options.hasConsole && output.hasConsole;
    made.quietSources = project.packageFiles;
    made.isDynamic = options.isDynamic || project.loadsLibraries;
    const auto append = [](std::vector<std::string>& all, const std::vector<std::string>& more)
    { all.insert(all.end(), more.begin(), more.end()); };
    append(made.includePaths, project.includeFolders);
    append(made.defines, project.definitions);
    if (output.kind != OutputKind::Object)
    {
        for (const ProjectParts* parts : {static_cast<const ProjectParts*>(&output), static_cast<const ProjectParts*>(&project)})
        {
            for (const std::string& file : parts->files)
            {
                (isCSource(file) ? made.cSources : made.objects).push_back(file);
            }
            append(made.libraries, parts->libraries);
            append(made.frameworks, parts->frameworks);
        }
    }
    chooseLibrary(made);
    return made;
}

int vendor(const std::vector<std::string>& arguments)
{
    if (arguments.size() < 2 || arguments.size() > 3 || std::ranges::any_of(arguments, [](const auto& text) { return text.starts_with("-"); }))
    {
        fail("write 'tempra vendor <address of a Git repository> <version> [folder in it]'; the version is a tag or a branch");
        return 2;
    }
    const std::string folder = arguments.size() == 3 ? fs::path(arguments[2]).lexically_normal().generic_string() : "";
    if (arguments.size() == 3 && (!fs::path(folder).is_relative() || folder.starts_with("..") || folder == "." || folder.ends_with("/")))
    {
        fail("'" + arguments[2] + "' is not the name of a folder in the repository");
        return 2;
    }
    const std::optional<fs::path> project = findProject(".");
    if (!project)
    {
        fail("go to the folder of a project first; 'tempra new <folder>' makes one");
        return 1;
    }
    const std::string& source = folder.empty() ? arguments[0] : folder;
    std::string name = fs::path(source).filename().string();
    if (name.ends_with(".git"))
    {
        name.resize(name.size() - 4);
    }
    std::ranges::replace_if(name, [](char c) { return !llvm::isAlnum(c) && c != '_'; }, '_');
    if (!isImportName(name))
    {
        fail("'" + source + "' does not end with the name of a library");
        return 2;
    }
    const fs::path place = *project / "libraries" / name;
    std::error_code failure;
    if (fs::exists(place, failure))
    {
        fail("'" + place.generic_string() + "' exists already; delete it first to get another version");
        return 1;
    }
    // Under another name until it is complete.
    const fs::path unfinished = place.string() + ".unfinished";
    fs::create_directories(place.parent_path(), failure);
    fs::remove_all(unfinished, failure);
    std::vector<std::string> clone = {"-c", "advice.detachedHead=false", "clone", "--quiet", "--depth", "1", "--branch", arguments[1]};
    if (!folder.empty())
    {
        // Of a repository with many libraries, only one is needed.
        clone.insert(clone.end(), {"--filter=blob:none", "--sparse"});
    }
    clone.insert(clone.end(), {"--", arguments[0], unfinished.string()});
    if (!runGit(clone) || (!folder.empty() && !runGit({"-C", unfinished.string(), "sparse-checkout", "set", folder})))
    {
        fs::remove_all(unfinished, failure);
        fail(std::format("cannot get version '{}' of '{}'", arguments[1], arguments[0]));
        return 1;
    }
    // Git marks its files as read-only, which keeps Windows from deleting them.
    for (fs::recursive_directory_iterator at(unfinished / ".git", failure), end; !failure && at != end; at.increment(failure))
    {
        std::error_code ignored;
        fs::permissions(at->path(), fs::perms::owner_write, fs::perm_options::add, ignored);
    }
    fs::remove_all(unfinished / ".git", failure);
    if (!folder.empty() && !fs::is_directory(unfinished / folder, failure))
    {
        fs::remove_all(unfinished, failure);
        fail(std::format("version '{}' of '{}' has no folder '{}'", arguments[1], arguments[0], folder));
        return 1;
    }
    failure.clear();
    fs::rename(folder.empty() ? unfinished : unfinished / folder, place, failure);
    if (!failure && !folder.empty())
    {
        fs::remove_all(unfinished, failure);
    }
    if (failure)
    {
        fail("cannot write '" + place.generic_string() + "': " + failure.message());
        return 1;
    }
    std::cout << std::format("copied it to 'libraries/{}'; ", name);
    if (fs::exists(place / "project.tempra", failure))
    {
        std::cout << std::format("add this to 'packages' in 'project.tempra':\n"
                                 "    Package {{ name = \"{0}\", path = \"libraries/{0}\", hash = \"{1}\" }}\n",
            name, hashOf(place));
    }
    else
    {
        std::cout << "it has no 'project.tempra', so add its C files to 'files' and its headers to 'includeFolders' yourself\n";
    }
    return 0;
}

int createProject(const std::vector<std::string>& arguments)
{
    const bool isLibrary = arguments.size() == 2 && arguments[0] == "--library";
    if (arguments.size() != (isLibrary ? 2u : 1u) || arguments.back().starts_with("-"))
    {
        fail("write 'tempra new <folder>', or 'tempra new --library <folder>'");
        return 2;
    }
    const fs::path folder(arguments.back());
    const std::string name = folder.filename().string();
    if (isLibrary ? !isImportName(name) : !isPlainName(name))
    {
        fail(isLibrary ? "other projects import a library by its name, so it needs one like a variable, and not '" + name + "'"
                       : "the name of a project has letters, digits, '-' and '_', and not '" + name + "'");
        return 2;
    }
    std::error_code failure;
    if (fs::exists(folder, failure))
    {
        fail("'" + folder.generic_string() + "' exists already");
        return 1;
    }
    fs::create_directories(folder / "source", failure);
    const std::string outputs = isLibrary ? std::format("    outputs = [Output {{ name = \"{}\", kind = .StaticLibrary }}],\n", name) : "";
    const std::string_view program = "import std.console;\n\nvoid main()\n{\n    console.printLine(\"Hello, world\");\n}\n";
    const std::string_view library =
        "/// Adds two numbers.\npublic int32 addNumbers(int32 first, int32 second)\n{\n    return first + second;\n}\n\n"
        "test \"adding numbers\"\n{\n    expect(addNumbers(2, 3) == 5);\n}\n";
    const bool isWritten =
        writeFile(folder / "project.tempra", std::format("Project project = Project\n{{\n    name = \"{}\",\n{}}};\n", name, outputs)) &&
        writeFile(folder / "source" / (isLibrary ? name + ".tempra" : "main.tempra"), isLibrary ? library : program) &&
        writeFile(folder / ".gitignore", "/build/\n");
    if (isWritten)
    {
        std::cout << std::format("made '{}'; go there and use 'tempra {}'\n", folder.generic_string(), isLibrary ? "test" : "run");
    }
    return isWritten ? 0 : 1;
}

} // namespace tempra
