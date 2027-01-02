#include "c/Clang.h"

#include "Library.h"
#include "backend/Target.h"
#include "c/Archives.h"
#include "c/Cache.h"
#include "c/SystemLibrary.h"

#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/DiagnosticIDs.h>
#include <clang/Basic/DiagnosticOptions.h>
#include <clang/Basic/LangStandard.h>
#include <clang/Driver/CreateInvocationFromArgs.h>
#include <clang/Frontend/CompilerInvocation.h>
#include <llvm/ADT/ScopeExit.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Program.h>
#include <llvm/TargetParser/Triple.h>

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>

namespace tempra
{

namespace fs = std::filesystem;

#ifdef _WIN32
const char* const VirtualFolder = "C:/__tempra__";
#else
const char* const VirtualFolder = "/__tempra__";
#endif

namespace
{

/// Programs run with version 2.31 of glibc and all newer ones. See tools/packGlibc.
constexpr const char* GlibcVersion = "31";

/// Files that never change, for many threads. All of their paths are absolute.
class SharedFiles : public llvm::vfs::ProxyFileSystem
{
public:
    using ProxyFileSystem::ProxyFileSystem;

    std::error_code setCurrentWorkingDirectory(const llvm::Twine&) override { return {}; }
};

/// The files of the system. Says which ones Clang reads.
class WatchedFiles : public llvm::vfs::ProxyFileSystem
{
public:
    using ProxyFileSystem::ProxyFileSystem;

