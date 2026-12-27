#include "c/Progress.h"
#include "driver/Build.h"
#include "driver/Clangd.h"
#include "driver/CompileCommands.h"
#include "driver/Debug.h"
#include "driver/Docs.h"
#include "driver/Explain.h"
#include "driver/Format.h"
#include "driver/Packages.h"
#include "driver/Prebuilt.h"
#include "driver/Project.h"
#include "driver/Upgrade.h"
#include "server/LanguageServer.h"

#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Signals.h>

#include <algorithm>
#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <vector>

using namespace tempra;

namespace
{

constexpr std::string_view Usage = R"(Usage: tempra <command> [options] [file]

Commands for the project in this folder, or for one Tempra file with C and C++ files, objects
and libraries, or only for C and C++ files:
  build    Build everything, or only the outputs of the project that are named
  run      Build a program and run it; what follows the file is for the program
  debug    Build a program and run it in GDB or LLDB
  test     Run the tests, or only those with the word that follows in their names
  check    Only look for errors

Other commands:
  format   Put files into the usual style; without any, those in this folder. With --check, only
           name them. With -, read one and print the result
  docs     Write a page about each module from its comments: tempra docs [folder] [-o <folder>].
           Without a folder, it reads 'source' and writes to 'docs'
  new      Make the folder of a new project: tempra new [--library] [--c | --cpp] <folder>.
           With --c or --cpp, it is written in C or C++
  add      Add a package to the project: tempra add <name>, for those in 'tempra add --list'.
           Or tempra add <git address> [folder in it] [--version <tag, branch or
           commit>], or
           tempra add <folder> for a project on this computer. Files in C and C++ come as a
           library that is compiled already, if there is one. With --sources, they come as
           source files. With --target <target>, the library for that comes too
  update   Get newer versions of the packages, or only of one: tempra update [<name> [version]].
           With --missing, get exactly those that the project lists and does not have.
           --sources and --prebuilt change between source files and libraries
  packages List what the project uses, also through other packages
  outputs  List the programs and libraries that the project builds
  compile-commands
           Write build/compile_commands.json, which tells clangd and others how the C and C++ files
           of the project are compiled. With files, print the same for those
  remove   Take a package out of the project: tempra remove <name>
  pack     Compile the C and C++ files of this package into a library that others can use:
           tempra pack [--target <target>] [-o <folder>] [--setting <macro that would change it>]
  explain  Explain an error with an example, by the name behind it: tempra explain immutable.
           Without a name, it lists all of them
  language-server
           Help an editor to understand Tempra, with the Language Server Protocol
  clangd   Help an editor to understand C and C++. This is the clangd of LLVM, with all of its options
  debug-adapter
           Help an editor to debug, with the Debug Adapter Protocol
  version  Say which version of Tempra and LLVM this is
  upgrade  Get the newest version of Tempra. With --check, only look for one
  graph    Show a function as the compiler sees it: tempra graph <file> <function>

Options:
  -O0 -O1 -O2 -O3 -Os -Oz     How much to optimize (default: -O0)
  -o <file>                   The name of the output
  --emit <kind>               executable, static-library, shared-library, object, assembly or llvm
  --target <target>           x64 or arm64, and linux, windows, macos, android or none, as in arm64-linux,
                              or web
  --cpu <name>                The oldest processor that has to run it, such as x86-64-v3, or native
                              for this one (default: all of them)
  --overflow <stop|wrap>      What a number does that gets too large (default: stop with -O0, or else wrap)
  -g                          Add debug information (always with -O0)
  --warnings <level>          none, usual or all, which adds what nothing in a file uses (default: usual)
  --warnings-as-errors        Fail if there is a warning
  --progress, --no-progress   Name each file when it is compiled, or not (default: --progress)
  --strip                     Leave out debug information and names
  --dynamic                   Use the C library of the system where the program runs (Linux)
  --no-console                Open no console for the program (Windows)
  -l<library> -I<folder> -D<name> -std=<version of C or C++, such as c++20>
  --framework <name>  --sysroot <folder>  --linker-script <file>  --runner <emulator>
)";

int showGraph(const Options& options, std::string_view name)
{
    Analysis analysis;
    const bool isGood = analyze(options, analysis);
    for (const auto& [function, graph] : analysis.middle.graphs)
    {
        if (function->name == name)
        {
            std::fputs(dump(*graph).c_str(), stdout);
        }
    }
    return isGood ? 0 : 1;
}

