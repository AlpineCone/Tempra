#include "driver/Options.h"

#include "backend/Linker.h"
#include "c/Cache.h"
#include "c/Compile.h"
#include "c/SystemLibrary.h"

#include <llvm/ADT/StringSwitch.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/TargetParser/Host.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>

namespace tempra
{

namespace
{

thread_local KeptErrors* keptErrors = nullptr;

} // namespace

KeptErrors::KeptErrors() : outer(keptErrors)
{
    keptErrors = this;
}

KeptErrors::~KeptErrors()
{
    keptErrors = outer;
}

bool fail(const std::string& message)
{
    if (keptErrors != nullptr)
    {
        keptErrors->text += (keptErrors->text.empty() ? "" : "\n") + message;
        return false;
    }
    std::cerr << "tempra: " << message << (message.ends_with('\n') ? "" : "\n");
    return false;
}

bool readFile(const std::string& path, std::string& text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file || llvm::sys::fs::is_directory(path))
    {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(file), {});
    noteInput(path);
    return true;
}

bool hasEnding(const std::string& path, std::initializer_list<std::string_view> endings)
{
    return std::ranges::find(endings, std::string_view(llvm::sys::path::extension(path))) != endings.end();
}

std::string tripleOf(const Options& options)
{
    return options.target.triple.empty() ? llvm::sys::getDefaultTargetTriple() : llvm::Triple::normalize(options.target.triple);
}

COptions cOptions(const Options& options)
{
    return {.triple = tripleOf(options),
        .sysroot = options.sysroot,
        .processor = options.target.processor,
        .includePaths = options.includePaths,
        .defines = options.defines,
        .isSelfContained = options.isSelfContained,
        .warnings = options.warnings.value_or(WarningLevel::Usual),
        .warningsAreErrors = options.warningsAreErrors,
        .keepsComments = options.isForEditor};
}

std::string fullTriple(const std::string& name)
{
    auto [processor, system] = llvm::StringRef(name).split('-');
    if (system == "x64" || system == "arm64")
    {
        std::swap(processor, system); // 'windows-x64' means the same as 'x64-windows'.
    }
    if (name == "web")
    {
        return "wasm32-unknown-emscripten"; // Libraries in C know the web by this name.
    }
    const std::string architecture =
        llvm::StringSwitch<std::string>(processor).Case("x64", "x86_64").Case("arm64", "aarch64").Default(processor.str());
    const std::string rest = llvm::StringSwitch<std::string>(system)
                                 .Case("linux", "-unknown-linux-gnu")
                                 .Case("android", "-unknown-linux-android29")
                                 .Case("macos", "-apple-macosx12.0")
                                 .Case("windows", "-pc-windows-msvc")
                                 .Case("none", "-unknown-none-elf")
                                 .Default("");
    return rest.empty() ? name : architecture + rest;
}

namespace
{

std::optional<OutputKind> kindOf(const std::string& name)
{
    return llvm::StringSwitch<std::optional<OutputKind>>(name)
        .Case("executable", OutputKind::Executable)
        .Case("static-library", OutputKind::StaticLibrary)
        .Case("shared-library", OutputKind::SharedLibrary)
        .Case("object", OutputKind::Object)
        .Case("assembly", OutputKind::Assembly)
        .Case("llvm", OutputKind::Intermediate)
        .Default(std::nullopt);
}

std::optional<Optimization> levelOf(const std::string& argument)
{
    return llvm::StringSwitch<std::optional<Optimization>>(argument)
        .Case("-O0", Optimization::None)
        .Case("-O1", Optimization::Some)
        .Case("-O2", Optimization::More)
        .Case("-O3", Optimization::Most)
        .Case("-Os", Optimization::Small)
        .Case("-Oz", Optimization::Smallest)
        .Default(std::nullopt);
}

} // namespace

std::optional<WarningLevel> warningLevelOf(const std::string& name)
{
    return llvm::StringSwitch<std::optional<WarningLevel>>(name)
        .Case("none", WarningLevel::None)
        .Case("usual", WarningLevel::Usual)
        .Case("all", WarningLevel::All)
        .Default(std::nullopt);
}

