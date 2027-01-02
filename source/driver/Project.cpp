#include "driver/Project.h"

#include "c/Compile.h"
#include "driver/Build.h"
#include "driver/Packages.h"
#include "driver/Prebuilt.h"

#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/GlobPattern.h>

#include <algorithm>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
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
            output.source =
                output.source.empty() ? usualSource(output.kind == OutputKind::Executable ? "main" : output.name) : inFolder(output.source);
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

    bool wrong(const std::string& message, const std::string& help = {}) const
    {
        return fail((folder / "project.tempra").generic_string() + ": " + sentence(message), help);
    }

    std::string inFolder(const std::string& path) const
    {
        const std::string whole = (folder / path).lexically_normal().generic_string();
        return whole.ends_with('/') && whole.size() > 1 ? whole.substr(0, whole.size() - 1) : whole;
    }

    /// The file with this name in the folder for the code. It is one in Tempra, unless there is only one in C or C++.
    std::string usualSource(const std::string& name) const
    {
        const std::string start = (project.sourceFolder / name).generic_string();
        for (const char* const ending : {".tempra", ".cpp", ".cc", ".cxx", ".c", ".mm", ".m"})
        {
            std::error_code failure;
            if (fs::is_regular_file(start + ending, failure))
            {
                return start + ending;
            }
        }
        return start + ".tempra";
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
                return wrong(std::format("'{}' cannot be the name of {}", value, name == "name" ? "a project" : "an output"),
                    "use only letters, digits, '-' and '_'");
            }
            if (name == "name")
            {
                project.name = value;
                return true;
            }
            if (std::ranges::contains(project.outputs, value, &ProjectOutput::name))
            {
                return wrong("two outputs have the name '" + value + "'", "give one of them another name");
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
                return wrong("a package cannot have the name '" + value + "', because no import could use it",
                    "use letters, digits and '_', and no word of the language");
            }
            if (std::ranges::contains(project.packages, value, &ProjectPackage::name))
            {
                return wrong("two packages have the name '" + value + "'", "remove one of them");
            }
            project.packages.push_back({.name = value, .path = {}});
        }
        else if (name == "path")
        {
            project.packages.back().path = inFolder(value);
        }
        else if (name == "address")
        {
            project.packages.back().address = value;
        }
        else if (name == "packageVersion")
        {
            project.packages.back().version = value;
        }
        else if (name == "packageFolder")
        {
            project.packages.back().folder = value;
        }
        else if (name == "commit")
        {
            project.packages.back().commit = value;
        }
        else if (name == "hash")
        {
            project.packages.back().hash = value;
        }
        else if (name == "prebuilt")
        {
            project.packages.back().prebuilt = value;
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
        else if (name == "cStandard" || name == "cppStandard")
        {
            const bool isCpp = name == "cppStandard";
            if (!value.empty() && !isStandard(value, isCpp))
            {
                return wrong(std::format("there is no version '{}' of {}", value, isCpp ? "C++" : "C"),
                    std::format("write '{} = \"{}\"', for example", name, isCpp ? "c++20" : "c17"));
            }
            (isCpp ? project.standards.cpp : project.standards.c) = value;
        }
        else if (name == "part")
        {
            project.groups.emplace_back().standards = project.standards;
        }
        else if (name == "partFile")
        {
            return addFiles(value, project.groups.back().files);
        }
        else if (name == "partIncludeFolder")
        {
            project.groups.back().includePaths.push_back(inFolder(value));
        }
        else if (name == "partDefinition")
        {
            project.groups.back().defines.push_back(value);
        }
        else if (name == "partOption")
        {
            // A project may not start anything, so there are no plugins.
            if (!(value.starts_with("-f") || value.starts_with("-m") || value.starts_with("-std=")) || value.starts_with("-mllvm") ||
                value.contains("plugin"))
            {
                return wrong(
                    "a part cannot have the option '" + value + "'", "only options that start with '-f', '-m' or '-std=' are allowed");
            }
            project.groups.back().flags.push_back(value);
        }
        else if (name == "loadsLibraries")
        {
            project.loadsLibraries = value == "true";
        }
        else if (name == "warnings")
        {
            project.warnings = warningLevelOf(value).value_or(WarningLevel::Usual);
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
        else if (name == "cpu")
        {
            project.outputs.back().processor = value;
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
        // Most of them are in the library, and not here.
        const bool isPrebuilt = !project.prebuilts.empty();
        const bool isDeep = whole.parent_path().filename() == "**";
        const fs::path start = isDeep ? whole.parent_path().parent_path() : whole.parent_path();
        if (start.generic_string().contains('*'))
        {
            return wrong("only the last part of '" + path + "' can have a '*'",
                "write one pattern for each folder, as in 'source/*.c', or 'source/**/*.c' for all folders in it");
        }
        if (!pattern.contains('*'))
        {
            if (!isPrebuilt || !isInPrebuilt(path))
            {
                files.push_back(whole.generic_string());
            }
            return true;
        }
        llvm::Expected<llvm::GlobPattern> glob = llvm::GlobPattern::create(pattern);
        if (!glob)
        {
            return wrong("'" + path + "' is not a pattern for files: " + llvm::toString(glob.takeError()));
        }
        std::vector<std::string> found;
        std::error_code failure;
        const auto look = [&](auto at)
        {
            for (; !failure && at != decltype(at)(); at.increment(failure))
            {
                // Headers are only read by the others, and macOS would refuse them.
                const std::string ending = at->path().extension().string();
                const bool isHeader = ending == ".h" || ending == ".hh" || ending == ".hpp" || ending == ".hxx" || ending == ".inl";
                if (!isHeader && !(isPrebuilt && isInPrebuilt(at->path().generic_string())) && at->is_regular_file(failure) &&
                    glob->match(at->path().filename().string()))
                {
                    found.push_back(at->path().generic_string());
                }
            }
        };
        if (isDeep)
        {
            look(fs::recursive_directory_iterator(start, failure));
        }
        else
        {
            look(fs::directory_iterator(start, failure));
        }
        if (found.empty() && !isPrebuilt)
        {
            return wrong("there are no files '" + path + "'", "check the path, which starts at the folder of 'project.tempra'");
        }
        std::ranges::sort(found); // Each system has another order.
        files.insert(files.end(), found.begin(), found.end());
        return true;
    }
};

/// Reads the packages of a project, and what those need themselves.
class PackageReader
{
public:
    PackageReader(const TargetOptions& target, ProjectGraph& graph) : target(target), graph(graph) {}

    bool read()
    {
        graph.files.push_back(graph.project.folder / "project.tempra");
        graph.packages.push_back({.name = "", .mainModule = graph.project.name, .folder = graph.project.sourceFolder});
        // What the project lists comes first, because it decides for everybody.
        if (!addPackagesOf(graph.project, graph.packages.front()))
        {
            return false;
        }
        for (size_t i = 0; i < all.size(); ++i)
        {
            if (!addPackagesOf(all[i].project, *all[i].package))
            {
                return false;
            }
        }
        for (const Known& each : all)
        {
            addParts(each.project);
            graph.used.push_back(
                {.name = each.package->name, .version = each.project.version, .path = each.project.folder.generic_string()});
        }
        return true;
    }

private:
    struct Known
    {
        Project project;
        Package* package = nullptr;
        fs::path folder;
        std::string user{}; ///< The package that brought it along. Empty if that was the project.
    };

    const TargetOptions& target;
    ProjectGraph& graph;
    std::deque<Known> all;

    bool addPackagesOf(const Project& user, Package& package)
    {
        for (const ProjectPackage& listed : user.packages)
        {
            Package* const found = find(listed, package);
            if (found == nullptr)
            {
                return false;
            }
            package.dependencies[listed.name] = found;
        }
        return true;
    }

    /// The package that somebody lists. Null after an error.
    Package* find(const ProjectPackage& listed, const Package& user)
    {
        std::error_code failure;
        const bool isOfProject = &user == &graph.packages.front();
        const auto chosen =
            isOfProject ? all.end() : std::ranges::find_if(all, [&](const Known& each) { return each.package->name == listed.name; });
        if (!fs::is_regular_file(fs::path(listed.path) / "project.tempra", failure))
        {
            if (chosen != all.end())
            {
                return chosen->package;
            }
            const std::string help = isOfProject && !listed.address.empty() ? "'tempra update --missing' gets it"
                : isOfProject                                               ? "check its 'path' in 'project.tempra'"
                              : "add '" + listed.name + "' to this project, or tell the authors of '" + user.name + "'";
            fail(std::format("the package '{}' has no file '{}/project.tempra'", listed.name, listed.path), help);
            return nullptr;
        }
        fs::path folder = fs::weakly_canonical(listed.path, failure);
        if (const auto known = std::ranges::find(all, folder, &Known::folder); known != all.end())
        {
            return known->package;
        }
        Known made{.project = {}, .folder = std::move(folder), .user = user.name};
        graph.files.push_back(fs::path(listed.path) / "project.tempra");
        if (!readProject(listed.path, target, made.project, false))
        {
            return nullptr;
        }
        if (chosen != all.end() && chosen->project.name == made.project.name)
        {
            return chosen->package; // The project may want another version.
        }
        if (!listed.hash.empty() && contentHash(listed.path) != listed.hash)
        {
            fail(std::format("the files in '{}' were changed, and no longer fit the 'hash' of the package '{}' in 'project.tempra'",
                     listed.path, listed.name),
                std::format(
                    "'tempra update {} --force' brings back the original files. To keep the changes, remove the 'hash'", listed.name));
            return nullptr;
        }
        for (const Known& other : all)
        {
            if (other.project.name != made.project.name)
            {
                continue;
            }
            if (contentHash(other.folder) == contentHash(made.folder))
            {
                return other.package;
            }
            // Two copies of a library in C would have the same names in one program.
            if (hasFiles(other.project) || hasFiles(made.project))
            {
                const auto nameOf = [](const std::string& name) { return name.empty() ? "this project" : "'" + name + "'"; };
                const std::string versions = other.project.version == made.project.version
                    ? "different files"
                    : std::format("versions {} and {}", other.project.version, made.project.version);
                fail(
                    std::format("{} and {} use {} of the package '{}'", nameOf(other.user), nameOf(made.user), versions, made.project.name),
                    isOfProject ? "use the same version for both" : "add it to this project, and then both use the one that stands there");
                return nullptr;
            }
        }
        // Inside of a package, names mean what that package says.
        graph.packages.push_back({.name = isOfProject ? listed.name : user.name + "." + listed.name,
            .mainModule = made.project.name,
            .folder = made.project.sourceFolder});
        made.package = &graph.packages.back();
        return all.emplace_back(std::move(made)).package;
    }

    static bool hasFiles(const Project& project)
    {
        const ProjectOutput* const library = libraryOf(project);
        return !project.prebuilts.empty() || !project.files.empty() ||
            (library != nullptr && (!library->files.empty() || isCSource(library->source)));
    }

    void addParts(const Project& package)
    {
        Project& project = graph.project;
        const auto append = [](std::vector<std::string>& list, const std::vector<std::string>& more) {
            std::ranges::copy_if(
                more, std::back_inserter(list), [&](const std::string& each) { return !std::ranges::contains(list, each); });
        };
        const ProjectOutput* const library = libraryOf(package);
        std::vector<std::string> files;
        if (library != nullptr && isCSource(library->source) && package.prebuilts.empty())
        {
            append(files, {library->source});
        }
        for (const ProjectParts* parts : {static_cast<const ProjectParts*>(&package), static_cast<const ProjectParts*>(library)})
        {
            if (parts != nullptr)
            {
                append(files, parts->files);
                append(project.libraries, parts->libraries);
                append(project.frameworks, parts->frameworks);
            }
        }
        project.packageFiles.insert(files.begin(), files.end());
        if (package.standards == project.standards)
        {
            append(project.files, files);
        }
        else if (!files.empty())
        {
            SourceGroup& group = project.groups.emplace_back();
            group.files = std::move(files);
            group.standards = package.standards;
        }
        append(project.includeFolders, package.includeFolders);
        append(project.definitions, package.definitions);
        for (const SourceGroup& group : package.groups)
        {
            project.groups.push_back(group);
            project.packageFiles.insert(group.files.begin(), group.files.end());
        }
        project.prebuilts.insert(project.prebuilts.end(), package.prebuilts.begin(), package.prebuilts.end());
        project.loadsLibraries |= package.loadsLibraries;
    }
};

bool writeFile(const fs::path& path, std::string_view text)
{
    std::ofstream stream(path, std::ios::binary);
    stream << text;
    return stream.good() || fail("cannot write '" + path.generic_string() + "'");
}

} // namespace

