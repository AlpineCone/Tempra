#include "backend/Linker.h"

#include "Library.h"
#include "c/Clang.h"
#include "c/SystemLibrary.h"

#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/DiagnosticIDs.h>
#include <clang/Basic/DiagnosticOptions.h>
#include <clang/Driver/Compilation.h>
#include <clang/Driver/Driver.h>
#include <clang/Driver/Job.h>
#include <clang/Driver/Tool.h>
#include <clang/Frontend/TextDiagnosticPrinter.h>
#include <lld/Common/Driver.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/Object/Archive.h>
#include <llvm/Object/ArchiveWriter.h>
#include <llvm/Object/COFF.h>
#include <llvm/Object/ELFObjectFile.h>
#include <llvm/Object/MachO.h>
#include <llvm/Object/ObjectFile.h>
#include <llvm/Object/Wasm.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Process.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/VirtualFileSystem.h>
#include <llvm/Support/raw_ostream.h>

#include <cstdlib>
#include <memory>
#include <optional>

LLD_HAS_DRIVER(coff)
LLD_HAS_DRIVER(elf)
LLD_HAS_DRIVER(macho)
LLD_HAS_DRIVER(mingw)
LLD_HAS_DRIVER(wasm)

namespace tempra
{

namespace
{

/// What a linker gets to take all object files of a library, and not only those that somebody asks for. Some only
/// have functions that run at the start of the program. What nobody uses goes away later.
std::vector<std::string> wholeLibraries(const LinkOptions& options, const llvm::Triple& triple)
{
    std::vector<std::string> arguments;
    for (const std::string& path : options.wholeLibraries)
    {
        if (triple.isWindowsMSVCEnvironment())
        {
            arguments.push_back("-wholearchive:" + path);
        }
        else if (triple.isOSDarwin())
        {
            arguments.insert(arguments.end(), {"-force_load", path});
        }
        else
        {
            arguments.insert(arguments.end(), {"--whole-archive", path, "--no-whole-archive"});
        }
    }
    return arguments;
}

/// Links a program that runs without an operating system.
bool linkBare(const LinkOptions& options, llvm::raw_ostream& stream)
{
    std::vector<const char*> command = {
        "ld.lld", "-static", "-nostdlib", "--gc-sections", "--fatal-warnings", "-o", options.output.c_str()};
    if (!options.script.empty())
    {
        command.insert(command.end(), {"-T", options.script.c_str()});
    }
    if (!options.keepsDebugInfo)
    {
        command.push_back("-s");
    }
    for (const std::string& object : options.objects)
    {
        command.push_back(object.c_str());
    }
    if (!options.numberLibrary.empty())
    {
        command.push_back(options.numberLibrary.c_str());
    }
    static constexpr lld::DriverDef drivers[] = {{lld::Gnu, &lld::elf::link}};
    return lld::lldMain(command, stream, stream, drivers).retCode == 0;
}

bool run(const std::vector<std::string>& command, llvm::ArrayRef<lld::DriverDef> drivers, std::string& problem)
{
    std::vector<const char*> pointers;
    for (const std::string& argument : command)
    {
        pointers.push_back(argument.c_str());
    }
    llvm::raw_string_ostream stream(problem);
    return lld::lldMain(pointers, stream, stream, drivers).retCode == 0;
}

/// Adds the library of C++ that the compiler brings along to the command of a linker.
bool addCpp(const llvm::Triple& triple, const std::string& folder, std::vector<std::string>& command, std::string& problem)
{
    std::string library;
    if (!findCppLibrary(triple, folder, library, problem))
    {
        return false;
    }
    command.push_back(library);
    return true;
}

/// Links a program for Linux with the C library that the compiler brings along.
bool linkLinux(const LinkOptions& options, const llvm::Triple& triple, std::string& problem)
{
    std::string folder;
    if (!findSystemLibrary(triple, folder, problem))
    {
        return false;
    }
    std::vector<std::string> command = {"ld.lld", "-static", "-pie", "--no-dynamic-linker", "--no-dependent-libraries", "-z", "text", "-z",
        "relro", "-z", "now", "--gc-sections", "--eh-frame-hdr", "-o", options.output};
    if (!options.script.empty())
    {
        command.insert(command.end(), {"-T", options.script});
    }
    if (!options.keepsDebugInfo)
    {
        command.emplace_back("-s");
    }
    command.push_back(folder + "/start.o");
    command.insert(command.end(), options.objects.begin(), options.objects.end());
    const std::vector<std::string> whole = wholeLibraries(options, triple);
    command.insert(command.end(), whole.begin(), whole.end());
    for (const std::string& name : options.libraries)
    {
        // These are parts of the library itself.
        if (!llvm::is_contained({"m", "c", "pthread", "dl", "rt", "util", "resolv", "crypt"}, name))
        {
            command.push_back("-l" + name);
        }
    }
    if (options.usesCpp && !addCpp(triple, folder, command, problem))
    {
        return false;
    }
    command.push_back(folder + "/libc.a");
    static constexpr lld::DriverDef drivers[] = {{lld::Gnu, &lld::elf::link}};
    return run(command, drivers, problem);
}

/// Links a program or a library for Linux that uses the glibc of the system where it runs.
bool linkGlibc(const LinkOptions& options, const llvm::Triple& triple, std::string& problem)
{
    std::string folder;
    if (!findSystemLibrary(triple, folder, problem))
    {
        return false;
    }
    std::vector<std::string> command = {"ld.lld", "-z", "relro", "-z", "now", "-z", "noexecstack", "--gc-sections", "--eh-frame-hdr",
        "--as-needed", "--no-dependent-libraries", "--hash-style=gnu", "-o", options.output};
    if (options.isShared)
    {
        // The library uses its own functions even if a program has the same names.
        command.insert(command.end(),
            {"-shared", "-soname", llvm::sys::path::filename(options.output).str(), "--no-undefined", "-Bsymbolic",
                folder + "/startLibrary.o"});
    }
    else
    {
        command.insert(command.end(),
            {"-pie", "--dynamic-linker", (triple.isX86_64() ? "/lib64/" : "/lib/") + glibcName("ld", triple), folder + "/start.o"});
    }
    if (!options.script.empty())
    {
        command.insert(command.end(), {"-T", options.script});
    }
    if (!options.keepsDebugInfo)
    {
        command.emplace_back("-s");
    }
    command.insert(command.end(), options.objects.begin(), options.objects.end());
    const std::vector<std::string> whole = wholeLibraries(options, triple);
    command.insert(command.end(), whole.begin(), whole.end());
    for (const std::string& name : options.libraries)
    {
        if (!isPartOfGlibc(name))
        {
            command.push_back("-l" + name);
        }
    }
    if (options.usesCpp && !addCpp(triple, folder, command, problem))
    {
        return false;
    }
    command.push_back(folder + "/libc.a");
    for (const char* name : {"m", "pthread", "dl", "rt", "util", "resolv", "c", "ld"})
    {
        command.push_back(folder + "/lib" + name + ".so");
    }
    static constexpr lld::DriverDef drivers[] = {{lld::Gnu, &lld::elf::link}};
    return run(command, drivers, problem);
}

/// Links a library for Android, which is also what an app is. The phone calls its functions.
bool linkAndroid(const LinkOptions& options, const llvm::Triple& triple, std::string& problem)
{
    std::string folder;
    if (!findSystemLibrary(triple, folder, problem))
    {
        return false;
    }
    // Newer phones have larger pages of memory.
    std::vector<std::string> command = {"ld.lld", "-shared", "-soname", llvm::sys::path::filename(options.output).str(), "--no-undefined",
        "-Bsymbolic", "-z", "max-page-size=16384", "-z", "relro", "-z", "now", "-z", "noexecstack", "--gc-sections", "--eh-frame-hdr",
        "--as-needed", "--no-dependent-libraries", "--hash-style=gnu", "-o", options.output, folder + "/startLibrary.o"};
    if (!options.keepsDebugInfo)
    {
        command.emplace_back("-s");
    }
    command.insert(command.end(), options.objects.begin(), options.objects.end());
    const std::vector<std::string> whole = wholeLibraries(options, triple);
    command.insert(command.end(), whole.begin(), whole.end());
    for (const std::string& name : options.libraries)
    {
        const std::string own = folder + "/lib" + name + ".so";
        command.push_back(llvm::sys::fs::exists(own) ? own : "-l" + name);
    }
    if (options.usesCpp && !addCpp(triple, folder, command, problem))
    {
        return false;
    }
    command.insert(command.end(), {folder + "/libc.a", folder + "/liblog.so", folder + "/libdl.so", folder + "/libc.so"});
    static constexpr lld::DriverDef drivers[] = {{lld::Gnu, &lld::elf::link}};
    return run(command, drivers, problem);
}

/// The same for Windows. The C library is a part of Windows itself since version 10.
bool linkWindows(const LinkOptions& options, const llvm::Triple& triple, std::string& problem)
{
    std::string folder;
    if (!findSystemLibrary(triple, folder, problem))
    {
        return false;
    }
    std::vector<std::string> command = {"ld.lld", "-m",
        triple.isAArch64()      ? "arm64pe"
            : triple.isX86_64() ? "i386pep"
                                : "i386pe",
        "-Bstatic", "--gc-sections", "-o", options.output};
    if (!options.keepsDebugInfo)
    {
        command.emplace_back("-s");
    }
    if (!options.hasConsole)
    {
        command.insert(command.end(), {"--subsystem", "windows", "-e", "mainCRTStartup"});
    }
    if (options.isShared)
    {
        const llvm::StringRef name(options.output);
        command.insert(command.end(),
            {"-shared", "-e", triple.isArch64Bit() ? "DllMainCRTStartup" : "_DllMainCRTStartup@12", "--out-implib",
                (name.ends_with_insensitive(".dll") ? name.drop_back(4) : name).str() + ".lib"});
    }
    command.push_back(folder + (options.isShared ? "/startLibrary.o" : "/start.o"));
    command.insert(command.end(), options.objects.begin(), options.objects.end());
    const std::vector<std::string> whole = wholeLibraries(options, triple);
    command.insert(command.end(), whole.begin(), whole.end());
    if (options.usesCpp && !addCpp(triple, folder, command, problem))
    {
        return false;
    }
    std::vector<std::string> libraries = options.libraries;
    std::erase_if(libraries, isPartOfGlibc); // Those are all in the one library of Windows.
    libraries.insert(libraries.end(), std::begin(WindowsLibraries), std::end(WindowsLibraries));
    for (const char* part : {"conio", "convert", "environment", "filesystem", "heap", "locale", "math", "multibyte", "private", "process",
             "runtime", "stdio", "string", "time", "utility"})
    {
        libraries.push_back("api-ms-win-crt-" + std::string(part) + "-l1-1-0");
    }
    for (const std::string& name : libraries)
    {
        command.push_back("--Xlink=-nodefaultlib:" + name + ".lib"); // An object file may name it as well.
        std::vector<std::string> paths;
        if (!findWindowsLibrary(triple, folder, name, paths, problem))
        {
            return false;
        }
        if (paths.empty())
        {
            paths.push_back("-l" + name);
        }
        command.insert(command.end(), paths.begin(), paths.end());
    }
    command.push_back(folder + "/libc.a");
    static constexpr lld::DriverDef drivers[] = {{lld::MinGW, &lld::mingw::link}};
    return run(command, drivers, problem);
}

/// Whether a text has this name, and not only as a part of a longer one.
bool hasWord(llvm::StringRef text, llvm::StringRef word)
{
    const auto isInside = [&](size_t at) { return at < text.size() && (llvm::isAlnum(text[at]) || text[at] == '_' || text[at] == '$'); };
    for (size_t at = text.find(word); at != llvm::StringRef::npos; at = text.find(word, at + 1))
    {
        if ((at == 0 || !isInside(at - 1)) && !isInside(at + word.size()))
        {
            return true;
        }
    }
    return false;
}

/// Puts names into one of the files that go with a program for the web.
bool writeWebFile(
    const char* name, const std::vector<std::pair<llvm::StringRef, std::string>>& words, const std::string& path, std::string& problem)
{
    const LibraryModule* file = WebFiles;
    while (llvm::StringRef(file->name) != name)
    {
        ++file;
    }
    std::string text = file->text;
    for (const auto& [word, value] : words)
    {
        text.replace(text.find(word), word.size(), value);
    }
    std::error_code failure;
    llvm::raw_fd_ostream stream(path, failure);
    if (failure)
    {
        problem = "cannot write '" + path + "': " + failure.message();
        return false;
    }
    stream << text;
    return true;
}

/// Links a program for the web. It gets a JavaScript file that starts it, which is the name
/// of the output, and a page. Functions that no object file has are in the JavaScript
/// files of the program.
bool linkWeb(const LinkOptions& options, const llvm::Triple& triple, std::string& problem)
{
    std::string folder;
    if (!findSystemLibrary(triple, folder, problem))
    {
        return false;
    }
    llvm::SmallString<256> start(options.output);
    llvm::sys::path::replace_extension(start, "");
    const std::string program = start.str().str() + ".wasm";
    // Running out of stack hits the start of the memory, and not something else.
    std::vector<std::string> command = {"wasm-ld", "--no-entry", "--gc-sections", "--stack-first", "-z", "stack-size=1048576",
        "--max-memory=4294967296", "--export-table", "--growable-table", "--import-undefined", "--fatal-warnings", "-o", program,
        folder + "/start.o"};
    if (!options.keepsDebugInfo)
    {
        command.emplace_back("-s");
    }
    std::vector<std::pair<std::string, std::unique_ptr<llvm::MemoryBuffer>>> scripts;
    const std::vector<std::string> whole = wholeLibraries(options, triple);
    command.insert(command.end(), whole.begin(), whole.end());
    for (const std::string& object : options.objects)
    {
        if (llvm::sys::path::extension(object) != ".js")
        {
            command.push_back(object);
            continue;
        }
        llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> text = llvm::MemoryBuffer::getFile(object);
        if (!text)
        {
            problem = "cannot read '" + object + "': " + text.getError().message();
            return false;
        }
        const llvm::StringRef name = llvm::sys::path::filename(object);
        if (llvm::any_of(scripts, [&](const auto& script) { return llvm::sys::path::filename(script.first) == name; }))
        {
            problem = "two files are called '" + name.str() + "'";
            return false;
        }
        scripts.emplace_back(object, std::move(*text));
    }
    for (const std::string& name : options.libraries)
    {
        if (!llvm::is_contained({"m", "c", "pthread", "dl", "rt"}, name))
        {
            command.push_back("-l" + name);
        }
    }
    if (options.usesCpp && !addCpp(triple, folder, command, problem))
    {
        return false;
    }
    command.push_back(folder + "/libc.a");
    static constexpr lld::DriverDef drivers[] = {{lld::Wasm, &lld::wasm::link}};
    if (!run(command, drivers, problem))
    {
        return false;
    }

    // What is missing has to be in one of the scripts.
    llvm::Expected<llvm::object::OwningBinary<llvm::object::ObjectFile>> made = llvm::object::ObjectFile::createObjectFile(program);
    if (!made)
    {
        problem = llvm::toString(made.takeError());
        return false;
    }
    for (const llvm::wasm::WasmImport& wanted : llvm::cast<llvm::object::WasmObjectFile>(made->getBinary())->imports())
    {
        const bool isKnown = wanted.Module != "env" ||
            llvm::any_of(scripts, [&](const auto& script) { return hasWord(script.second->getBuffer(), wanted.Field); });
        if (!isKnown)
        {
            problem += "undefined symbol: " + wanted.Field.str() + "\n";
        }
    }
    if (!problem.empty())
    {
        llvm::sys::fs::remove(program);
        problem += "a function that is written in JavaScript needs its file among those of the program";
        return false;
    }
    const std::string name = llvm::sys::path::filename(start).str();
    std::string parts;
    for (const auto& [path, text] : scripts)
    {
        const std::string part = name + "." + llvm::sys::path::filename(path).str();
        const std::string target =
            (llvm::sys::path::parent_path(start) + (llvm::sys::path::has_parent_path(start) ? "/" : "") + part).str();
        if (const std::error_code failure = llvm::sys::fs::copy_file(path, target))
        {
            problem = "cannot write '" + target + "': " + failure.message();
            return false;
        }
        parts += (parts.empty() ? "" : ", ") + ("\"./" + part + "\"");
    }
    return writeWebFile("start.js", {{"@wasm@", name + ".wasm"}, {"@parts@", parts}}, options.output, problem) &&
        writeWebFile("page.html", {{"@name@", name}, {"@script@", llvm::sys::path::filename(options.output).str()}},
            start.str().str() + ".html", problem);
}

/// The same for macOS, where every program uses the library of the system.
bool linkMacos(const LinkOptions& options, const llvm::Triple& triple, std::string& problem)
{
    if (!options.frameworks.empty())
    {
        problem = "frameworks such as '" + options.frameworks[0] + "' need the SDK of Apple, which comes with Xcode";
        return false;
    }
    std::string folder;
    if (!findSystemLibrary(triple, folder, problem))
    {
        return false;
    }
    const std::string version = triple.getOSVersion().getAsString();
    std::vector<std::string> command = {
        "ld64.lld", "-arch", triple.isAArch64() ? "arm64" : "x86_64", "-platform_version", "macos", version, version, "-o", options.output};
    if (options.isShared)
    {
        command.insert(command.end(), {"-dylib", "-install_name", "@rpath/" + llvm::sys::path::filename(options.output).str()});
    }
    command.insert(command.end(), options.objects.begin(), options.objects.end());
    const std::vector<std::string> whole = wholeLibraries(options, triple);
    command.insert(command.end(), whole.begin(), whole.end());
    for (const std::string& name : options.libraries)
    {
        if (!llvm::is_contained({"m", "c", "pthread", "dl", "util", "System"}, name))
        {
            command.push_back("-l" + name);
        }
    }
    if (!options.numberLibrary.empty())
    {
        command.push_back(options.numberLibrary);
    }
    command.push_back(folder + "/libSystem.tbd");
    static constexpr lld::DriverDef drivers[] = {{lld::Darwin, &lld::macho::link}};
    return run(command, drivers, problem);
}

} // namespace

bool linkNames(
    const std::string& object, const std::string& script, const std::string& name, const std::string& output, std::string& problem)
{
    static constexpr lld::DriverDef drivers[] = {{lld::Gnu, &lld::elf::link}};
    return run({"ld.lld", "-shared", "--version-script", script, "-soname", name, "-o", output, object}, drivers, problem);
}

bool hasSystemLibrary(const llvm::Triple& triple)
{
    if (triple.isMacOSX())
    {
        return !findMacSdk().empty();
    }
    clang::IgnoringDiagConsumer ignore;
    clang::DiagnosticOptions options;
    clang::DiagnosticsEngine diagnostics(llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>(), options, &ignore, false);
    clang::driver::Driver driver("clang", triple.str(), diagnostics);
    driver.setCheckInputsExist(false); // It would not work out a command otherwise.
    // The names stay as they are here if there are no such files.
    const std::unique_ptr<clang::driver::Compilation> compilation(driver.BuildCompilation({"clang", "-pie", "program.o"}));
    int found = 0;
    if (triple.isWindowsMSVCEnvironment())
    {
        // In a developer prompt, Clang leaves the search to the variables that are set there.
        if (const std::optional<std::string> known = llvm::sys::Process::GetEnv("LIB"))
        {
            const std::string processor = llvm::sys::Process::GetEnv("VSCMD_ARG_TGT_ARCH").value_or("");
            const bool isMeant = processor.empty() || processor == (triple.isAArch64() ? "arm64" : triple.isX86_64() ? "x64" : "x86");
            llvm::SmallVector<llvm::StringRef> folders;
            llvm::StringRef(*known).split(folders, ';', -1, false);
            return isMeant && llvm::any_of(folders, [](llvm::StringRef folder) { return llvm::sys::fs::exists(folder + "/libcmt.lib"); });
        }
        for (const clang::driver::Command& job : compilation->getJobs())
        {
            for (llvm::StringRef argument : job.getArguments())
            {
                if (argument.consume_front("-libpath:"))
                {
                    found += llvm::sys::fs::exists(argument + "/libcmt.lib") ? 1 : 0;
                }
            }
        }
        return found != 0;
    }
    for (const clang::driver::Command& job : compilation->getJobs())
    {
        for (const llvm::StringRef argument : job.getArguments())
        {
            const llvm::StringRef name = llvm::sys::path::filename(argument);
            found += (name == "Scrt1.o" || name == "crtbeginS.o") && llvm::sys::fs::exists(argument) ? 1 : 0;
        }
    }
    return found == 2;
}

bool link(const LinkOptions& given, const llvm::Triple& triple, std::string& problem)
{
    LinkOptions options = given;
    // A static library names what it needs.
    if (options.isSelfContained && !triple.isMacOSX() && std::erase(options.libraries, "c++") != 0)
    {
        options.usesCpp = true;
    }
    if (options.isSelfContained)
    {
        return triple.isWasm()   ? linkWeb(options, triple, problem)
            : triple.isMusl()    ? linkLinux(options, triple, problem)
            : triple.isAndroid() ? linkAndroid(options, triple, problem)
            : triple.isOSLinux() ? linkGlibc(options, triple, problem)
            : triple.isMacOSX()  ? linkMacos(options, triple, problem)
                                 : linkWindows(options, triple, problem);
    }
    llvm::raw_string_ostream stream(problem);
    if (triple.getOS() == llvm::Triple::UnknownOS)
    {
        return linkBare(options, stream);
    }
    // Clang knows where each system keeps its C library and start-up code, so it
    // works out the command. It checks that the linker exists, and this program
    // is the linker.
    static int anchor = 0;
    const std::string self = llvm::sys::fs::getMainExecutable("tempra", &anchor);

    std::vector<std::string> arguments = {"clang", "-fuse-ld=lld", "-o", options.output};
    if (triple.isWindowsMSVCEnvironment())
    {
        arguments.push_back("-llegacy_stdio_definitions"); // See clangCommand().
        // The same parts of Windows as in linkWindows().
        arguments.insert(arguments.end(), {"-lkernel32", "-luser32", "-ladvapi32", "-lshell32", "-lbcrypt"});
    }
    else
    {
        arguments.push_back("--ld-path=" + self);
    }
    if (options.usesCpp)
    {
        arguments.push_back("--driver-mode=g++");
    }
    if (!options.sysroot.empty())
    {
        arguments.push_back("--sysroot=" + options.sysroot);
    }
    else if (triple.isOSDarwin())
    {
        if (const std::string sdk = findMacSdk(); !sdk.empty())
        {
            arguments.insert(arguments.end(), {"-isysroot", sdk});
        }
    }
    if (options.keepsDebugInfo)
    {
        arguments.push_back("-g");
    }
    else if (!triple.isOSDarwin() && !triple.isWindowsMSVCEnvironment())
    {
        arguments.push_back("-s");
    }
    const std::string name = llvm::sys::path::filename(options.output).str();
    if (options.isShared && triple.isOSDarwin())
    {
        arguments.insert(arguments.end(), {"-dynamiclib", "-install_name", "@rpath/" + name});
    }
    else if (options.isShared && triple.isOSWindows())
    {
        arguments.push_back("-shared");
    }
    else if (options.isShared)
    {
        // The library uses its own functions even if a program has the same names.
        arguments.insert(arguments.end(), {"-Wl,-soname," + name, "-Wl,--no-undefined", "-Wl,-Bsymbolic"});
    }
    if (!triple.isOSDarwin() && !triple.isOSWindows())
    {
        arguments.push_back(options.isShared ? "-shared" : "-pie");
        arguments.push_back("-Wl,--gc-sections");
        arguments.push_back("-Wl,--no-dependent-libraries"); // `options` has them already.
        arguments.push_back("-Wl,-z,relro,-z,now");
    }
    if (!options.script.empty())
    {
        arguments.insert(arguments.end(), {"-Xlinker", "-T", "-Xlinker", options.script});
    }
    arguments.insert(arguments.end(), options.objects.begin(), options.objects.end());
    for (const std::string& argument : wholeLibraries(options, triple))
    {
        arguments.insert(arguments.end(), {"-Xlinker", argument});
    }
    for (const std::string& library : options.libraries)
    {
        if (!triple.isOSWindows() || !isPartOfGlibc(library))
        {
            arguments.push_back("-l" + library);
        }
    }
    if (!options.numberLibrary.empty())
    {
        arguments.push_back(options.numberLibrary);
    }
    if (triple.isOSDarwin())
    {
        for (const std::string& framework : options.frameworks)
        {
            arguments.insert(arguments.end(), {"-framework", framework});
        }
    }
    if (triple.isWindowsMSVCEnvironment() && !options.hasConsole)
    {
        arguments.insert(arguments.end(), {"-Xlinker", "-subsystem:windows", "-Xlinker", "-entry:mainCRTStartup"});
    }
    std::vector<const char*> pointers;
    for (const std::string& argument : arguments)
    {
        pointers.push_back(argument.c_str());
    }

    clang::DiagnosticOptions diagnosticOptions;
    clang::TextDiagnosticPrinter printer(stream, diagnosticOptions);
    clang::DiagnosticsEngine diagnostics(llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>(), diagnosticOptions, &printer, false);
    clang::driver::Driver driver(self, triple.str(), diagnostics);
    const std::unique_ptr<clang::driver::Compilation> compilation(driver.BuildCompilation(pointers));
    if (compilation == nullptr || compilation->containsError() || diagnostics.hasErrorOccurred())
    {
        return false;
    }

    static constexpr lld::DriverDef drivers[] = {
        {lld::Gnu, &lld::elf::link}, {lld::Darwin, &lld::macho::link}, {lld::WinLink, &lld::coff::link}, {lld::MinGW, &lld::mingw::link}};
    const char* const flavor = triple.isOSDarwin() ? "ld64.lld" : triple.isWindowsMSVCEnvironment() ? "lld-link" : "ld.lld";
    for (const clang::driver::Command& job : compilation->getJobs())
    {
        if (!job.getCreator().isLinkJob())
        {
            stream << "cannot run '" << job.getExecutable() << "' while linking\n";
            return false;
        }
        std::vector<const char*> command = {flavor};
        command.insert(command.end(), job.getArguments().begin(), job.getArguments().end());
        const lld::Result result = lld::lldMain(command, stream, stream, drivers);
        if (result.retCode != 0)
        {
            return false;
        }
    }
    return true;
}

void nameSystemParts(const SystemParts& parts, llvm::Module& module)
{
    llvm::LLVMContext& context = module.getContext();
    const llvm::Triple& triple = module.getTargetTriple();
    const auto add = [&](const char* list, std::initializer_list<std::string> words)
    {
        std::vector<llvm::Metadata*> all;
        for (const std::string& word : words)
        {
            all.push_back(llvm::MDString::get(context, word));
        }
        module.getOrInsertNamedMetadata(list)->addOperand(llvm::MDNode::get(context, all));
    };
    for (const std::string& name : parts.libraries)
    {
        if (!triple.isOSBinFormatELF() && isPartOfGlibc(name))
        {
            continue; // Windows and macOS have those in one library.
        }
        if (triple.isOSWindows())
        {
            add("llvm.linker.options", {"/DEFAULTLIB:" + name + ".lib"});
        }
        else if (triple.isOSDarwin())
        {
            add("llvm.linker.options", {"-l" + name});
        }
        else if (triple.isOSBinFormatELF())
        {
            add("llvm.dependent-libraries", {name});
        }
    }
    if (triple.isOSDarwin())
    {
        for (const std::string& name : parts.frameworks)
        {
            add("llvm.linker.options", {"-framework", name});
        }
    }
}

void readSystemParts(const std::string& library, SystemParts& parts)
{
    const auto add = [](std::vector<std::string>& list, llvm::StringRef name)
    {
        if (!name.empty() && !llvm::is_contained(list, name))
        {
            list.push_back(name.str());
        }
    };
    const auto readObject = [&](const llvm::object::ObjectFile& object)
    {
        if (const auto* const file = llvm::dyn_cast<llvm::object::MachOObjectFile>(&object))
        {
            for (const auto& command : file->load_commands())
            {
                if (command.C.cmd != llvm::MachO::LC_LINKER_OPTION)
                {
                    continue;
                }
                const llvm::StringRef whole(command.Ptr, command.C.cmdsize);
                llvm::SmallVector<llvm::StringRef> words;
                whole.drop_front(sizeof(llvm::MachO::linker_option_command)).split(words, '\0', -1, false);
                if (words.size() == 2 && words[0] == "-framework")
                {
                    add(parts.frameworks, words[1]);
                }
                else if (words.size() == 1 && words[0].consume_front("-l"))
                {
                    add(parts.libraries, words[0]);
                }
            }
            return;
        }
        for (const llvm::object::SectionRef& section : object.sections())
        {
            const bool isElf = object.isELF() && llvm::object::ELFSectionRef(section).getType() == llvm::ELF::SHT_LLVM_DEPENDENT_LIBRARIES;
            llvm::Expected<llvm::StringRef> name = section.getName();
            const bool isCoff = object.isCOFF() && name && *name == ".drectve";
            llvm::consumeError(name.takeError());
            if (!isElf && !isCoff)
            {
                continue;
            }
            llvm::Expected<llvm::StringRef> text = section.getContents();
            if (!text)
            {
                llvm::consumeError(text.takeError());
                continue;
            }
            llvm::SmallVector<llvm::StringRef> words;
            text->split(words, isElf ? '\0' : ' ', -1, false);
            for (llvm::StringRef word : words)
            {
                if (isCoff && !word.consume_front_insensitive("/DEFAULTLIB:"))
                {
                    continue;
                }
                word = word.trim('"');
                word.consume_back_insensitive(".lib");
                // The C library has other names here.
                if (!isCoff || !llvm::is_contained({"libcmt", "libcmtd", "msvcrt", "msvcrtd", "oldnames"}, word.lower()))
                {
                    add(parts.libraries, word);
                }
            }
        }
    };
    llvm::Expected<llvm::object::OwningBinary<llvm::object::Binary>> binary = llvm::object::createBinary(library);
    if (!binary)
    {
        llvm::consumeError(binary.takeError());
        return;
    }
    const auto* const archive = llvm::dyn_cast<llvm::object::Archive>(binary->getBinary());
    if (archive == nullptr)
    {
        return;
    }
    llvm::Error failure = llvm::Error::success();
    for (const llvm::object::Archive::Child& child : archive->children(failure))
    {
        llvm::Expected<std::unique_ptr<llvm::object::Binary>> member = child.getAsBinary();
        if (!member)
        {
            llvm::consumeError(member.takeError());
        }
        else if (const auto* const object = llvm::dyn_cast<llvm::object::ObjectFile>(member->get()))
        {
            readObject(*object);
        }
    }
    llvm::consumeError(std::move(failure));
}

namespace
{

/// Adds everything that is in another static library.
bool addMembers(const llvm::NewArchiveMember& library, std::vector<llvm::NewArchiveMember>& all,
    std::vector<std::unique_ptr<llvm::object::Archive>>& open, std::string& problem)
{
    llvm::Expected<std::unique_ptr<llvm::object::Archive>> archive = llvm::object::Archive::create(library.Buf->getMemBufferRef());
    if (!archive)
    {
        problem = llvm::toString(archive.takeError());
        return false;
    }
    llvm::Error failure = llvm::Error::success();
    for (const llvm::object::Archive::Child& child : (*archive)->children(failure))
    {
        llvm::Expected<llvm::NewArchiveMember> member = llvm::NewArchiveMember::getOldMember(child, true);
        if (!member)
        {
            problem = llvm::toString(member.takeError());
            break;
        }
        all.push_back(std::move(*member));
    }
    if (failure)
    {
        problem = llvm::toString(std::move(failure));
    }
    open.push_back(std::move(*archive)); // The names of the members are in there.
    return problem.empty();
}

} // namespace

bool makeArchive(const std::vector<std::pair<std::string, std::string>>& members, const std::string& output, const llvm::Triple& triple,
    std::string& problem)
{
    std::vector<llvm::NewArchiveMember> all;
    std::vector<llvm::NewArchiveMember> libraries;
    std::vector<std::unique_ptr<llvm::object::Archive>> open;
    for (const auto& [name, path] : members)
    {
        llvm::Expected<llvm::NewArchiveMember> member = llvm::NewArchiveMember::getFile(path, true);
        if (!member)
        {
            problem = llvm::toString(member.takeError());
            return false;
        }
        if (llvm::identify_magic(member->Buf->getBuffer()) == llvm::file_magic::archive)
        {
            if (!addMembers(*member, all, open, problem))
            {
                return false;
            }
            libraries.push_back(std::move(*member));
            continue;
        }
        member->MemberName = name;
        all.push_back(std::move(*member));
    }
    const auto kind = triple.isOSDarwin() ? llvm::object::Archive::K_DARWIN
        : triple.isOSWindows()            ? llvm::object::Archive::K_COFF
                                          : llvm::object::Archive::K_GNU;
    if (llvm::Error failure = llvm::writeArchive(output, all, llvm::SymtabWritingMode::NormalSymtab, kind, true, false))
    {
        problem = llvm::toString(std::move(failure));
        return false;
    }
    return true;
}

} // namespace tempra