void addSystemParts(Options& options)
{
    SystemParts parts;
    for (const std::string& path : options.objects)
    {
        if (hasEnding(path, {".a", ".lib"}))
        {
            readSystemParts(path, parts);
        }
    }
    const auto append = [](std::vector<std::string>& all, const std::vector<std::string>& more)
    { std::ranges::copy_if(more, std::back_inserter(all), [&](const std::string& each) { return !std::ranges::contains(all, each); }); };
    // Those for glibc name it.
    options.isDynamic |= llvm::Triple(tripleOf(options)).isOSLinux() && std::ranges::contains(parts.libraries, "c");
    append(options.libraries, parts.libraries);
    append(options.frameworks, parts.frameworks);
}

void chooseLibrary(Options& options)
{
    // A second call, when more is known, starts from what the user asked for.
    options.givenTriple = options.givenTriple.empty() ? tripleOf(options) : options.givenTriple;
    options.target.triple = options.givenTriple;
    llvm::Triple triple(options.givenTriple);
    if (!hasOwnLibrary(triple) || !options.sysroot.empty())
    {
        return;
    }
    if (triple.isAndroid() || isWeb(triple))
    {
        options.isSelfContained = true;
        return;
    }
    // A program that uses libraries of the system needs its C library too.
    const bool usesGlibc = options.isDynamic || options.target.kind == OutputKind::SharedLibrary;
    // Other linkers know only the library of C++ that belongs to their system.
    const bool usesCpp = options.usesCpp || std::ranges::any_of(options.cSources, isCppSource);
    const bool needsSystem = (usesCpp && options.target.kind == OutputKind::StaticLibrary) || !std::ranges::all_of(options.libraries, isPartOfGlibc) ||
        std::ranges::any_of(options.objects, [](const std::string& path) { return hasEnding(path, {".so"}); });
    options.isSelfContained =
        triple.isMusl() || triple.isWindowsGNUEnvironment() || (triple.isOSLinux() && !needsSystem) || !hasSystemLibrary(triple);
    if (options.isSelfContained && !triple.isMacOSX())
    {
        triple.setEnvironment(triple.isOSLinux() && !usesGlibc ? llvm::Triple::Musl : llvm::Triple::GNU);
        options.target.triple = triple.str();
    }
}

