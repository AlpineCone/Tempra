#include "driver/Build.h"

#include <llvm/Support/Signals.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace tempra;

namespace
{

constexpr std::string_view usage = R"(Usage: tempra <command> [options] <file>

Commands:
  build    Compile a program, together with C and C++ files, objects and libraries
  run      Compile a program and run it; what follows the file is for the program
  test     Run the tests of a program and of what it imports; a word after the file chooses
           those with it in their names
  check    Only look for errors
  graph    Show a function as the compiler sees it: tempra graph <file> <function>

Options:
  -O0 -O1 -O2 -O3 -Os -Oz     How much to optimize (default: -O0)
  -o <file>                   The name of the output
  --emit <kind>               executable, static-library, shared-library, object, assembly or llvm
  --target <target>           x64 or arm64, and linux, windows, macos, android or none, as in arm64-linux
  --overflow <stop|wrap>      What a number does that gets too large (default: stop with -O0, or else wrap)
  -g                          Add debug information (always with -O0)
  --strip                     Leave out debug information and names
  --dynamic                   Use the C library of the system where the program runs (Linux)
  --no-console                Open no console for the program (Windows)
  -l<library> -I<folder> -D<name>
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

} // namespace

int main(int count, char** values)
{
    llvm::sys::PrintStackTraceOnErrorSignal(count > 0 ? values[0] : "");
    const std::string_view command = count > 1 ? values[1] : "";
    std::vector<std::string> arguments(values + std::min(count, 2), values + count);
    const bool isKnown = command == "build" || command == "run" || command == "test" || command == "check" || command == "graph";
    if (!isKnown || arguments.empty())
    {
        std::fputs(usage.data(), command == "help" || command == "--help" ? stdout : stderr);
        return command == "help" || command == "--help" ? 0 : 2;
    }
    std::string shown;
    if (command == "graph")
    {
        shown = arguments.back();
        arguments.pop_back();
    }
    Options options;
    if (!parseOptions(arguments, command == "run" || command == "test", options))
    {
        return 2;
    }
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
        Analysis analysis;
        return analyze(options, analysis) ? 0 : 1;
    }
    return command == "run" ? buildAndRun(options) : build(options) ? 0 : 1;
}