const ProjectOutput* libraryOf(const Project& project)
{
    const ProjectOutput* found = nullptr;
    for (const ProjectOutput& output : project.outputs)
    {
        if (output.kind == OutputKind::StaticLibrary || output.kind == OutputKind::SharedLibrary)
        {
            if (output.name == project.name)
            {
                return &output;
            }
            if (found != nullptr)
            {
                return nullptr;
            }
            found = &output;
        }
    }
    return found;
}

bool isImportName(std::string_view name)
{
    return isPlainName(name) && !name.contains('-') && !llvm::isDigit(name[0]) && keywordKind(name) == TokenKind::Name && name != "std";
}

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

bool readProject(const fs::path& folder, const TargetOptions& target, Project& project, bool isOwn)
{
    Options options;
    options.source = (folder / "project.tempra").generic_string();
    options.target = target;
    options.warnings = isOwn ? WarningLevel::Usual : WarningLevel::None;
    if (Prebuilt prebuilt; readPrebuilt(folder, prebuilt))
    {
        project.prebuilts.push_back(std::move(prebuilt));
    }
    Analysis analysis;
    return analyze(options, analysis) && ProjectReader(folder, project).read(analysis.program.project);
}

bool loadProject(const fs::path& folder, const TargetOptions& target, ProjectGraph& graph)
{
    return readProject(folder, target, graph.project) && PackageReader(target, graph).read();
}