bool parseOptions(const std::vector<std::string>& arguments, bool runs, Options& options)
{
    std::optional<bool> checksOverflow;
    bool wantsDebugInfo = false;
    for (size_t i = 0; i < arguments.size(); ++i)
    {
        const std::string& argument = arguments[i];
        const auto rest = [&](size_t first)
        { return std::vector<std::string>(arguments.begin() + static_cast<ptrdiff_t>(first), arguments.end()); };
        if (argument == "--" && runs)
        {
            options.programArguments = rest(i + 1);
            break;
        }
        if (!argument.starts_with("-") || argument == "-")
        {
            if (isCSource(argument))
            {
                options.cSources.push_back(argument);
            }
            else if (hasEnding(argument, {".o", ".a", ".so", ".dylib", ".obj", ".lib", ".js"}))
            {
                options.objects.push_back(argument);
            }
            else if (options.source.empty() && hasEnding(argument, {".tempra"}))
            {
                options.source = argument;
                if (runs)
                {
                    options.programArguments = rest(i + 1);
                    break;
                }
            }
            else if (!options.source.empty())
            {
                return fail("a program starts with one Tempra file, which imports the others");
            }
            else if (runs)
            {
                options.programArguments = rest(i);
                break;
            }
            else
            {
                options.outputNames.push_back(argument);
            }
            continue;
        }
        if (const auto level = levelOf(argument))
        {
            options.target.optimization = *level;
            continue;
        }
        if (argument == "-g")
        {
            wantsDebugInfo = true;
            continue;
        }
        if (argument == "--strip")
        {
            options.isStripped = true;
            continue;
        }
        if (argument == "--dynamic")
        {
            options.isDynamic = true;
            continue;
        }
        if (argument == "--warnings-as-errors")
        {
            options.warningsAreErrors = true;
            continue;
        }
        if (argument == "--no-console")
        {
            options.hasConsole = false;
            continue;
        }
        if (argument.starts_with("-l") && argument.size() > 2)
        {
            options.libraries.push_back(argument.substr(2));
            continue;
        }
        if ((argument.starts_with("-I") || argument.starts_with("-D")) && argument.size() > 2)
        {
            (argument[1] == 'I' ? options.includePaths : options.defines).push_back(argument.substr(2));
            continue;
        }
        // The other options have a value, as `--name value` or `--name=value`.
        const size_t equals = argument.find('=');
        const std::string name = argument.substr(0, equals);
        constexpr std::string_view known[] = {
            "-o", "--emit", "--target", "--cpu", "--overflow", "--sysroot", "--linker-script", "--runner", "--framework", "--warnings"};
        if (std::ranges::find(known, name) == std::end(known) || (runs && (name == "-o" || name == "--emit")) ||
            (!runs && name == "--runner"))
        {
            return fail("unknown option '" + argument + "'");
        }
        if (equals == std::string::npos && i + 1 == arguments.size())
        {
            return fail("'" + name + "' needs a value");
        }
        const std::string value = equals != std::string::npos ? argument.substr(equals + 1) : arguments[++i];
        if (name == "-o")
        {
            options.output = value;
        }
        else if (name == "--emit")
        {
            const auto kind = kindOf(value);
            if (!kind)
            {
                return fail("'--emit' takes executable, static-library, shared-library, object, assembly or llvm, not '" + value + "'");
            }
            options.target.kind = *kind;
        }
        else if (name == "--target")
        {
            options.targetName = value;
            options.target.triple = fullTriple(value);
        }
        else if (name == "--cpu")
        {
            options.target.processor = value;
        }
        else if (name == "--overflow")
        {
            if (value != "stop" && value != "wrap")
            {
                return fail("'--overflow' takes stop or wrap, not '" + value + "'");
            }
            checksOverflow = value == "stop";
        }
        else if (name == "--warnings")
        {
            options.warnings = warningLevelOf(value);
            if (!options.warnings)
            {
                return fail("'--warnings' takes none, usual or all, not '" + value + "'");
            }
        }
        else if (name == "--sysroot")
        {
            options.sysroot = value;
        }
        else if (name == "--linker-script")
        {
            options.linkerScript = value;
        }
        else if (name == "--runner")
        {
            options.runner = value;
        }
        else
        {
            options.frameworks.push_back(value);
        }
    }
    if (!options.source.empty() && !options.outputNames.empty())
    {
        return fail("'" + options.outputNames[0] + "' is not a Tempra file; those end in '.tempra'");
    }
    if (options.source.empty() && options.outputNames.empty() && !options.cSources.empty())
    {
        options.source = options.cSources[0];
    }
    const bool isOptimized = options.target.optimization != Optimization::None;
    options.target.checksOverflow = checksOverflow.value_or(!isOptimized);
    options.target.hasDebugInfo = wantsDebugInfo || (!isOptimized && !options.isStripped);
    if (options.source.empty())
    {
        if (!options.output.empty() || options.target.kind != OutputKind::Executable)
        {
            return fail("the outputs of a project are described in 'project.tempra', so '-o' and '--emit' need a file");
        }
        return true;
    }
    if (!checkOptions(options))
    {
        return false;
    }
    addSystemParts(options);
    chooseLibrary(options);
    return true;
}

bool checkOptions(const Options& options)
{
    const OutputKind kind = options.target.kind;
    const bool isObject = kind == OutputKind::Object || kind == OutputKind::Assembly || kind == OutputKind::Intermediate;
    if (isCSource(options.source))
    {
        if (isObject && (kind != OutputKind::Object || options.cSources.size() != 1 || !options.objects.empty() || !options.libraries.empty()))
        {
            return fail(kind == OutputKind::Object ? "an object file is made from one C file, without others and without libraries"
                                                   : "C files can become an object, a library or a program");
        }
    }
    else if (isObject && !(options.cSources.empty() && options.objects.empty() && options.libraries.empty()))
    {
        return fail("C files and libraries cannot be part of one object file");
    }
    if (kind == OutputKind::StaticLibrary &&
        std::ranges::any_of(options.objects, [](const std::string& path) { return hasEnding(path, {".so", ".dylib"}); }))
    {
        return fail("a static library cannot contain a shared one; name that where the program is linked");
    }
    if (kind == OutputKind::SharedLibrary && isWeb(llvm::Triple(tripleOf(options))))
    {
        return fail("programs for the web cannot load libraries; use a static one");
    }
    const bool hasScript = std::ranges::any_of(options.objects, [](const std::string& path) { return hasEnding(path, {".js"}); });
    if (hasScript && (kind != OutputKind::Executable || !isWeb(llvm::Triple(tripleOf(options)))))
    {
        return fail("JavaScript files can only be part of a program for the web");
    }
    if (!options.linkerScript.empty() && !llvm::Triple(tripleOf(options)).isOSBinFormatELF())
    {
        return fail("linker scripts are only for Linux and for programs without an operating system");
    }
    return true;
}

} // namespace tempra