constexpr std::string_view Commands[] = {"build", "run", "debug", "test", "check", "format", "docs", "new", "add", "update", "packages",
    "outputs", "compile-commands", "remove", "pack", "vendor", "explain", "language-server", "clangd", "debug-adapter", "version",
    "upgrade", "graph", "help"};

/// A short answer to a command that does not exist, because the whole help would hide the mistake.
int explainUnknown(const std::string& command)
{
    if (command.ends_with(".tempra"))
    {
        fail(std::format("'{}' is a file, but a command must come first", command),
            std::format("write 'tempra run {0}' to start it, or 'tempra build {0}' to make a program", command));
        return 2;
    }
    const llvm::StringRef typed = llvm::StringRef(command).ltrim('-');
    std::string_view nearest;
    auto distance = static_cast<unsigned>((typed.size() + 1) / 3 + 1);
    for (const std::string_view each : Commands)
    {
        // The start of a command is as good as a command with a mistake.
        const bool isStart = typed.size() > 1 && each.starts_with(std::string_view(typed));
        if (const unsigned found = isStart ? 0 : typed.edit_distance(each, true, distance); found < distance)
        {
            nearest = each;
            distance = found;
        }
    }
    const std::string kind = command.starts_with("-") ? "an option in front of the command" : "a command";
    fail(std::format("'{}' is not {}", command, kind),
        nearest.empty() ? "'tempra help' lists all commands and options"
                        : std::format("did you mean 'tempra {}'? 'tempra help' lists all commands", nearest));
    return 2;
}

} // namespace

int main(int count, char** values)
{
    llvm::sys::PrintStackTraceOnErrorSignal(count > 0 ? values[0] : "");
    const std::string_view command = count > 1 ? values[1] : "";
    std::vector<std::string> arguments(values + std::min(count, 2), values + count);
    if (command == "version" || command == "--version" || command == "-v")
    {
        return showVersion();
    }
    if (command == "upgrade")
    {
        return upgrade(arguments);
    }
    if (command == "new")
    {
        return createProject(arguments);
    }
    if (command == "language-server")
    {
        return serveEditor(); // Editors may add options such as `--stdio`.
    }
    if (command == "clangd")
    {
        return runClangd(values[0], arguments);
    }
    if (command == "debug-adapter")
    {
        return runDebugAdapter(arguments);
    }
    if (command == "format")
    {
        return formatFiles(arguments);
    }
    if (command == "docs")
    {
        return writeDocs(arguments);
    }
    if (command == "add")
    {
        return addPackage(arguments);
    }
    if (command == "update")
    {
        return updatePackages(arguments);
    }
    if (command == "packages")
    {
        return listPackages(arguments);
    }
    if (command == "outputs")
    {
        return listOutputs() ? 0 : 1;
    }
    if (command == "compile-commands")
    {
        return writeCompileCommands(arguments);
    }
    if (command == "remove")
    {
        return removePackage(arguments);
    }
    if (command == "pack")
    {
        return packPackage(arguments);
    }
    if (command == "explain")
    {
        return explainError(arguments);
    }
    if (command == "vendor")
    {
        return vendor(arguments);
    }
    const bool isKnown =
        command == "build" || command == "run" || command == "debug" || command == "test" || command == "check" || command == "graph";
    if (command == "help" || command == "--help" || command == "-h" || command.empty())
    {
        std::fputs(Usage.data(), command.empty() ? stderr : stdout);
        return command.empty() ? 2 : 0;
    }
    if (!isKnown)
    {
        return explainUnknown(std::string(command));
    }
    if (command == "graph" && arguments.size() < 2)
    {
        fail("'tempra graph' needs a file and the name of a function", "write 'tempra graph <file> <function>'");
        return 2;
    }
    std::string shown;
    if (command == "graph")
    {
        shown = arguments.back();
        arguments.pop_back();
    }
    Options options;
    if (!parseOptions(arguments, command == "run" || command == "debug" || command == "test", options))
    {
        return 2;
    }
    Progress::isShown = options.showsProgress;
    if (command == "graph")
    {
        return showGraph(options, shown);
    }
    if (command == "test")
    {
        return test(options);
    }
    if (command == "check")
    {
        return check(options) ? 0 : 1;
    }
    if (command == "run" || command == "debug")
    {
        options.target.hasDebugInfo |= command == "debug";
        return buildAndRun(options, command == "debug");
    }
    return build(options) ? 0 : 1;
}