bool openProject(const fs::path& start, const TargetOptions& target, ProjectGraph& graph)
{
    const std::optional<fs::path> folder = findProject(start);
    if (!folder)
    {
        return fail("this folder is not part of a project, and no file was given",
            "name a file, as in 'tempra run main.tempra', go to a folder with a 'project.tempra', or create a project with 'tempra new "
            "<folder>'");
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
    made.target.processor = options.target.processor.empty() ? output.processor : options.target.processor;
    made.quietSources = project.packageFiles;
    made.isDynamic = options.isDynamic || project.loadsLibraries;
    made.warnings = options.warnings.value_or(project.warnings);
    const auto append = [](std::vector<std::string>& all, const std::vector<std::string>& more)
    { all.insert(all.end(), more.begin(), more.end()); };
    append(made.includePaths, project.includeFolders);
    append(made.defines, project.definitions);
    if (made.standards.c.empty())
    {
        made.standards.c = project.standards.c;
    }
    if (made.standards.cpp.empty())
    {
        made.standards.cpp = project.standards.cpp;
    }
    if (isCSource(output.source))
    {
        made.cSources.push_back(output.source);
    }
    if (output.kind != OutputKind::Object)
    {
        for (const ProjectParts* parts : {static_cast<const ProjectParts*>(&output), static_cast<const ProjectParts*>(&project)})
        {
            for (const std::string& file : parts->files)
            {
                if (file != output.source)
                {
                    (isCSource(file) ? made.cSources : made.objects).push_back(file);
                }
            }
            append(made.libraries, parts->libraries);
            append(made.frameworks, parts->frameworks);
        }
        for (const SourceGroup& group : project.groups)
        {
            SourceGroup& own = made.groups.emplace_back(group);
            own.files.clear();
            for (const std::string& file : group.files)
            {
                (isCSource(file) ? own.files : made.objects).push_back(file);
            }
            append(made.cSources, own.files);
        }
        made.prebuilts = project.prebuilts;
        // They are made for the C library of the system where the program runs.
        made.isDynamic |= !made.prebuilts.empty() && llvm::Triple(tripleOf(made)).isOSLinux();
    }
    addSystemParts(made);
    chooseLibrary(made);
    return made;
}

namespace
{

/// The files of a new project, by their paths in its folder.
using NewFiles = std::vector<std::pair<std::string, std::string>>;

NewFiles filesInTempra(const std::string& name, bool isLibrary)
{
    if (!isLibrary)
    {
        return {{"project.tempra", std::format("Project project = Project\n{{\n    name = \"{}\",\n}};\n", name)},
            {"source/main.tempra", "import std.console;\n\nvoid main()\n{\n    console.printLine(\"Hello, world\");\n}\n"}};
    }
    return {{"project.tempra",
                std::format(
                    "Project project = Project\n{{\n    name = \"{0}\",\n    outputs = [Output {{ name = \"{0}\", kind = .StaticLibrary "
                    "}}],\n}};\n",
                    name)},
        {"source/" + name + ".tempra",
            "/// Adds two numbers.\npublic int32 addNumbers(int32 first, int32 second)\n{\n    return first + second;\n}\n\n"
            "test \"adding numbers\"\n{\n    expect(addNumbers(2, 3) == 5);\n}\n"}};
}

NewFiles filesInC(const std::string& name, bool isLibrary, bool isCpp)
{
    const std::string ending = isCpp ? "cpp" : "c";
    const std::string outputs = isLibrary ? std::format("    outputs = [Output {{ name = \"{}\", kind = .StaticLibrary }}],\n", name) : "";
    const std::string project = std::format(
        "Project project = Project\n{{\n    name = \"{}\",\n{}    {} = \"{}\",\n    files = [\"source/**/*.{}\"],\n    includeFolders = "
        "[\"source\"],\n}};\n",
        name, outputs, isCpp ? "cppStandard" : "cStandard", isCpp ? "c++23" : "c17", ending);
    if (isLibrary)
    {
        const std::string header = isCpp ? "#pragma once\n\n/// Adds two numbers.\nint addNumbers(int first, int second);\n"
                                         : "#pragma once\n\n#ifdef __cplusplus\nextern \"C\"\n{\n#endif\n\n/// Adds two numbers.\nint "
                                           "addNumbers(int first, int second);\n\n#ifdef __cplusplus\n}\n#endif\n";
        const std::string headerName = name + (isCpp ? ".hpp" : ".h");
        return {{"project.tempra", project}, {"source/" + headerName, header},
            {"source/" + name + "." + ending,
                std::format("#include \"{}\"\n\nint addNumbers(int first, int second)\n{{\n    return first + second;\n}}\n", headerName)}};
    }
    return {{"project.tempra", project},
        {"source/main." + ending,
            isCpp ? "#include <iostream>\n\nint main()\n{\n    std::cout << \"Hello, world\\n\";\n    return 0;\n}\n"
                  : "#include <stdio.h>\n\nint main(void)\n{\n    printf(\"Hello, world\\n\");\n    return 0;\n}\n"}};
}

} // namespace

int createProject(const std::vector<std::string>& arguments)
{
    bool isLibrary = false;
    bool isC = false;
    bool isCpp = false;
    std::vector<std::string> names;
    for (const std::string& argument : arguments)
    {
        isLibrary |= argument == "--library";
        isC |= argument == "--c";
        isCpp |= argument == "--cpp";
        if (argument != "--library" && argument != "--c" && argument != "--cpp")
        {
            names.push_back(argument);
        }
    }
    if (names.size() != 1 || names[0].starts_with("-") || (isC && isCpp))
    {
        fail("'tempra new' needs the name of a new folder",
            "write 'tempra new <folder>', with '--library' in front of the folder for a library, and '--c' or '--cpp' for one in C or C++");
        return 2;
    }
    const fs::path folder(names[0]);
    const std::string name = folder.filename().string();
    if (isLibrary ? !isImportName(name) : !isPlainName(name))
    {
        fail(std::format("'{}' cannot be the name of a {}", name, isLibrary ? "library" : "project"),
            isLibrary ? "other projects import it by its name, so use letters, digits and '_', and no word of the language"
                      : "use only letters, digits, '-' and '_'");
        return 2;
    }
    std::error_code failure;
    if (fs::exists(folder, failure))
    {
        fail("'" + folder.generic_string() + "' already exists", "choose another name, or go there and write a 'project.tempra'");
        return 1;
    }
    fs::create_directories(folder / "source", failure);
    NewFiles files = isC || isCpp ? filesInC(name, isLibrary, isCpp) : filesInTempra(name, isLibrary);
    files.emplace_back(".gitignore", isC || isCpp ? "/build/\n/.cache/\n" : "/build/\n");
    if (!std::ranges::all_of(files, [&](const auto& file) { return writeFile(folder / file.first, file.second); }))
    {
        return 1;
    }
    const std::string_view next = !isLibrary ? "run" : isC || isCpp ? "build" : "test";
    std::cout << std::format("Made '{}'. Go there and use 'tempra {}'.\n", folder.generic_string(), next);
    return 0;
}

} // namespace tempra
