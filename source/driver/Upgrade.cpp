#include "driver/Upgrade.h"

#include "Version.h"
#include "driver/Options.h"
#include "driver/Tools.h"

#include <llvm/ADT/ScopeExit.h>
#include <llvm/Config/llvm-config.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/VersionTuple.h>
#include <llvm/TargetParser/Host.h>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>

namespace tempra
{

namespace fs = std::filesystem;

namespace
{

/// Releases have a file `version.txt`, and an archive for each system.
constexpr const char* Releases = "https://github.com/AlpineCone/Tempra/releases/latest/download";

/// The system of this compiler, as `--target` takes it.
std::string ownSystem()
{
    const llvm::Triple triple(llvm::sys::getProcessTriple());
    const std::string processor = triple.isX86() ? "x64" : triple.isAArch64() ? "arm64" : triple.getArchName().str();
    return (triple.isMacOSX() ? "macos-" : triple.isOSWindows() ? "windows-" : "linux-") + processor;
}

std::string ownPath()
{
    static int anchor = 0;
    return llvm::sys::fs::getMainExecutable(nullptr, &anchor);
}

bool downloadRelease(const std::string& name, const fs::path& to, bool showsProgress)
{
    const char* const other = std::getenv("TEMPRA_RELEASES");
    return download(std::string(other != nullptr ? other : Releases) + "/" + name, to, showsProgress);
}

/// Puts a new program in the place of one that may be running.
bool replace(const fs::path& made, const fs::path& path)
{
    std::error_code failure;
    fs::path old = path;
    old.replace_filename("old-" + path.filename().string());
    fs::remove(old, failure); // From the last time, when it was still running.
    fs::rename(path, old, failure);
    if (failure)
    {
        return fail(std::format("cannot replace '{}': {}", path.string(), failure.message()));
    }
    fs::rename(made, path, failure);
    if (failure)
    {
        std::error_code ignored;
        fs::rename(old, path, ignored);
        return fail(std::format("cannot write '{}': {}", path.string(), failure.message()));
    }
    fs::remove(old, failure); // Windows keeps it while it runs.
    return true;
}

} // namespace

int showVersion()
{
    const std::string commit = TEMPRA_COMMIT;
    std::cout << "Tempra " << TEMPRA_VERSION << (commit.empty() ? "" : " (commit " + commit + ")") << "\nLLVM " << LLVM_VERSION_STRING << "\n"
              << ownSystem() << "\n"
              << ownPath() << "\n";
    return 0;
}

int upgrade(const std::vector<std::string>& arguments)
{
    const bool onlyLooks = arguments == std::vector<std::string>{"--check"};
    if (!arguments.empty() && !onlyLooks)
    {
        fail("'tempra upgrade' does not take these arguments",
            "write 'tempra upgrade', or 'tempra upgrade --check' to only look for a newer version");
        return 2;
    }
    const fs::path compiler(ownPath());
    llvm::SmallString<128> made;
    // Next to the compiler, so that everything can be moved in one step.
    const std::string pattern = (compiler.parent_path() / "tempra-upgrade").string();
    if (onlyLooks ? llvm::sys::fs::createUniqueDirectory("tempra-upgrade", made) : llvm::sys::fs::createUniqueDirectory(pattern, made))
    {
        fail(std::format("cannot write to '{}', where the compiler is", compiler.parent_path().string()),
            "run the command with the rights to change this folder");
        return 1;
    }
    const fs::path folder(std::string(made.str()));
    const llvm::scope_exit cleanup(
        [&]
        {
            std::error_code ignored;
            fs::remove_all(folder, ignored);
        });
    std::string text;
    if (!downloadRelease("version.txt", folder / "version.txt", false) || !readFile((folder / "version.txt").string(), text))
    {
        fail("cannot find out which version is the newest", "check the connection to the internet and try again");
        return 1;
    }
    const llvm::StringRef newest = llvm::StringRef(text).trim();
    llvm::VersionTuple there;
    llvm::VersionTuple here;
    if (there.tryParse(newest) || here.tryParse(TEMPRA_VERSION))
    {
        fail(std::format("'{}' is not a version", newest.str()));
        return 1;
    }
    if (there <= here)
    {
        std::cout << "Tempra " << TEMPRA_VERSION << " is the newest version.\n";
        return 0;
    }
    std::cout << "Tempra " << newest.str() << " is available. The currently installed version is " << TEMPRA_VERSION << ".\n";
    if (onlyLooks)
    {
        std::cout << "'tempra upgrade' gets it.\n";
        return 0;
    }
    const bool isWindows = compiler.extension() == ".exe";
    const std::string name = "tempra-" + ownSystem();
    const fs::path archive = folder / (name + (isWindows ? ".zip" : ".tar.gz"));
    if (!downloadRelease(archive.filename().string(), archive, true) || !unpackArchive(archive, folder))
    {
        fail("the new version could not be downloaded, so nothing was changed", "check the connection to the internet and try again");
        return 1;
    }
    const std::string ending = isWindows ? ".exe" : "";
    const fs::path unpacked = folder / name;
    // A program that does not run here would leave people without a compiler.
    if (!runTool((unpacked / ("tempra" + ending)).string().c_str(), {"version"}, true))
    {
        fail("the new version does not run here, so nothing was changed");
        return 1;
    }
    if (!replace(unpacked / ("tempra" + ending), compiler))
    {
        return 1;
    }
    std::error_code failure;
    const fs::path editor = compiler.parent_path() / ("tempraEditor" + ending);
    if (fs::exists(editor, failure) && fs::exists(unpacked / editor.filename(), failure) && !replace(unpacked / editor.filename(), editor))
    {
        return 1;
    }
    std::cout << "This is Tempra " << newest.str() << " now.\n";
    return 0;
}

} // namespace tempra