    llvm::ErrorOr<std::unique_ptr<llvm::vfs::File>> openFileForRead(const llvm::Twine& path) override
    {
        llvm::ErrorOr<std::unique_ptr<llvm::vfs::File>> file = ProxyFileSystem::openFileForRead(path);
        if (file)
        {
            noteInput(path.str());
        }
        return file;
    }
};

/// The types of C for arm64, changed for addresses with 32 bits.
std::string typesOfWeb(llvm::StringRef text)
{
    std::string made = text.str();
    constexpr std::pair<const char*, const char*> changes[] = {{"#define _Int64 long\n", "#define _Int64 long long\n"},
        {"0x7fffffffffffffffL", "0x7fffffffL"}, {"typedef unsigned wchar_t;", "typedef __WCHAR_TYPE__ wchar_t;"},
        {"typedef unsigned wint_t;", "typedef __WINT_TYPE__ wint_t;"}};
    for (const auto& [before, after] : changes)
    {
        const size_t at = made.find(before);
        assert(at != std::string::npos);
        made.replace(at, std::strlen(before), after);
    }
    return made;
}

/// Whether the library of C++ is the one that the compiler brings along. macOS has its own.
bool hasOwnCpp(const COptions& options)
{
    return options.isCpp && options.isSelfContained && !llvm::Triple(options.triple).isMacOSX();
}

/// The files that the compiler brings along, as far as these options need them.
llvm::IntrusiveRefCntPtr<llvm::vfs::FileSystem> ownFiles(const COptions& options)
{
    const std::string folder = VirtualFolder;
    const llvm::Triple triple(options.triple);
    // The library of C++ uses that of C like any program.
    const bool isLibraryItself = options.isLibraryItself && !options.isCpp;
    auto memory = llvm::makeIntrusiveRefCnt<llvm::vfs::InMemoryFileSystem>();
    const auto addAll = [&](const std::string& start, const ArchiveFiles& all, std::initializer_list<const char*> wanted)
    {
        for (const auto& [name, text] : all)
        {
            if (llvm::any_of(wanted, [&](const char* part) { return name.starts_with(part); }))
            {
                memory->addFile(folder + start + name, 0, llvm::MemoryBuffer::getMemBuffer(text, name, false));
            }
        }
    };
    addAll("/include/", clangHeaders(), {""});
    if (isLibraryItself)
    {
        addAll("/linux/", linuxFiles(), {triple.isOSLinux() || triple.isWasm() ? "" : "builtins/"});
        memory->addFile(folder + "/linux/runtime.c", 0, llvm::MemoryBuffer::getMemBuffer(LinuxRuntime));
        memory->addFile(folder + "/linux/memory.c", 0, llvm::MemoryBuffer::getMemBuffer(LinuxMemory));
        memory->addFile(folder + "/linux/allocator.c", 0, llvm::MemoryBuffer::getMemBuffer(Allocator));
    }
    else if (options.isSelfContained && triple.isMusl())
    {
        addAll("/linux/", linuxFiles(), {"musl/bits/", "musl/include/"});
    }
    if (options.isSelfContained && triple.isWasm())
    {
        for (const LibraryModule* file = WebFiles; file->name != nullptr; ++file)
        {
            memory->addFile(folder + "/web/" + file->name, 0, llvm::MemoryBuffer::getMemBuffer(file->text));
        }
        for (const auto& [name, text] : linuxFiles())
        {
            if (name == "musl/bits/aarch64/bits/alltypes.h")
            {
                memory->addFile(folder + "/web/include/bits/alltypes.h", 0, llvm::MemoryBuffer::getMemBufferCopy(typesOfWeb(text), name));
            }
        }
        if (!isLibraryItself)
        {
            addAll("/linux/", linuxFiles(), {"musl/bits/aarch64/", "musl/include/"});
        }
    }
    if (hasOwnCpp(options))
    {
        addAll("/cpp/", cppFiles(), {options.isLibraryItself ? "" : "include/"});
    }
    if (options.isSelfContained && triple.isAndroid())
    {
        addAll("/android/", androidFiles(), {"include/", "processors/"});
        memory->addFile(folder + "/android/runtime.c", 0, llvm::MemoryBuffer::getMemBuffer(AndroidRuntime));
    }
    if (options.isSelfContained && usesGlibc(triple))
    {
        addAll("/glibc/", glibcFiles(), {"include/", "processors/"});
        memory->addFile(folder + "/glibc/runtime.c", 0, llvm::MemoryBuffer::getMemBuffer(GlibcRuntime));
    }
    if (options.isSelfContained && triple.isOSWindows())
    {
        addAll("/windows/", windowsFiles(), {"include/", isLibraryItself ? "crt/" : "include/"});
    }
    return llvm::makeIntrusiveRefCnt<SharedFiles>(std::move(memory));
}

} // namespace

llvm::IntrusiveRefCntPtr<llvm::vfs::FileSystem> createFileSystem(
    const COptions& options, const std::vector<std::pair<std::string, std::string>>& files)
{
    // There are thousands of files, and many programs compile more than one.
    static std::mutex lock;
    static std::map<std::tuple<std::string, bool, bool, bool>, llvm::IntrusiveRefCntPtr<llvm::vfs::FileSystem>> known;
    auto result =
        llvm::makeIntrusiveRefCnt<llvm::vfs::OverlayFileSystem>(llvm::makeIntrusiveRefCnt<WatchedFiles>(llvm::vfs::getRealFileSystem()));
    {
        const std::scoped_lock guard(lock);
        auto& own = known[{options.triple, options.isSelfContained, options.isLibraryItself, options.isCpp}];
        if (own == nullptr)
        {
            own = ownFiles(options);
        }
        result->pushOverlay(own);
    }
    if (!files.empty())
    {
        auto memory = llvm::makeIntrusiveRefCnt<llvm::vfs::InMemoryFileSystem>();
        for (const auto& [name, text] : files)
        {
            memory->addFile(std::string(VirtualFolder) + "/" + name, 0, llvm::MemoryBuffer::getMemBufferCopy(text, name));
        }
        result->pushOverlay(std::move(memory));
    }
    return result;
}

std::string writeOwnFiles(const COptions& options)
{
    static std::map<std::tuple<std::string, bool, bool>, std::string> known;
    std::string& made = known[{options.triple, options.isSelfContained, options.isCpp}];
    if (!made.empty())
    {
        return made;
    }
    const std::string all = findCacheFolder("headers");
    if (all.empty())
    {
        return {};
    }
    const fs::path folder = fs::path(all) /
        hashOf(compilerId() + "\n" + options.triple + (options.isSelfContained ? " self-contained" : "") + (options.isCpp ? " c++" : ""));
    std::error_code failure;
    if (fs::exists(folder, failure))
    {
        markAsUsed(folder.string());
        return made = folder.generic_string();
    }
    // Another compiler may do the same at this time.
    llvm::SmallString<128> unfinished;
    if (llvm::sys::fs::createUniqueDirectory(all + "/unfinished", unfinished))
    {
        return {};
    }
    const fs::path start(std::string(unfinished.str()));
    const llvm::scope_exit cleanup([&] { fs::remove_all(start, failure); });
    const auto files = ownFiles(options);
    std::error_code problem;
    for (llvm::vfs::recursive_directory_iterator at(*files, VirtualFolder, problem), end; at != end && !problem; at.increment(problem))
    {
        if (at->type() == llvm::sys::fs::file_type::directory_file)
        {
            continue;
        }
        const auto text = files->getBufferForFile(at->path());
        const fs::path path = start / at->path().substr(std::strlen(VirtualFolder) + 1).str();
        fs::create_directories(path.parent_path(), failure);
        std::ofstream file(path, std::ios::binary);
        if (text)
        {
            file.write((*text)->getBufferStart(), static_cast<std::streamsize>((*text)->getBufferSize()));
        }
        file.close();
        if (!text || !file)
        {
            return {};
        }
    }
    fs::rename(start, folder, failure);
    if (problem || !fs::exists(folder, failure))
    {
        return {};
    }
    removeUnused(all);
    return made = folder.generic_string();
}

bool isStandard(const std::string& name, bool isCpp)
{
    const clang::LangStandard::Kind kind = clang::LangStandard::getLangKind(name);
    return kind != clang::LangStandard::lang_unspecified &&
        clang::LangStandard::getLangStandardForKind(kind).getLanguage() == (isCpp ? clang::Language::CXX : clang::Language::C);
}

std::vector<std::string> clangCommand(const COptions& options)
{
    static int anchor = 0;
    std::vector<std::string> command = {
        llvm::sys::fs::getMainExecutable("tempra", &anchor), "--target=" + options.triple, std::string("-resource-dir=") + VirtualFolder};
    const llvm::Triple triple(options.triple);
    if (!options.sysroot.empty())
    {
        command.push_back("--sysroot=" + options.sysroot);
    }
    else if (triple.isOSDarwin())
    {
        if (const std::string sdk = findMacSdk(); !sdk.empty())
        {
            command.insert(command.end(), {"-isysroot", sdk});
        }
        else
        {
            command.push_back("-nostdlibinc"); // The headers of another system would only confuse.
        }
    }
    if (!options.processor.empty())
    {
        command.push_back((triple.isX86() ? "-march=" : "-mcpu=") + options.processor);
    }
    else if (const std::string unit = floatUnitOf(triple); !unit.empty())
    {
        command.push_back("-mfpu=" + (unit == "vfp3d16" ? "vfpv3-d16" : unit)); // As in createTarget().
    }
    else if (triple.isX86() && !triple.isX86_64())
    {
        command.push_back("-msse2");
    }
    if (triple.isArch32Bit() && !triple.isWasm() && !options.isCpp)
    {
        // Clang leaves such numbers out there, but the same library can calculate with them. The
        // library of C++ does not expect them.
        command.push_back("-fforce-enable-int128");
    }
    if (triple.getOS() == llvm::Triple::UnknownOS)
    {
        // Without an operating system, there is no C library either.
        command.insert(command.end(), {"-ffreestanding", "-fno-pic", "-nostdlibinc"});
        if (triple.isX86_64())
        {
            command.push_back("-mno-red-zone");
        }
    }
    else if (triple.isWasm())
    {
        command.push_back("-msimd128"); // See WebFeatures.
        // Clang then prepares files for 'setjmp', which becomes an exception. See 'web/setjmp.c'.
        command.insert(command.end(), {"-mllvm", "-wasm-enable-sjlj"});
        if (options.isCpp)
        {
            // Clang defines this for Linux, because the library of C++ needs it.
            command.insert(command.end(), {"-fwasm-exceptions", "-D_GNU_SOURCE"});
        }
    }
    else if (!triple.isOSWindows())
    {
        command.push_back("-fPIC");
    }
    if (triple.isWindowsMSVCEnvironment())
    {
        // Makes printf and its relatives ordinary functions. link() adds the
        // library that has them.
        command.push_back("-D_NO_CRT_STDIO_INLINE");
    }
    for (const std::string& path : options.includePaths)
    {
        command.push_back("-I" + path);
    }
    if (options.isSelfContained && triple.isOSLinux() && triple.isAArch64())
    {
        command.push_back("-mno-outline-atomics"); // Those are functions of the library of GCC.
    }
    if (hasOwnCpp(options))
    {
        // Its headers include those of C with the same names, which come later.
        command.insert(command.end(), {"-isystem", std::string(VirtualFolder) + "/cpp/include"});
    }
    if (options.isSelfContained && triple.isAndroid())
    {
        const std::string folder = std::string(VirtualFolder) + "/android/";
        command.insert(command.end(),
            {"-nostdlibinc", "-isystem", folder + "processors/" + processorOf(triple), "-isystem",
                folder + "include"});
    }
    else if (options.isSelfContained && usesGlibc(triple))
    {
        const std::string folder = std::string(VirtualFolder) + "/glibc/";
        command.insert(command.end(),
            {"-nostdlibinc", "-isystem", folder + "processors/" + processorOf(triple), "-isystem",
                folder + "include", std::string("-D__GLIBC_MINOR__=") + GlibcVersion});
    }
    else if (options.isSelfContained && triple.isOSLinux())
    {
        const std::string folder = std::string(VirtualFolder) + "/linux/musl/";
        command.insert(command.end(),
            {"-nostdlibinc", "-isystem", folder + "bits/" + processorOf(triple), "-isystem", folder + "include"});
    }
    if (options.isSelfContained && triple.isWasm())
    {
        const std::string folder = VirtualFolder;
        command.insert(command.end(),
            {"-nostdlibinc", "-isystem", folder + "/web/include", "-isystem", folder + "/linux/musl/bits/aarch64", "-isystem",
                folder + "/linux/musl/include"});
    }
    if (options.isSelfContained && triple.isOSWindows())
    {
        command.insert(command.end(), {"-nostdlibinc", "-isystem", std::string(VirtualFolder) + "/windows/include"});
    }
    for (const std::string& define : options.defines)
    {
        command.push_back("-D" + define);
    }
    return command;
}

std::shared_ptr<clang::CompilerInvocation> createInvocation(
    const std::vector<std::string>& command, llvm::IntrusiveRefCntPtr<llvm::vfs::FileSystem> files, clang::DiagnosticConsumer& diagnostics)
{
    std::vector<const char*> pointers;
    for (const std::string& argument : command)
    {
        pointers.push_back(argument.c_str());
    }
    clang::DiagnosticOptions diagnosticOptions;
    clang::CreateInvocationOptions options;
    options.Diags = llvm::makeIntrusiveRefCnt<clang::DiagnosticsEngine>(
        llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>(), diagnosticOptions, &diagnostics, false);
    options.VFS = std::move(files);
    return clang::createInvocation(pointers, options);
}

std::string findMacSdk()
{
    if (const char* chosen = std::getenv("SDKROOT"))
    {
        return chosen;
    }
    // Asking takes a while, and the answer stays the same.
    static const std::string found = []
    {
        std::string sdk;
        llvm::SmallString<128> path;
        if (llvm::sys::fs::createTemporaryFile("tempra-sdk", "txt", path))
        {
            return sdk;
        }
        const std::optional<llvm::StringRef> redirects[] = {"", llvm::StringRef(path), ""};
        if (llvm::sys::ExecuteAndWait("/usr/bin/xcrun", {"xcrun", "--sdk", "macosx", "--show-sdk-path"}, std::nullopt, redirects) == 0)
        {
            if (auto text = llvm::MemoryBuffer::getFile(path))
            {
                sdk = (*text)->getBuffer().trim().str();
            }
        }
        llvm::sys::fs::remove(path);
        return sdk;
    }();
    return found;
}

} // namespace tempra
