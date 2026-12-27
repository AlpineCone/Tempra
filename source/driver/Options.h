#pragma once

#include "backend/Target.h"
#include "c/Clang.h"
#include "text/Diagnostics.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace tempra
{

struct Package;

/// Files in C with settings of their own. See `Part` in `library/std/projects.tempra`.
struct SourceGroup
{
    std::vector<std::string> files;
    std::vector<std::string> includePaths;
    std::vector<std::string> defines;
    std::vector<std::string> flags;
    CStandards standards;
};

/// The files in C of a package, compiled by somebody else. `prebuilt.txt` in its folder describes them.
struct Prebuilt
{
    struct Library
    {
        std::string hash; ///< Of the file.
        bool usesCpp = false;
    };

    std::string name; ///< That of the package.
    std::string folder;
    std::map<std::string, Library> libraries; ///< By the names of their targets.
    std::vector<std::string> settings; ///< Patterns for macros that would have changed the files.
};

/// What the user asks for on the command line.
struct Options
{
    std::string source; ///< The file where the program starts. If that is one of C, it stands in `cSources` too.
    const Package* package = nullptr; ///< Where the imports lead in a project.
    std::string output;
    std::vector<std::string> outputNames; ///< Those of a project that are asked for.
    std::string targetName; ///< As it was given.
    TargetOptions target;
    std::string sysroot;
    std::string linkerScript;
    std::string runner; ///< An emulator that runs the program.
    std::vector<std::string> cSources;
    std::set<std::string> quietSources; ///< Those of `cSources` whose warnings nobody here can fix.
    std::vector<SourceGroup> groups; ///< Their files stand in `cSources` too.
    std::vector<Prebuilt> prebuilts; ///< `usePrebuilts` finds their libraries.
    std::vector<std::string> objects; ///< Also libraries that have a path.
    std::vector<std::string> wholeLibraries; ///< Those of the packages, from which every object file is taken.
    std::vector<std::string> libraries; ///< Names, as in `-lm`.
    std::vector<std::string> frameworks;
    std::vector<std::string> includePaths;
    std::vector<std::string> defines;
    CStandards standards;
    std::vector<std::string> programArguments;
    bool isStripped = false;
    /// Whether the program for Linux uses the C library of the system where it runs.
    bool isDynamic = false;
    std::string givenTriple; ///< Before `chooseLibrary` changed the one in `target`.
    bool usesCpp = false; ///< Whether the program imports headers of C++.
    bool isSelfContained = false; ///< Whether nothing comes from the system where the program is built.
    bool hasConsole = true;
    std::optional<WarningLevel> warnings; ///< Without one, the project decides.
    bool warningsAreErrors = false;
    bool showsProgress = true; ///< Whether each file is named when it is compiled.
    bool isForEditor = false; ///< Whether someone wants to read the comments of C headers.
};

/// Prints an error, and what helps on a line of its own. Always returns false.
bool fail(const std::string& message, const std::string& help = {});

/// Whether messages for people can have colors: on a terminal, unless the user does not want them.
bool showsColors();

/// While this lives, the errors of this thread are kept in it, and not printed.
class KeptErrors
{
public:
    KeptErrors();
    ~KeptErrors();
    KeptErrors(const KeptErrors&) = delete;
    KeptErrors& operator=(const KeptErrors&) = delete;

    std::string text;

private:
    KeptErrors* const outer;
};

/// Reads a whole file. Returns false if that is not possible.
bool readFile(const std::string& path, std::string& text);

/// Whether the name of a file has one of these endings.
bool hasEnding(const std::string& path, std::initializer_list<std::string_view> endings);

/// `none`, `usual` or `all`.
std::optional<WarningLevel> warningLevelOf(const std::string& name);

/// `x64-windows` or `windows-x64` and the like, or a triple as other compilers use it.
std::string fullTriple(const std::string& name);

/// Adds what the static libraries among the objects need from the system.
void addSystemParts(Options& options);

/// Decides where the C library comes from. Everything else has to be known before.
void chooseLibrary(Options& options);

/// Makes sure that the parts of the options fit together.
bool checkOptions(const Options& options);

/// Reads the arguments of a command. With `runs`, what follows the file is for the program.
/// Without a file, the command is for the project in this folder.
bool parseOptions(const std::vector<std::string>& arguments, bool runs, Options& options);

std::string tripleOf(const Options& options);
COptions cOptions(const Options& options);

/// The same for the files of a group.
COptions cOptions(const Options& options, const SourceGroup& group);

} // namespace tempra
