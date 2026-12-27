#include "driver/Debug.h"

#include "driver/Options.h"
#include "semantic/LibraryFiles.h"

#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Program.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <cstdio>

namespace tempra
{

namespace
{

/// What a program prints. Empty if it fails.
std::string outputOf(const std::string& program, const std::vector<llvm::StringRef>& command)
{
    llvm::SmallString<128> path;
    if (llvm::sys::fs::createTemporaryFile("tempra", "txt", path))
    {
        return {};
    }
    const std::optional<llvm::StringRef> redirects[] = {"", llvm::StringRef(path), ""};
    std::string text;
    if (llvm::sys::ExecuteAndWait(program, command, std::nullopt, redirects) == 0)
    {
        readFile(path.str().str(), text);
    }
    llvm::sys::fs::remove(path);
    return llvm::StringRef(text).trim().str();
}

/// Whether this GDB speaks the Debug Adapter Protocol, which it does since version 14.
bool isNewGdb(const std::string& gdb)
{
    // The first line ends with the version, as in `GNU gdb (Ubuntu 15.1-1) 15.1`.
    const std::string text = outputOf(gdb, {"gdb", "--version"});
    const llvm::StringRef version = llvm::StringRef(text).split('\n').first.trim().rsplit(' ').second;
    unsigned number = 0;
    return !version.split('.').first.getAsInteger(10, number) && number >= 14;
}

/// The path of the first of these programs that is there. Empty if there is none.
std::string findFirst(const std::vector<std::string>& names)
{
    // The installer for Windows does not always add its folder to the search path.
    static const llvm::StringRef more[] = {"C:\\Program Files\\LLVM\\bin"};
    for (const std::string& name : names)
    {
        if (const auto found = llvm::sys::findProgramByName(name))
        {
            return *found;
        }
        if (const auto found = llvm::sys::findProgramByName(name, more))
        {
            return *found;
        }
    }
    return {};
}

std::string findLldbAdapter()
{
    if (llvm::Triple(llvm::sys::getDefaultTargetTriple()).isOSDarwin())
    {
        std::string found = outputOf("/usr/bin/xcrun", {"xcrun", "--find", "lldb-dap"});
        if (!found.empty())
        {
            return found;
        }
    }
    std::vector<std::string> names = {"lldb-dap"};
    for (int version = LLVM_VERSION_MAJOR; version >= 18; --version)
    {
        names.push_back("lldb-dap-" + std::to_string(version));
    }
    return findFirst(names);
}

int run(const std::string& program, const std::vector<std::string>& arguments)
{
    std::vector<llvm::StringRef> command = {program};
    command.insert(command.end(), arguments.begin(), arguments.end());
    std::string problem;
    const int result = llvm::sys::ExecuteAndWait(program, command, std::nullopt, {}, 0, 0, &problem);
    if (result < 0)
    {
        fail(problem.empty() ? "the debugger could not be run" : "the debugger was stopped: " + problem);
        return 1;
    }
    return result;
}

} // namespace

int debugProgram(const std::string& program, const std::vector<std::string>& arguments)
{
    const std::string gdb = findFirst({"gdb"});
    const std::string lldb = gdb.empty() ? findFirst({"lldb"}) : "";
    if (gdb.empty() && lldb.empty())
    {
        fail("no debugger was found", "install GDB or LLDB, which 'tempra debug' uses");
        return 1;
    }
    std::vector<std::string> command = {"-q", "-x", debuggerScript(), "--args", program};
    if (gdb.empty())
    {
        command = {"-o", "command script import \"" + debuggerScript() + "\"", "--", program};
    }
    command.insert(command.end(), arguments.begin(), arguments.end());
    return run(gdb.empty() ? lldb : gdb, command);
}

int runDebugAdapter(const std::vector<std::string>& arguments)
{
    const std::string gdb = findFirst({"gdb"});
    const bool isGdb = !gdb.empty() && isNewGdb(gdb);
    const std::string lldb = isGdb ? "" : findLldbAdapter();
    if (!arguments.empty() && arguments[0] == "--describe")
    {
        std::printf("%s\n%s\n", isGdb ? "gdb" : lldb.empty() ? "none" : "lldb", debuggerScript().c_str());
        return 0;
    }
    if (isGdb)
    {
        return run(gdb, {"-q", "-i=dap", "-x", debuggerScript()});
    }
    if (lldb.empty())
    {
        fail("no debugger for editors was found", "install GDB 14 or newer, or lldb-dap");
        return 1;
    }
    return run(lldb, {});
}

} // namespace tempra
