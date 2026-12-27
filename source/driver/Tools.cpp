#include "driver/Tools.h"

#include "driver/Options.h"

#include <llvm/Support/Program.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <cstdlib>
#include <format>
#include <optional>

namespace tempra
{

bool runTool(const char* name, const std::vector<std::string>& arguments, bool isSilent)
{
    llvm::ErrorOr<std::string> path = llvm::sys::findProgramByName(name);
    if (const char* windows = std::getenv("SystemRoot"); windows != nullptr && llvm::Triple(llvm::sys::getProcessTriple()).isOSWindows())
    {
        // The one of Git in 'PATH' may be another one.
        if (llvm::ErrorOr<std::string> own = llvm::sys::findProgramByName(name, {std::string(windows) + "\\System32"}))
        {
            path = own;
        }
    }
    if (!path)
    {
        return fail(std::format("the program '{}' was not found", name), "install it and try again");
    }
    std::vector<llvm::StringRef> command = {name};
    command.insert(command.end(), arguments.begin(), arguments.end());
    const std::optional<llvm::StringRef> nowhere[] = {std::nullopt, "", std::nullopt};
    return llvm::sys::ExecuteAndWait(
               *path, command, std::nullopt, isSilent ? llvm::ArrayRef(nowhere) : llvm::ArrayRef<std::optional<llvm::StringRef>>()) == 0;
}

bool download(const std::string& address, const std::filesystem::path& to, bool showsProgress)
{
    return runTool("curl", {showsProgress ? "-#fL" : "-sfL", "--retry", "3", "-o", to.string(), address});
}

bool unpackArchive(const std::filesystem::path& archive, const std::filesystem::path& folder)
{
    return runTool("tar", {"-xf", archive.string(), "-C", folder.string()});
}

} // namespace tempra
