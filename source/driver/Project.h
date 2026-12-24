#pragma once

#include "driver/Options.h"
#include "semantic/Module.h"

#include <deque>
#include <filesystem>
#include <optional>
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
    std::string linkerScript;
    bool hasConsole = true;
};

struct ProjectPackage
{
    std::string name;
    std::string path;
    std::string hash;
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
    bool loadsLibraries = false;
};

/// A project together with what its packages need.
struct ProjectGraph
{
    Project project;
    std::deque<Package> packages; ///< The first one is the project.
};

/// Reads the project that the folder belongs to, for one target. Prints what is wrong with it.
bool openProject(const std::filesystem::path& start, const TargetOptions& target, ProjectGraph& graph);

/// What the command line and the project ask for together.
Options optionsFor(const Options& options, const ProjectGraph& graph, const ProjectOutput& output);

/// Makes the folder of a new project.
int createProject(const std::vector<std::string>& arguments);

/// Copies a library from a Git repository into the folder `libraries` of the project.
int vendor(const std::vector<std::string>& arguments);

} // namespace tempra
