#pragma once

#include "driver/Options.h"
#include "semantic/Module.h"

#include <deque>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace tempra
{

/// What an output, a project or both of them need. See `library/std/projects.tempra`. All
/// paths are ready to be used.
struct ProjectParts
{
    std::vector<std::string> files;
    std::vector<std::string> libraries;
    std::vector<std::string> frameworks;
};

struct ProjectOutput : ProjectParts
{
    std::string name;
    OutputKind kind = OutputKind::Executable;
    std::string source;
    std::string processor;
    std::string linkerScript;
    bool hasConsole = true;
};

struct ProjectPackage
{
    std::string name;
    std::string path;
    std::string address{};
    std::string version{};
    std::string folder{};
    std::string commit{};
    std::string hash{};
    std::string prebuilt{}; ///< The number that Git has for the folder of the sources. Empty if those are here.
};

struct Project : ProjectParts
{
    std::filesystem::path folder;
    std::string name;
    std::string version;
    std::filesystem::path sourceFolder;
    std::vector<ProjectOutput> outputs;
    std::vector<ProjectPackage> packages;
    std::vector<std::string> targets;
    std::vector<std::string> includeFolders;
    std::vector<std::string> definitions;
    CStandards standards;
    std::vector<SourceGroup> groups; ///< Also those of the packages.
    std::vector<Prebuilt> prebuilts; ///< Its own, or those of the packages.
    bool loadsLibraries = false;
    WarningLevel warnings = WarningLevel::Usual;
    std::set<std::string> packageFiles; ///< Those of `files` that belong to a package.
};

/// A package that a project uses, also through another one.
struct UsedPackage
{
    std::string name; ///< With that of the package that needs it in front, as in `game.sdl`.
    std::string version;
    std::string path;
};

/// A project together with what its packages need.
struct ProjectGraph
{
    Project project;
    std::vector<UsedPackage> used;
    std::deque<Package> packages; ///< The first one is the project.
    std::vector<std::filesystem::path> files; ///< Each `project.tempra` that was read.
};

/// The output that has everything others can import. Null if it is not clear which one that is.
const ProjectOutput* libraryOf(const Project& project);

/// The folder with `project.tempra` that a folder belongs to, if there is one.
std::optional<std::filesystem::path> findProject(const std::filesystem::path& start);

/// Reads only what stands in the `project.tempra` of a folder. Prints what is wrong with it, without
/// warnings if somebody else wrote it.
bool readProject(const std::filesystem::path& folder, const TargetOptions& target, Project& project, bool isOwn = true);

/// Reads the project in a folder and its packages, for one target. Prints what is wrong with it.
bool loadProject(const std::filesystem::path& folder, const TargetOptions& target, ProjectGraph& graph);

/// The same for the project that a folder belongs to.
bool openProject(const std::filesystem::path& start, const TargetOptions& target, ProjectGraph& graph);

/// What the command line and the project ask for together.
Options optionsFor(const Options& options, const ProjectGraph& graph, const ProjectOutput& output);

/// Makes the folder of a new project.
int createProject(const std::vector<std::string>& arguments);

/// Whether a package can be imported with this name.
bool isImportName(std::string_view name);

} // namespace tempra
