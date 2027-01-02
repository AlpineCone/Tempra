#include "c/SystemLibrary.h"

#include "Library.h"
#include "backend/Linker.h"
#include "backend/Target.h"
#include "c/Archives.h"
#include "c/Compile.h"
#include "c/Progress.h"

#include <algorithm>
#include <llvm/ADT/ScopeExit.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/ADT/StringSet.h>
#include <llvm/Object/COFFImportFile.h>
#include <llvm/Object/COFFModuleDefinition.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Threading.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/thread.h>
#include <llvm/Support/xxhash.h>
#include <llvm/TargetParser/Triple.h>

#include <atomic>
#include <iostream>
#include <mutex>
#include <set>
#include <tuple>
#include <vector>

namespace tempra
{

namespace
{

/// Changes whenever the same sources are compiled in another way, so that old
/// results are not used again.
constexpr llvm::StringRef Recipe = "13 " LLVM_VERSION_STRING;

/// A file to compile, and its name in the end.
struct Source
{
    std::string path; ///< In the virtual folder.
    std::string object;
    std::vector<std::string> flags;
};

/// A name for the object file of a source file, without folders.
std::string objectName(llvm::StringRef path)
{
    std::string name = path.str() + ".o";
    std::ranges::replace(name, '/', '.');
    return name;
}

/// Adds the C and assembly files in one of these folders. A file for one processor
/// takes the place of the general one with the same name, if `fits` accepts its name.
void addFolders(
    const std::vector<llvm::StringRef>& folders, const std::string& processor, const std::vector<std::string>& flags,
    std::vector<Source>& sources, llvm::function_ref<bool(llvm::StringRef)> fits = [](llvm::StringRef) { return true; })
{
    llvm::StringSet<> replaced;
    const auto forEachSource = [&](const auto& visit)
    {
        for (const auto& [path, text] : linuxFiles())
        {
            const llvm::StringRef name(path);
            const llvm::StringRef ending = llvm::sys::path::extension(name);
            if ((ending == ".c" || ending == ".s" || ending == ".S") &&
                llvm::any_of(folders, [&](llvm::StringRef folder) { return name.starts_with(folder); }))
            {
                visit(name);
            }
        }
    };
    const auto ownerOf = [](llvm::StringRef name)
    {
        const llvm::StringRef folder = llvm::sys::path::filename(llvm::sys::path::parent_path(name));
        return llvm::is_contained({"x86_64", "aarch64", "i386", "arm"}, folder) ? folder : "";
    };
    forEachSource(
        [&](llvm::StringRef name)
        {
            if (ownerOf(name) == processor && fits(llvm::sys::path::stem(name)))
            {
                const llvm::StringRef folder = llvm::sys::path::parent_path(llvm::sys::path::parent_path(name));
                replaced.insert((folder + "/" + llvm::sys::path::stem(name)).str());
            }
        });
    forEachSource(
        [&](llvm::StringRef name)
        {
            const llvm::StringRef own = ownerOf(name);
            if ((own == processor && fits(llvm::sys::path::stem(name))) || (own.empty() && !replaced.contains(name.drop_back(2))))
            {
                sources.push_back({"linux/" + name.str(), objectName(name), flags});
            }
        });
}

/// Whether an ARM32 has the instructions that a file of the compiler library uses.
bool fitsArm(const llvm::Triple& triple, llvm::StringRef name)
{
    if (triple.getOS() != llvm::Triple::UnknownOS)
    {
        return true;
    }
    // Without a system there may be no registers for floats, and nobody else who shares the memory.
    if (name.contains("_vfp_") || name.starts_with("sync_"))
    {
        return false;
    }
    const llvm::Triple::SubArchType kind = triple.getSubArch();
    const bool isSmall = kind == llvm::Triple::ARMSubArch_v6m || kind == llvm::Triple::ARMSubArch_v8m_baseline;
    return !isSmall ||
        !(name.starts_with("clz") || name.starts_with("switch") || name.starts_with("bswap") || name.contains("divmodsi4") ||
            name.contains("modsi3") || name == "fp_mode");
}

/// The functions of the compiler library, for numbers that processors cannot
/// handle by themselves.
void addBuiltins(const llvm::Triple& triple, const std::vector<std::string>& common, std::vector<Source>& sources)
{
    const std::string processor = processorOf(triple);
    std::vector<std::string> flags = common;
    flags.insert(flags.end(), {"-std=c11", "-fno-builtin", "-DCRT_HAS_128BIT", "-fvisibility=hidden"});
    if (processor != "wasm32")
    {
        flags.emplace_back("-DCOMPILER_RT_HAS_FLOAT16");
    }
    // Clang only has a name for a float128 where programs in C have one too.
    const bool isNamed = triple.isX86() || triple.isAArch64() ? triple.isOSLinux() || triple.isWindowsGNUEnvironment() : triple.isWasm();
    const bool hasName = isNamed && !(triple.isAArch64() && triple.isOSWindows());
    if (!hasName)
    {
        flags.insert(flags.end(), {"-Xclang", "-mlong-double-128"});
    }
    if ((triple.isARM() || triple.isThumb()) && triple.getEnvironmentName().ends_with("hf"))
    {
        flags.emplace_back("-DCOMPILER_RT_ARMHF_TARGET");
    }
    // Numbers with 80 bits exist only on x86, and not on Android.
    const bool hasLong80 = triple.isX86() && hasName && !triple.isAndroid();
    std::vector<Source> all;
    addFolders({"builtins/"}, processor, flags, all, [&](llvm::StringRef name) { return processor != "arm" || fitsArm(triple, name); });
    for (Source& source : all)
    {
        const llvm::StringRef name(source.object);
        if (triple.isWasm() && (name.contains("extendhftf") || name.contains("trunctfhf")))
        {
            // There, a float16 is passed on as the whole number with its bits.
            source.flags.insert(source.flags.end(), {"-DCOMPILER_RT_HAS_FLOAT16", "-D_Float16=__UINT16_TYPE__"});
        }
        if (hasLong80 || !(name.contains("xf") || name.contains("xc3")))
        {
            sources.push_back(std::move(source));
        }
    }
    sources.push_back({"linux/runtime.c", "tempra.o", flags});
}

std::vector<Source> linuxSources(const llvm::Triple& triple, const std::vector<std::string>& common)
{
    const std::string processor = processorOf(triple);
    std::vector<Source> sources;
    addBuiltins(triple, common, sources);
    std::vector<std::string> flags = common;
    flags.insert(flags.end(), {"-std=c99", "-ffreestanding", "-frounding-math", "-fno-strict-aliasing", "-D_XOPEN_SOURCE=700"});
    // In this order the headers inside of musl hide those for everyone.
    for (const std::string& path : {"arch/" + processor, std::string("arch/generic"), std::string("src/include"),
             std::string("src/internal"), "bits/" + processor, std::string("include")})
    {
        flags.push_back("-I" + std::string(VirtualFolder) + "/linux/musl/" + path);
    }
    addFolders({"musl/src/"}, processor, flags, sources);
    if (processor == "i386" || processor == "arm")
    {
        addFolders({"musl/compat/"}, processor, flags, sources); // Functions for times with 32 bits.
    }
    // Slow parts of musl, which `memory.c` and `allocator.c` stand in for.
    static constexpr llvm::StringRef slow[] = {"string/memcpy.", "string/memmove.", "string/memset.", "string/memcmp.", "string/bcmp.",
        "malloc/mallocng/", "malloc/lite_malloc.", "malloc/malloc.", "malloc/free.", "malloc/calloc.", "malloc/libc_calloc.",
        "malloc/realloc."};
    std::erase_if(sources,
        [&](const Source& source)
        {
            std::string name = source.path;
            const size_t folder = name.find("/" + processor + "/");
            if (folder != std::string::npos)
            {
                name.erase(folder, processor.size() + 1);
            }
            return llvm::any_of(slow, [&](llvm::StringRef each) { return llvm::StringRef(name).contains("/musl/src/" + each.str()); });
        });
    sources.push_back({"linux/memory.c", "memory.o", flags});
    sources.push_back({"linux/allocator.c", "allocator.o", flags});
    sources.back().flags.emplace_back("-DIN_MUSL");
    sources.push_back({"linux/musl/crt/rcrt1.c", "start.o", flags});
    return sources;
}

/// musl again, with the few parts that ask a system replaced. Its headers for arm64 also fit
/// processors with 32 bits, where they differ.
std::vector<Source> webSources(const llvm::Triple& triple, const std::vector<std::string>& common)
{
    std::vector<Source> sources;
    addBuiltins(triple, common, sources);
    std::vector<std::string> flags = common;
    flags.insert(flags.end(), {"-std=c99", "-ffreestanding", "-frounding-math", "-fno-strict-aliasing", "-D_XOPEN_SOURCE=700"});
    for (const char* path :
        {"web/arch", "linux/musl/arch/generic", "linux/musl/arch/aarch64", "linux/musl/src/include", "linux/musl/src/internal"})
    {
        flags.push_back("-I" + std::string(VirtualFolder) + "/" + path);
    }
    addFolders({"musl/src/"}, "wasm32", flags, sources);
    // These need the stack of a processor, or several threads.
    std::erase_if(sources, [](const Source& source) { return llvm::StringRef(source.path).contains("/musl/src/ldso/"); });
    flags.insert(flags.end(), {"-std=gnu11", "-D_GNU_SOURCE"});
    sources.push_back({"web/runtime.c", "start.o", flags});
    flags.push_back("-mexception-handling");
    sources.push_back({"web/setjmp.c", "setjmp.o", flags});
    return sources;
}

/// What is in a program besides glibc, which is a part of the system.
std::vector<Source> glibcSources(const llvm::Triple& triple, const std::vector<std::string>& common)
{
    const std::string processor = processorOf(triple);
    std::vector<Source> sources;
    addBuiltins(triple, common, sources);
    std::vector<std::string> flags = common;
    flags.insert(flags.end(), {"-fno-builtin", "-fvisibility=hidden"});
    sources.push_back({"glibc/runtime.c", "glibc.o", flags});
    flags.emplace_back("-DSTART_PROGRAM");
    sources.push_back({"glibc/runtime.c", "start.o", flags});
    flags.back() = "-DSTART_LIBRARY";
    sources.push_back({"glibc/runtime.c", "startLibrary.o", flags});
    return sources;
}

/// What is in an app besides the C library, which is a part of the phone.
std::vector<Source> androidSources(const llvm::Triple& triple, const std::vector<std::string>& common)
{
    const std::string processor = processorOf(triple);
    std::vector<Source> sources;
    addBuiltins(triple, common, sources);
    std::vector<std::string> flags = common;
    flags.insert(flags.end(), {"-fno-builtin", "-fvisibility=hidden"});
    sources.push_back({"android/runtime.c", "android.o", flags});
    flags.emplace_back("-DSTART_LIBRARY");
    sources.push_back({"android/runtime.c", "startLibrary.o", flags});
    return sources;
}

/// The files of mingw-w64 for a library, which is `c` or has a name for programs.
std::vector<Source> windowsSources(const llvm::Triple& triple, const std::vector<std::string>& common, llvm::StringRef library)
{
    const std::string processor = processorOf(triple);
    std::vector<Source> sources;
    // As in the makefile of mingw-w64.
    std::vector<std::string> flags = common;
    flags.insert(flags.end(),
        {"-std=gnu99", "-fno-builtin", "-D_CRTBLD", "-D_WIN32_WINNT=0x0f00", "-D__MSVCRT_VERSION__=0x600", "-D__USE_MINGW_ANSI_STDIO=0",
            "-I" + std::string(VirtualFolder) + "/windows/crt/include"});
    const auto add = [&](llvm::StringRef name, const std::string& object, const char* define)
    {
        Source& made = sources.emplace_back("windows/crt/" + name.str(), object, flags);
        if (define != nullptr)
        {
            made.flags.emplace_back(define);
        }
    };
    for (const auto& [path, text] : windowsFiles())
    {
        if (path == "sources/" + processor)
        {
            llvm::SmallVector<llvm::StringRef> lines;
            text.split(lines, '\n', -1, false);
            for (const llvm::StringRef line : lines)
            {
                const auto [owner, name] = line.split(' ');
                const bool isUcrt = owner == "ucrt";
                if (owner == library || (isUcrt && library == "c"))
                {
                    add(name, objectName(name), isUcrt ? "-D__LIBMSVCRT__" : nullptr);
                }
            }
        }
    }
    if (library == "c")
    {
        addBuiltins(triple, common, sources);
        add("crt/crtexe.c", "start.o", "-D_SYSCRT=1");
        add("crt/crtdll.c", "startLibrary.o", "-D_SYSCRT=1");
    }
    return sources;
}

/// The library of C++ from LLVM, with what exceptions need.
std::vector<Source> cppSources(const llvm::Triple& triple)
{
    const std::string folder = std::string(VirtualFolder) + "/cpp/";
    std::vector<std::string> common = {"-w", "-O2", "-fvisibility=hidden", "-fvisibility-inlines-hidden"};
    if (triple.isAArch64() && !triple.isOSWindows())
    {
        common.emplace_back("-mno-outline-atomics");
    }
    std::vector<std::string> standard = common;
    standard.insert(standard.end(),
        {"-D_LIBCPP_BUILDING_LIBRARY", "-DLIBCXX_BUILDING_LIBCXXABI", "-DLIBC_NAMESPACE=__llvm_libc_common_utils",
            "-I" + folder + "libcxx/src", "-I" + folder + "libc"});
    if (triple.isMusl() || triple.isWasm())
    {
        standard.push_back("-I" + folder + "musl");
    }
    std::vector<std::string> language = common;
    language.insert(language.end(),
        {"-D_LIBCPP_BUILDING_LIBRARY", "-D_LIBCXXABI_BUILDING_LIBRARY", "-D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS",
            "-I" + folder + "libcxxabi/src", "-I" + folder + "libcxx/src"});
    if (triple.isAndroid() || usesGlibc(triple))
    {
        language.emplace_back("-DHAVE___CXA_THREAD_ATEXIT_IMPL");
    }
    std::vector<std::string> unwinding = common;
    unwinding.insert(unwinding.end(),
        {"-D_LIBUNWIND_IS_NATIVE_ONLY", "-D_LIBUNWIND_HIDE_SYMBOLS", "-funwind-tables", "-I" + folder + "libunwind/include"});

    std::vector<Source> sources;
    for (const auto& [path, text] : cppFiles())
    {
        const llvm::StringRef name(path);
        const llvm::StringRef ending = llvm::sys::path::extension(name);
        const std::vector<std::string>* flags = name.starts_with("libcxx/") ? &standard
            : name.starts_with("libcxxabi/")                                ? &language
                                                                            : &unwinding;
        const llvm::StringRef file = llvm::sys::path::filename(name);
        // The other part has these functions, too.
        const bool isTwice = name == "libcxx/src/new.cpp" || file == "cxa_noexception.cpp" || file == "int128_builtins.cpp";
        const bool isElsewhere =
            (name.contains("/win32/") && !triple.isOSWindows()) || (file == "cxa_thread_atexit.cpp" && triple.isOSWindows());
        if ((ending != ".cpp" && ending != ".c" && ending != ".S") || isTwice || isElsewhere)
        {
            continue;
        }
        Source& made = sources.emplace_back("cpp/" + path, objectName(name), *flags);
        if (flags != &unwinding)
        {
            made.flags.emplace_back(flags == &standard ? "-std=c++26" : "-std=c++23"); // As LLVM compiles them.
        }
        else if (ending == ".cpp")
        {
            made.flags.insert(made.flags.end(), {"-fno-rtti", "-fno-exceptions"});
        }
        else if (ending == ".c")
        {
            made.flags.insert(made.flags.end(), {"-std=c99", triple.isWasm() ? "-fwasm-exceptions" : "-fexceptions"});
        }
    }
    return sources;
}

/// Compiles all files at once on all processors.
bool compileAll(const std::vector<Source>& sources, const llvm::Triple& triple, const std::string& folder, bool isCpp, std::string& problem)
{
    COptions options{.triple = triple.str(), .sysroot = {}, .includePaths = {}, .defines = {}, .isSelfContained = true};
    options.isLibraryItself = true;
    options.isCpp = isCpp;
    std::atomic<size_t> next = 0;
    std::mutex lock;
    Progress progress(sources.size());
    const auto work = [&]
    {
        for (size_t i = next++; i < sources.size(); i = next++)
        {
            std::string messages;
            const Source& source = sources[i];
            progress.start(source.path);
            if (!compileInternal(source.path, options, source.flags, folder + "/" + source.object, messages))
            {
                const std::scoped_lock guard(lock);
                problem += source.path + "\n" + messages;
                next = sources.size();
            }
        }
    };
    std::vector<llvm::thread> threads;
    for (unsigned i = 1; i < llvm::hardware_concurrency().compute_thread_count(); ++i)
    {
        // The default is too small for Clang on some systems.
        threads.emplace_back(std::optional<unsigned>(8u << 20), work);
    }
    work();
    for (llvm::thread& thread : threads)
    {
        thread.join();
    }
    return problem.empty();
}

/// The files of a library for a system, which is `c` or one of Windows.
std::vector<Source> sourcesOf(const llvm::Triple& triple, llvm::StringRef library)
{
    std::vector<std::string> common = {"-w", "-O2", "-fno-stack-protector", "-fomit-frame-pointer"};
    if (triple.isOSLinux())
    {
        common.emplace_back("-fno-asynchronous-unwind-tables");
    }
    if (triple.isAArch64())
    {
        common.emplace_back("-mno-outline-atomics");
    }
    if (triple.isAndroid())
    {
        return androidSources(triple, common);
    }
    if (triple.isWasm())
    {
        return webSources(triple, common);
    }
    if (usesGlibc(triple))
    {
        return glibcSources(triple, common);
    }
    return triple.isOSLinux() ? linuxSources(triple, common) : windowsSources(triple, common, library);
}

/// Compiles these files into a static library in this folder. Those whose names
/// begin with `start` become files next to it.
bool makeLibrary(
    const std::vector<Source>& sources, const std::string& folder, const llvm::Triple& triple, std::string& problem, bool isCpp = false)
{
    if (!compileAll(sources, triple, folder, isCpp, problem))
    {
        return false;
    }
    std::vector<std::pair<std::string, std::string>> members;
    for (const Source& source : sources)
    {
        if (!llvm::StringRef(source.object).starts_with("start"))
        {
            members.emplace_back(source.object, folder + "/" + source.object);
        }
    }
    if (!makeArchive(members, folder + "/libc.a", triple, problem))
    {
        return false;
    }
    for (const auto& [name, path] : members)
    {
        llvm::sys::fs::remove(path);
    }
    return true;
}

/// Calls `make` with an empty folder that gets its real name when it is complete, so
/// that several compilers can do this at the same time. Returns false after a problem.
bool makeFolder(const std::string& folder, std::string& problem, llvm::function_ref<bool(const std::string&)> make)
{
    const std::string parent = llvm::sys::path::parent_path(folder).str();
    llvm::SmallString<128> unfinished;
    std::error_code failure = llvm::sys::fs::create_directories(parent);
    if (!failure)
    {
        failure = llvm::sys::fs::createUniqueDirectory(parent + "/unfinished", unfinished);
    }
    if (failure)
    {
        problem = "cannot write to '" + parent + "': " + failure.message();
        return false;
    }
    const llvm::scope_exit cleanup([&] { llvm::sys::fs::remove_directories(unfinished); });
    if (!make(unfinished.str().str()))
    {
        return false;
    }
    failure = llvm::sys::fs::rename(unfinished, folder);
    if (failure && !llvm::sys::fs::exists(folder))
    { // Someone else was not faster.
        problem = "cannot write '" + folder + "': " + failure.message();
        return false;
    }
    return true;
}

/// Makes the import library of a DLL from the names in it.
bool makeImportLibrary(llvm::StringRef names, const std::string& path, const llvm::Triple& triple, std::string& problem)
{
    const auto machine = triple.isAArch64() ? llvm::COFF::IMAGE_FILE_MACHINE_ARM64
        : triple.isX86_64()                 ? llvm::COFF::IMAGE_FILE_MACHINE_AMD64
                                            : llvm::COFF::IMAGE_FILE_MACHINE_I386;
    llvm::Expected<llvm::object::COFFModuleDefinition> read =
        llvm::object::parseCOFFModuleDefinition(llvm::MemoryBufferRef(names, path), machine, true, true);
    if (read && machine == llvm::COFF::IMAGE_FILE_MACHINE_I386)
    {
        // The object files have the size of the parameters at the end of most names, and the DLLs do not.
        for (llvm::object::COFFShortExport& each : read->Exports)
        {
            if (each.ImportName.empty() && !llvm::StringRef(each.Name).starts_with("?"))
            {
                each.SymbolName = each.Name;
                each.Name = each.Name.substr(0, each.Name.find('@', 1));
            }
        }
    }
    llvm::Error failure = read ? llvm::object::writeImportLibrary(read->OutputFile, path, read->Exports, machine, true) : read.takeError();
    if (failure)
    {
        problem = "cannot make '" + path + "': " + llvm::toString(std::move(failure));
        return false;
    }
    return true;
}

/// Writes which names the system library of macOS has, as linkers for it expect that.
bool describeMacos(const std::string& folder, const llvm::Triple& triple, std::string& problem)
{
    std::error_code failure;
    llvm::raw_fd_ostream file(folder + "/libSystem.tbd", failure);
    if (failure)
    {
        problem = "cannot write to '" + folder + "': " + failure.message();
        return false;
    }
    const char* const target = triple.isAArch64() ? "arm64-macos" : "x86_64-macos";
    file << "--- !tapi-tbd\ntbd-version: 4\ntargets: [ " << target << " ]\ninstall-name: '/usr/lib/libSystem.B.dylib'\n"
         << "exports:\n  - targets: [ " << target << " ]\n    symbols: [ ";
    for (const auto& [name, text] : macosFiles())
    {
        if (name == "names/" + processorOf(triple))
        {
            llvm::SmallVector<llvm::StringRef> names;
            text.split(names, '\n', -1, false);
            llvm::interleaveComma(names, file, [&](llvm::StringRef each) { file << '\'' << each << '\''; });
        }
    }
    file << " ]\n...\n";
    return true;
}

/// Makes shared libraries that have the same names in them as those of the system and
/// nothing else. A program that is linked with them asks for the real ones when it starts.
bool makeNames(const std::string& folder, const llvm::Triple& triple, std::string& problem)
{
    const std::string start = "names/" + processorOf(triple) + "/";
    const bool isGlibc = usesGlibc(triple);
    for (const auto& [path, names] : isGlibc ? glibcFiles() : androidFiles())
    {
        llvm::StringRef library(path);
        if (!library.consume_front(start))
        {
            continue;
        }
        std::string text;
        std::set<llvm::StringRef> versions;
        llvm::SmallVector<llvm::StringRef> lines;
        names.split(lines, '\n', -1, false);
        for (size_t i = 0; i < lines.size(); ++i)
        {
            // A name, for glibc the version that programs get, and the size if it is a variable.
            auto [name, size] = lines[i].split(' ');
            std::string own = name.str();
            std::string version;
            if (isGlibc)
            {
                llvm::StringRef number;
                std::tie(number, size) = size.split(' ');
                versions.insert(number);
                own = "symbol" + std::to_string(i);
                version = ".symver " + own + ", " + name.str() + "@@GLIBC_" + number.str() + ", remove\n";
            }
            const bool isVariable = !size.empty();
            text += (isVariable ? ".data\n" : ".text\n") + (".balign 16\n.globl " + own + "\n.type " + own) +
                (isVariable ? ", %object\n.size " + own + ", " + size.str() + "\n" : ", %function\n") + version + own + ": .zero " +
                (isVariable ? size.str() : "8") + "\n";
        }
        const std::string place = folder + "/" + library.str();
        std::error_code failure;
        llvm::raw_fd_ostream script(place + ".map", failure);
        if (failure)
        {
            problem = "cannot write to '" + folder + "': " + failure.message();
            return false;
        }
        for (const llvm::StringRef version : versions)
        {
            script << "GLIBC_" << version << " { };\n";
        }
        if (versions.empty())
        {
            script << "{ global: *; };\n";
        }
        script.close();
        if (!assemble(text, library.str(), triple.str(), place + ".o", problem) ||
            !linkNames(place + ".o", place + ".map", isGlibc ? glibcName(library, triple) : "lib" + library.str() + ".so",
                folder + "/lib" + library.str() + ".so", problem))
        {
            return false;
        }
        llvm::sys::fs::remove(place + ".o");
        llvm::sys::fs::remove(place + ".map");
    }
    return true;
}

} // namespace

bool usesGlibc(const llvm::Triple& triple)
{
    return triple.isOSLinux() && !triple.isMusl() && !triple.isAndroid();
}

std::string glibcName(llvm::StringRef library, const llvm::Triple& triple)
{
    if (library == "ld")
    {
        return triple.isAArch64() ? "ld-linux-aarch64.so.1"
            : triple.isARM()      ? "ld-linux-armhf.so.3"
            : triple.isX86_64()   ? "ld-linux-x86-64.so.2"
                                  : "ld-linux.so.2";
    }
    return "lib" + library.str() +
        (library == "c" || library == "m"                ? ".so.6"
                : library == "dl" || library == "resolv" ? ".so.2"
                : library == "pthread"                   ? ".so.0"
                                                         : ".so.1");
}

bool isPartOfGlibc(llvm::StringRef library)
{
    return llvm::is_contained({"m", "c", "pthread", "dl", "rt", "util", "resolv"}, library);
}

bool hasOwnLibrary(const llvm::Triple& triple)
{
    return triple.isWasm() ||
        ((triple.isOSLinux() || triple.isOSWindows() || triple.isMacOSX()) && (triple.isX86() || triple.isAArch64() || triple.isARM()) &&
            !(triple.isMacOSX() && triple.isArch32Bit()) && !(triple.isOSWindows() && triple.isARM()));
}

bool findSystemLibrary(const llvm::Triple& triple, std::string& result, std::string& problem)
{
    const bool isGlibc = usesGlibc(triple);
    std::string all = Recipe.str() + LinuxRuntime + (isGlibc ? GlibcRuntime : triple.isAndroid() ? AndroidRuntime : "");
    for (const LibraryModule* file = WebFiles; triple.isWasm() && file->name != nullptr; ++file)
    {
        all += file->text;
    }
    const std::vector<PackedArchive> parts = isGlibc ? std::vector{PackedLinux, PackedGlibc}
        : triple.isAndroid()                         ? std::vector{PackedLinux, PackedAndroid}
        : triple.isOSLinux() || triple.isWasm()      ? std::vector{PackedLinux}
        : triple.isMacOSX()                          ? std::vector{PackedMacos}
                                                     : std::vector{PackedLinux, PackedWindows};
    for (const PackedArchive& part : parts)
    {
        const llvm::XXH128_hash_t hash = llvm::xxh3_128bits(llvm::ArrayRef(reinterpret_cast<const uint8_t*>(part.bytes), part.packedSize));
        all += llvm::utohexstr(hash.high64) + llvm::utohexstr(hash.low64);
    }
    const std::string id = llvm::utohexstr(llvm::xxh3_64bits(all), true, 16);
    const std::string system = isGlibc ? "glibc"
        : triple.isAndroid()           ? "android"
        : triple.isOSLinux()           ? "linux"
        : triple.isMacOSX()            ? "macos"
        : triple.isWasm()              ? "web"
                                       : "windows";

    llvm::SmallString<128> folder;
    if (!llvm::sys::path::cache_directory(folder))
    {
        llvm::sys::path::system_temp_directory(false, folder);
    }
    llvm::sys::path::append(
        folder, "tempra", system + "-" + (triple.isARM() ? triple.getArchName().str() : processorOf(triple)) + "-" + id);
    result = folder.str();
    if (llvm::sys::fs::exists(folder))
    {
        return true;
    }

    if (triple.isMacOSX())
    {
        return makeFolder(result, problem, [&](const std::string& unfinished) { return describeMacos(unfinished, triple, problem); });
    }
    if (Progress::isShown)
    {
        std::cerr << "Compiling the system library for " << (isGlibc ? "linux" : system) << " on " << processorOf(triple)
                  << ", which happens only once.\n";
    }
    return makeFolder(result, problem,
        [&](const std::string& unfinished)
        {
            return makeLibrary(sourcesOf(triple, "c"), unfinished, triple, problem) &&
                (!(isGlibc || triple.isAndroid()) || makeNames(unfinished, triple, problem));
        });
}

std::set<std::string, std::less<>> windowsFunctions(const std::vector<std::string>& libraries)
{
    std::set<std::string, std::less<>> found;
    for (const auto& [path, text] : windowsFiles())
    {
        llvm::StringRef name(path);
        if (!name.consume_front("names/i386/") || !name.consume_back(".def") || !llvm::is_contained(libraries, name))
        {
            continue;
        }
        llvm::SmallVector<llvm::StringRef> lines;
        text.split(lines, '\n', -1, false);
        for (const llvm::StringRef line : lines)
        {
            // Such as `Beep@8`. A number behind a space is only another name.
            const auto [function, size] = line.substr(0, line.find_first_of(" \t")).split('@');
            if (!function.empty() && !size.empty())
            {
                found.insert(function.str());
            }
        }
    }
    return found;
}

bool findNumberLibrary(const llvm::Triple& given, std::string& path, std::string& problem)
{
    llvm::Triple triple = given;
    if (triple.isWindowsMSVCEnvironment())
    {
        triple.setEnvironment(llvm::Triple::GNU); // Clang says less about large numbers to those who expect the compiler of Microsoft.
    }
    const llvm::XXH128_hash_t hash =
        llvm::xxh3_128bits(llvm::ArrayRef(reinterpret_cast<const uint8_t*>(PackedLinux.bytes), PackedLinux.packedSize));
    const std::string all = Recipe.str() + LinuxRuntime + triple.str() + llvm::utohexstr(hash.high64) + llvm::utohexstr(hash.low64);
    llvm::SmallString<128> folder;
    if (!llvm::sys::path::cache_directory(folder))
    {
        llvm::sys::path::system_temp_directory(false, folder);
    }
    llvm::sys::path::append(folder, "tempra", "numbers-" + processorOf(triple) + "-" + llvm::utohexstr(llvm::xxh3_64bits(all), true, 16));
    path = folder.str().str() + "/libc.a";
    if (llvm::sys::fs::exists(folder))
    {
        return true;
    }
    if (Progress::isShown)
    {
        std::cerr << "Compiling the functions for large numbers on " << processorOf(triple) << ", which happens only once.\n";
    }
    std::vector<Source> sources;
    addBuiltins(triple, {"-w", "-O2", "-ffreestanding", "-fno-stack-protector", "-fomit-frame-pointer"}, sources);
    return makeFolder(
        folder.str().str(), problem, [&](const std::string& unfinished) { return makeLibrary(sources, unfinished, triple, problem); });
}

bool findCppLibrary(const llvm::Triple& triple, const std::string& folder, std::string& path, std::string& problem)
{
    static const std::string id = []
    {
        const llvm::ArrayRef bytes(reinterpret_cast<const uint8_t*>(PackedCpp.bytes), PackedCpp.packedSize);
        return llvm::utohexstr(llvm::xxh3_64bits(bytes), true, 16);
    }();
    const std::string own = folder + "/cpp-" + id;
    path = own + "/libc.a";
    if (llvm::sys::fs::exists(own))
    {
        return true;
    }
    if (Progress::isShown)
    {
        std::cerr << "Compiling the library of C++, which happens only once.\n";
    }
    return makeFolder(
        own, problem, [&](const std::string& unfinished) { return makeLibrary(cppSources(triple), unfinished, triple, problem, true); });
}

bool findWindowsLibrary(
    const llvm::Triple& triple, const std::string& folder, const std::string& name, std::vector<std::string>& paths, std::string& problem)
{
    const std::string own = folder + "/" + name;
    if (!llvm::sys::fs::exists(own))
    {
        const std::string wanted = "names/" + processorOf(triple) + "/" + name + ".def";
        const auto names = llvm::find_if(windowsFiles(), [&](const auto& file) { return file.first == wanted; });
        const bool isDll = names != windowsFiles().end();
        const std::vector<Source> sources = name == "c" ? std::vector<Source>() : sourcesOf(triple, name);
        if (!isDll && sources.empty())
        {
            return true;
        }
        const bool isMade = makeFolder(own, problem,
            [&](const std::string& unfinished)
            {
                return (!isDll || makeImportLibrary(names->second, unfinished + "/import.lib", triple, problem)) &&
                    (sources.empty() || makeLibrary(sources, unfinished, triple, problem));
            });
        if (!isMade)
        {
            return false;
        }
    }
    for (const char* file : {"/import.lib", "/libc.a"})
    {
        if (llvm::sys::fs::exists(own + file))
        {
            paths.push_back(own + file);
        }
    }
    return true;
}

} // namespace tempra
