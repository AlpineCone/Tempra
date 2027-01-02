#include "driver/Build.h"

#include "backend/CodeGenerator.h"
#include "backend/Linker.h"
#include "backend/Pieces.h"
#include "c/Cache.h"
#include "c/Compile.h"
#include "c/ObjectFiles.h"
#include "c/Progress.h"
#include "c/SystemLibrary.h"
#include "driver/Debug.h"
#include "driver/Prebuilt.h"
#include "driver/Project.h"
#include "driver/Unchanged.h"
#include "semantic/Check.h"

#include <llvm/ADT/ScopeExit.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Program.h>
#include <llvm/TargetParser/Host.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <ranges>
#include <set>

namespace tempra
{

namespace
{

/// Warnings of the build, which are shown again when there is nothing to build.
std::string Said;

void say(const std::string& messages)
{
    std::cerr << messages;
    Said += messages;
}

/// The name of an output, with what the system adds to it.
std::string fileName(const Options& options, const std::string& name, const llvm::Triple& triple)
{
    const bool isWindows = triple.isOSWindows();
    switch (options.target.kind)
    {
    case OutputKind::Executable: break;
    case OutputKind::Object: return name + (isWindows ? ".obj" : ".o");
    case OutputKind::Assembly: return name + ".s";
    case OutputKind::Intermediate: return name + ".ll";
    case OutputKind::StaticLibrary: return isWindows ? name + ".lib" : "lib" + name + ".a";
    case OutputKind::SharedLibrary: return isWindows ? name + ".dll" : "lib" + name + (triple.isOSDarwin() ? ".dylib" : ".so");
    }
    if (isWeb(triple))
    {
        return name + ".js"; // Next to it are the program itself and a page.
    }
    // An app is a library that the phone loads.
    return triple.isAndroid() ? "lib" + name + ".so" : name + (isWindows ? ".exe" : "");
}

bool makeTemporaryFile(const char* ending, std::string& path)
{
    llvm::SmallString<128> made;
    if (const std::error_code failure = llvm::sys::fs::createTemporaryFile("tempra", ending, made))
    {
        return fail(
            "cannot create a temporary file: " + failure.message(), "check that the folder for temporary files exists and has space left");
    }
    path = std::string(made);
    return true;
}

/// The name of a program that is gone again when it has run.
bool makeTemporaryProgram(Options& options)
{
    const llvm::Triple triple(tripleOf(options));
    return makeTemporaryFile(triple.isOSWindows() ? "exe" : isWeb(triple) ? "mjs" : "", options.output);
}

/// Removes such a program, and for the web the files that go with it.
void removeProgram(const Options& options)
{
    llvm::sys::fs::remove(options.output);
    if (isWeb(llvm::Triple(tripleOf(options))) && !options.output.empty())
    {
        llvm::SmallString<128> start(options.output);
        llvm::sys::path::replace_extension(start, "");
        llvm::sys::fs::remove(start + ".wasm");
        llvm::sys::fs::remove(start + ".html");
        for (const std::string& object : options.objects)
        {
            if (llvm::StringRef(object).ends_with(".js"))
            {
                llvm::sys::fs::remove(start + "." + llvm::sys::path::filename(object));
            }
        }
    }
}

/// Puts the path of this program into the environment of those that it starts.
void showThisCompiler()
{
    static int anchor = 0;
    const std::string self = llvm::sys::fs::getMainExecutable("tempra", &anchor);
#ifdef _WIN32
    _putenv_s("TEMPRA", self.c_str());
#else
    setenv("TEMPRA", self.c_str(), 1);
#endif
}

/// The files in C, each with the settings of its group.
SourceCompiler sourcesOf(const Options& options)
{
    std::vector<COptions> all = {cOptions(options)};
    std::vector<CSource> sources;
    for (const std::string& path : options.cSources)
    {
        sources.push_back({path});
    }
    // The files of the groups are the last ones, in the same order.
    size_t at = sources.size();
    for (const SourceGroup& group : std::views::reverse(options.groups))
    {
        for (size_t i = 0; i < group.files.size(); ++i)
        {
            sources[--at].options = all.size();
        }
        all.push_back(cOptions(options, group));
    }
    return SourceCompiler(std::move(sources), options.quietSources, std::move(all), options.target);
}

/// Whether code has to call functions for its numbers that nothing else brings along.
bool needsNumberLibrary(const Options& options, const llvm::Module& module)
{
    const llvm::Triple& triple = module.getTargetTriple();
    const bool isShort = triple.isArch32Bit();
    if (hasNoSystem(triple) && isShort)
    {
        return true; // Even a division can need one.
    }
    const bool isInStaticLibrary = options.target.kind == OutputKind::StaticLibrary && (!triple.isOSLinux() || isShort);
    if (triple.isWasm() || (options.isSelfContained && !triple.isMacOSX() && !isInStaticLibrary) || (triple.isOSLinux() && !isShort))
    {
        return false;
    }
    const auto isLarge = [&](const llvm::Type* type)
    {
        type = type->getScalarType();
        return type->isFP128Ty() || (isShort && type->isIntegerTy(128));
    };
    for (const llvm::Function& function : module)
    {
        for (const llvm::BasicBlock& block : function)
        {
            for (const llvm::Instruction& each : block)
            {
                if (isLarge(each.getType()) || llvm::any_of(each.operands(), [&](const llvm::Use& use) { return isLarge(use->getType()); }))
                {
                    return true;
                }
            }
        }
    }
    return false;
}

/// Compiles the C files and puts everything together.
bool finish(const Options& options, const std::vector<std::string>& pieces, SourceCompiler& sources, Progress& progress,
    const llvm::Triple& triple, bool usesNumberLibrary)
{
    std::vector<std::string> fromC;
    std::string messages;
    const bool isGood = sources.compile(progress, fromC, messages);
    say(messages);
    if (!isGood)
    {
        return false;
    }
    std::string problem;
    LinkOptions linking;
    linking.objects = pieces;
    const bool hasC = !options.cSources.empty() || !options.objects.empty() || !options.wholeLibraries.empty();
    if (!compileRuntime(cOptions(options), options.target, !pieces.empty(), hasC, linking.objects, problem))
    {
        return fail("the runtime could not be compiled\n" + problem);
    }
    const size_t runtimeCount = linking.objects.size() - pieces.size();
    linking.objects.insert(linking.objects.end(), fromC.begin(), fromC.end());
    linking.objects.insert(linking.objects.end(), options.objects.begin(), options.objects.end());
    std::string numbers;
    if (usesNumberLibrary && !findNumberLibrary(triple, numbers, problem))
    {
        return fail("the functions for large numbers could not be compiled\n" + problem);
    }
    if (options.target.kind == OutputKind::StaticLibrary)
    {
        linking.objects.insert(linking.objects.end(), options.wholeLibraries.begin(), options.wholeLibraries.end());
        if (usesNumberLibrary)
        {
            linking.objects.push_back(numbers);
        }
        const std::string ending = triple.isOSWindows() ? ".obj" : ".o";
        const size_t made = 1 + runtimeCount; // Libraries are compiled in one piece.
        std::vector<std::pair<std::string, std::string>> members;
        for (size_t i = 0; i < linking.objects.size(); ++i)
        {
            const std::string name = i == 0 ? llvm::sys::path::stem(options.source).str() + ending
                : i < made                  ? "tempraRuntime" + (i == 1 ? "" : std::to_string(i)) + ending
                : i < made + fromC.size()   ? llvm::sys::path::filename(options.cSources[i - made]).str() + ending
                                            : llvm::sys::path::filename(linking.objects[i]).str();
            members.emplace_back(name, linking.objects[i]);
        }
        return makeArchive(members, options.output, triple, problem) || fail("cannot write '" + options.output + "': " + problem);
    }
    linking.wholeLibraries = options.wholeLibraries;
    linking.numberLibrary = numbers;
    linking.usesCpp = options.usesCpp || std::ranges::any_of(options.cSources, isCppSource);
    linking.isSelfContained = options.isSelfContained;
    linking.isShared = options.target.kind == OutputKind::SharedLibrary;
    linking.libraries = options.libraries;
    linking.frameworks = options.frameworks;
    linking.hasConsole = options.hasConsole;
    if (!triple.isOSWindows() && !hasNoSystem(triple))
    {
        linking.libraries.emplace_back("m");
    }
    linking.output = options.output;
    linking.sysroot = options.sysroot;
    linking.script = options.linkerScript;
    linking.keepsDebugInfo = !options.isStripped;
    return link(linking, triple, problem) || fail("linking failed\n" + problem);
}

} // namespace

bool readProgram(const Options& options, const FileReader& read, Analysis& analysis)
{
    if (!loadModules(options.source, read, analysis.set, options.package))
    {
        return false;
    }
    analysis.options = options;
    analysis.set.warnings = options.warnings.value_or(WarningLevel::Usual);
    if (std::ranges::any_of(analysis.set.headers, &Module::isCpp))
    {
        analysis.options.usesCpp = true;
        chooseLibrary(analysis.options);
    }
    const llvm::Triple triple(tripleOf(analysis.options));
    if (triple.isArch32Bit())
    {
        analysis.program.types.shortenAddresses();
        // C has this rule there, and a struct of C can be anywhere in a program.
        analysis.program.types.alignmentOfEight = triple.isX86() && !triple.isOSWindows() ? 4 : 8;
    }
    if (triple.isOSWindows() && triple.isX86() && triple.isArch32Bit())
    {
        std::vector<std::string> libraries = analysis.options.libraries;
        libraries.insert(libraries.end(), std::begin(WindowsLibraries), std::end(WindowsLibraries));
        analysis.program.windowsNames = windowsFunctions(libraries);
    }
    analysis.program.target = namesOf(analysis.options.target, triple);
    analysis.headers = std::make_unique<Headers>(cOptions(analysis.options), analysis.program);
    return true;
}

void checkProgram(Analysis& analysis, Index* index)
{
    analysis.headers->read(analysis.set);
    check(analysis.set, *analysis.headers, analysis.program, index);
    if (!analysis.set.hasErrors())
    {
        analyze(analysis.program, analysis.middle);
    }
}

namespace
{

/// The last line after errors, such as "2 errors and 1 warning. Run 'tempra explain immutable' to learn more.".
std::string summaryOf(const ModuleSet& set, size_t errors)
{
    const size_t warnings = set.countWarnings();
    std::string text = std::format("{} error{}", errors, errors == 1 ? "" : "s");
    if (warnings != 0)
    {
        text += std::format(" and {} warning{}", warnings, warnings == 1 ? "" : "s");
    }
    // The first error is the one to look at.
    std::string_view topic;
    const auto look = [&](const Diagnostics& diagnostics)
    {
        uint32_t begin = UINT32_MAX;
        for (const Diagnostic& each : diagnostics.all())
        {
            if (each.severity == Severity::Error && !each.topic.empty() && each.range.begin < begin &&
                (topic.empty() || begin != UINT32_MAX))
            {
                topic = each.topic;
                begin = each.range.begin;
            }
        }
    };
    look(set.core.diagnostics);
    std::ranges::for_each(set.modules, look, &Module::diagnostics);
    return text + (topic.empty() ? ".\n" : std::format(". Run 'tempra explain {}' to learn more.\n", topic));
}

} // namespace

bool analyze(const Options& options, Analysis& analysis)
{
    if (!readProgram(options, readFile, analysis))
    {
        return fail("cannot read '" + options.source + "'", "check the name of the file, and whether you are in the right folder");
    }
    // Broken syntax would only lead to more errors about the same places.
    if (!analysis.set.hasSyntaxErrors())
    {
        checkProgram(analysis);
    }
    // What is said again later may go somewhere else, so it has no colors.
    Said += analysis.set.render();
    std::cerr << analysis.set.render(showsColors());
    if (const size_t errors = analysis.set.countErrors(); errors != 0)
    {
        std::cerr << summaryOf(analysis.set, errors);
    }
    if (const size_t count = analysis.set.countWarnings(); count != 0 && options.warningsAreErrors && !analysis.set.hasErrors())
    {
        return fail(count == 1 ? "the build stopped because of a warning" : std::format("the build stopped because of {} warnings", count),
            "fix them, or leave out '--warnings-as-errors'");
    }
    return !analysis.set.hasErrors();
}

namespace
{

/// The modules whose tests are done already, in a project with several outputs.
using TestedModules = std::set<std::string>;

/// The files of the program and its packages, by the names of their modules. Nobody waits for
/// those of the library, and nobody can change them.
using TempraFiles = std::vector<std::pair<std::string, std::string>>;

TempraFiles filesOf(const ModuleSet& set)
{
    TempraFiles files;
    for (const Module& module : set.modules)
    {
        if (!module.isLibrary && !module.isSample && module.file != nullptr)
        {
            files.emplace_back(module.name, module.file->path());
        }
    }
    return files;
}

/// Makes the output from the code of the Tempra files and all others.
bool writeOutputs(const Options& options, llvm::Module& module, const Homes& homes, const TempraFiles& files, llvm::TargetMachine& target)
{
    std::string problem;
    const llvm::Triple& triple = target.getTargetTriple();
    const OutputKind kind = options.target.kind;
    if (kind == OutputKind::Assembly || kind == OutputKind::Intermediate)
    {
        Progress progress(files.size());
        for (const auto& [name, path] : files)
        {
            progress.start(path);
        }
        optimize(module, target, options.target);
        return writeOutput(module, target, kind, options.output, problem) || fail(problem);
    }
    if (kind == OutputKind::StaticLibrary)
    {
        SystemParts parts{.libraries = options.libraries, .frameworks = options.frameworks};
        if (triple.isOSLinux() && triple.isGNUEnvironment())
        {
            parts.libraries.emplace_back("c"); // So that a program does not use musl with it.
        }
        if ((options.usesCpp || std::ranges::any_of(options.cSources, isCppSource)) && !triple.isOSWindows())
        {
            parts.libraries.emplace_back(triple.isOSLinux() && !triple.isAndroid() ? "stdc++" : "c++");
        }
        nameSystemParts(parts, module);
    }
    const bool usesNumberLibrary = needsNumberLibrary(options, module);
    const std::vector<Piece> pieces = divide(module, homes, options.target);
    std::vector<std::string> objects;
    std::vector<size_t> missing;
    if (!findPieces(pieces, options.target, objects, missing, problem))
    {
        return fail(problem);
    }
    // A file can have several pieces, and is named with the first of them.
    const bool isWhole = !missing.empty() && pieces[missing[0]].isWhole;
    TempraFiles changed;
    std::ranges::copy_if(files, std::back_inserter(changed), [&](const auto& file)
        { return isWhole || std::ranges::contains(missing, file.first, [&](size_t i) { return pieces[i].module; }); });
    SourceCompiler sources = sourcesOf(options);
    Progress progress(changed.size() + sources.missingCount());
    std::mutex lock;
    const auto start = [&](const Piece& piece)
    {
        const std::scoped_lock guard(lock);
        std::erase_if(changed,
            [&](const auto& file)
            {
                const bool isStarted = piece.isWhole || piece.module == file.first;
                if (isStarted)
                {
                    progress.start(file.second);
                }
                return isStarted;
            });
    };
    if (!compilePieces(pieces, options.target, objects, missing, start, problem))
    {
        return fail(problem);
    }
    if (kind == OutputKind::Object)
    {
        const std::error_code failure = llvm::sys::fs::copy_file(objects[0], options.output);
        return !failure || fail("cannot write '" + options.output + "': " + failure.message());
    }
    return finish(options, objects, sources, progress, triple, usesNumberLibrary);
}

/// Builds an output that has no Tempra files.
bool compileOnlyC(const Options& wanted)
{
    Options options = wanted;
    options.usesCpp |= std::ranges::any_of(options.cSources, isCppSource);
    std::string problem;
    const std::unique_ptr<llvm::TargetMachine> target = createTarget(options.target, problem);
    if (target == nullptr)
    {
        return fail(problem);
    }
    if (options.target.kind == OutputKind::Object)
    {
        std::vector<std::string> objects;
        std::string messages;
        SourceCompiler sources = sourcesOf(options);
        Progress progress(sources.missingCount());
        const bool isGood = sources.compile(progress, objects, messages);
        say(messages);
        const std::error_code failure = isGood ? llvm::sys::fs::copy_file(objects[0], options.output) : std::error_code();
        return isGood && (!failure || fail("cannot write '" + options.output + "': " + failure.message()));
    }
    llvm::LLVMContext context;
    llvm::Module module(options.source, context);
    module.setTargetTriple(target->getTargetTriple());
    module.setDataLayout(target->createDataLayout());
    return writeOutputs(options, module, {}, {}, *target);
}

/// Builds one output.
bool compile(const Options& wanted, TestedModules* tested = nullptr)
{
    if (isCSource(wanted.source))
    {
        return wanted.target.runsTests || compileOnlyC(wanted);
    }
    Analysis analysis;
    if (!analyze(wanted, analysis))
    {
        return false;
    }
    const Options& options = analysis.options;
    const llvm::Triple triple(tripleOf(options));
    if (options.target.runsTests)
    {
        std::vector<Function*>& tests = analysis.program.tests;
        std::erase_if(tests, [&](const Function* each) { return tested->contains(each->module->name); });
        for (const Function* each : tests)
        {
            tested->insert(each->module->name);
        }
        if (tests.empty())
        {
            return true;
        }
    }
    else if (options.target.kind == OutputKind::Executable && analysis.program.main == nullptr && !hasNoSystem(triple))
    {
        return fail("'" + options.source + "' has no function 'main', where a program starts",
            "add 'void main() { ... }', or build a library with '--emit static-library'");
    }
    std::string problem;
    const std::unique_ptr<llvm::TargetMachine> target = createTarget(options.target, problem);
    if (target == nullptr)
    {
        return fail(problem);
    }
    llvm::LLVMContext context;
    const MakeBridges makeBridges = [&](const std::string& text, bool usesHeaders, const std::function<bool(const std::string&)>& isWanted,
                                        std::string& message) {
        return analysis.headers->makeBridges(
            context, options.target.optimization != Optimization::None, text, usesHeaders, isWanted, message);
    };
    // The code is the same without names, and then it does not matter what else is in the program.
    context.setDiscardValueNames(options.target.kind != OutputKind::Intermediate);
    Homes homes;
    const std::unique_ptr<llvm::Module> module =
        generate(analysis.program, analysis.middle, context, makeBridges, *target, options.target, homes, problem);
    if (module == nullptr)
    {
        return fail(problem);
    }
    return writeOutputs(options, *module, homes, filesOf(analysis.set), *target);
}

/// The same, but only if something has changed since the last time.
bool compileChanges(const Options& options)
{
    const BuildRecord record(options);
    std::string messages;
    if (record.isCurrent(messages))
    {
        std::cerr << messages;
        return true;
    }
    const InputWatch watch;
    Said.clear();
    if (!compile(options))
    {
        return false;
    }
    std::vector<std::string> files = watch.files();
    files.insert(files.end(), options.objects.begin(), options.objects.end());
    files.insert(files.end(), options.wholeLibraries.begin(), options.wholeLibraries.end());
    if (!options.linkerScript.empty())
    {
        files.push_back(options.linkerScript);
    }
    record.write(files, Said);
    return true;
}

/// Finds out how to start a program that was built. `command` gets what stands before its
/// arguments.
bool findRunner(const Options& options, std::string& program, std::vector<llvm::StringRef>& command)
{
    program = options.output;
    if (!options.runner.empty())
    {
        const llvm::ErrorOr<std::string> found = llvm::sys::findProgramByName(options.runner);
        if (!found)
        {
            return fail("the emulator '" + options.runner + "' was not found", "install it, or give its whole path to '--runner'");
        }
        program = *found;
        command.push_back(options.runner);
    }
    command.push_back(options.output);
    return true;
}

bool canRun(const Options& options)
{
    const llvm::Triple triple(tripleOf(options));
    const llvm::Triple own(llvm::sys::getDefaultTargetTriple());
    // Linux and Windows for x64 run older programs too.
    const bool isSameKind = triple.getArch() == own.getArch() || (own.isX86_64() && triple.isX86());
    return !options.runner.empty() ||
        (isSameKind && triple.getOS() == own.getOS() && triple.isAndroid() == own.isAndroid()) ||
        fail("a program for '" + options.targetName + "' cannot run on this computer",
            "name an emulator with '--runner', or use 'tempra build' and start it on such a system");
}

struct TestCount
{
    size_t good = 0;
    size_t bad = 0;
    std::optional<size_t> running; ///< The test that did not end.
};

/// "3" is a test that was started, and "3 1" one that ended well.
TestCount countTests(llvm::StringRef lines)
{
    TestCount count;
    while (!lines.empty())
    {
        const auto [line, others] = lines.split('\n');
        const auto [number, state] = line.trim('\r').split(' ');
        if (state.empty())
        {
            count.bad += count.running ? 1 : 0;
            size_t value = 0;
            count.running = number.getAsInteger(10, value) ? 0 : value;
        }
        else
        {
            count.running.reset();
            ++(state == "1" ? count.good : count.bad);
        }
        lines = others;
    }
    return count;
}

/// Runs the tests of one program. Returns nothing if they could not be run.
std::optional<TestCount> runTests(Options& options, TestedModules& tested)
{
    options.target.runsTests = true;
    options.target.kind = OutputKind::Executable;
    chooseLibrary(options); // That of a library may be another one.
    if (!usePrebuilts(options))
    {
        return std::nullopt;
    }
    options.hasConsole = true;
    std::string progress;
    const llvm::scope_exit cleanup(
        [&]
        {
            removeProgram(options);
            llvm::sys::fs::remove(progress);
        });
    const size_t testedBefore = tested.size();
    if (!makeTemporaryProgram(options) || !makeTemporaryFile("txt", progress) || !compile(options, &tested))
    {
        return std::nullopt;
    }
    if (tested.size() == testedBefore)
    {
        return TestCount();
    }
    std::string program;
    std::vector<llvm::StringRef> before;
    if (!findRunner(options, program, before))
    {
        return std::nullopt;
    }
    // A test that stops the program is known from the file with the progress. The program is
    // started again then for the tests behind that one.
    size_t first = 0;
    while (true)
    {
        std::string problem;
        const std::string start = std::to_string(first);
        std::vector<llvm::StringRef> command = before;
        command.insert(command.end(), {start, progress});
        command.insert(command.end(), options.programArguments.begin(), options.programArguments.end());
        const int result = llvm::sys::ExecuteAndWait(program, command, std::nullopt, {}, 0, 0, &problem);
        std::string lines;
        if (!readFile(progress, lines))
        {
            fail("the tests could not be run" + (problem.empty() ? "" : ": " + problem));
            return std::nullopt;
        }
        const TestCount count = countTests(lines);
        if (!count.running)
        {
            if (result != 0)
            {
                fail("the program with the tests stopped" + (problem.empty() ? "" : ": " + problem));
                return std::nullopt;
            }
            return count;
        }
        std::cerr << "The test stopped the program.\n\n";
        first = *count.running + 1;
    }
}

/// Builds one output below the folder `build` of the project.
bool buildOutput(Options& made, const ProjectGraph& graph, const ProjectOutput& output)
{
    constexpr const char* levels[] = {"O0", "O1", "O2", "O3", "Os", "Oz"};
    std::filesystem::path folder = graph.project.folder / "build";
    if (!made.targetName.empty())
    {
        folder /= made.targetName;
    }
    folder /= levels[static_cast<size_t>(made.target.optimization)];
    std::error_code failure;
    std::filesystem::create_directories(folder, failure);
    if (failure)
    {
        return fail("cannot create the folder '" + folder.generic_string() + "': " + failure.message());
    }
    made.output = (folder / fileName(made, output.name, llvm::Triple(tripleOf(made)))).generic_string();
    return usePrebuilts(made) && checkOptions(made) && compileChanges(made);
}

bool buildProject(const Options& options)
{
    std::vector<std::string> targets = {options.targetName};
    if (options.targetName.empty())
    {
        ProjectGraph graph;
        if (!openProject(".", options.target, graph))
        {
            return false;
        }
        if (!graph.project.targets.empty())
        {
            targets = graph.project.targets;
        }
    }
    bool isGood = true;
    std::set<std::string> found;
    for (const std::string& target : targets)
    {
        Options aimed = options;
        aimed.targetName = target;
        aimed.target.triple = target.empty() ? "" : fullTriple(target);
        ProjectGraph graph;
        if (!openProject(".", aimed.target, graph))
        {
            return false;
        }
        for (const ProjectOutput& output : graph.project.outputs)
        {
            if (!options.outputNames.empty() && !std::ranges::contains(options.outputNames, output.name))
            {
                continue;
            }
            found.insert(output.name);
            Options made = optionsFor(aimed, graph, output);
            if (!buildOutput(made, graph, output))
            {
                isGood = false;
                continue;
            }
            std::error_code failure;
            const std::filesystem::path shown = std::filesystem::proximate(made.output, failure);
            std::cout << "built " << (failure ? made.output : shown.generic_string()) << "\n";
        }
    }
    for (const std::string& name : options.outputNames)
    {
        if (!found.contains(name))
        {
            isGood = fail("the project has no output '" + name + "'", "'tempra outputs' lists them");
        }
    }
    return isGood;
}

/// Builds the program of a project that the arguments name, or the only one. Afterwards,
/// `options` has what was built.
bool buildProgram(Options& options)
{
    ProjectGraph graph;
    if (!openProject(".", options.target, graph))
    {
        return false;
    }
    std::vector<const ProjectOutput*> programs;
    for (const ProjectOutput& output : graph.project.outputs)
    {
        if (output.kind == OutputKind::Executable)
        {
            programs.push_back(&output);
        }
    }
    std::vector<std::string>& arguments = options.programArguments;
    const auto named = arguments.empty() ? programs.end() : std::ranges::find(programs, arguments[0], &ProjectOutput::name);
    if (named != programs.end())
    {
        programs = {*named};
        arguments.erase(arguments.begin());
    }
    if (programs.size() != 1)
    {
        std::string names;
        for (const ProjectOutput* each : programs)
        {
            names += (names.empty() ? "" : ", ") + each->name;
        }
        return programs.empty() ? fail("the project builds only libraries, so there is no program to run",
                                      "add an 'Output' with 'source' to 'project.tempra', or use 'tempra test'")
                                : fail("the project builds several programs", "write the name of one after the command: " + names);
    }
    options = optionsFor(options, graph, *programs[0]);
    return buildOutput(options, graph, *programs[0]);
}

bool checkSource(const Options& options)
{
    if (!isCSource(options.source))
    {
        Analysis analysis;
        return analyze(options, analysis);
    }
    std::vector<std::string> objects;
    std::string messages;
    SourceCompiler sources = sourcesOf(options);
    Progress progress(sources.missingCount());
    const bool isGood = sources.compile(progress, objects, messages);
    std::cerr << messages;
    return isGood;
}

} // namespace

bool check(const Options& options)
{
    if (!options.source.empty())
    {
        return checkSource(options);
    }
    ProjectGraph graph;
    if (!openProject(".", options.target, graph))
    {
        return false;
    }
    bool isGood = true;
    for (const ProjectOutput& output : graph.project.outputs)
    {
        isGood &= checkSource(optionsFor(options, graph, output));
    }
    return isGood;
}

bool build(Options& options)
{
    if (options.source.empty())
    {
        return buildProject(options);
    }
    if (options.output.empty())
    {
        options.output = fileName(options, llvm::sys::path::stem(options.source).str(), llvm::Triple(tripleOf(options)));
    }
    return compileChanges(options);
}

bool buildSources(const Options& options)
{
    std::string problem;
    if (createTarget(options.target, problem) == nullptr)
    {
        return fail(problem);
    }
    std::vector<std::string> objects;
    std::string messages;
    SourceCompiler sources = sourcesOf(options);
    Progress progress(sources.missingCount());
    const bool isGood = sources.compile(progress, objects, messages);
    std::cerr << messages;
    if (!isGood)
    {
        return false;
    }
    std::vector<std::pair<std::string, std::string>> members;
    for (size_t i = 0; i < objects.size(); ++i)
    {
        members.emplace_back(llvm::sys::path::filename(options.cSources[i]).str() + ".o", objects[i]);
    }
    for (const std::string& path : options.objects)
    {
        members.emplace_back(llvm::sys::path::filename(path).str(), path);
    }
    return makeArchive(members, options.output, llvm::Triple(tripleOf(options)), problem) ||
        fail("cannot write '" + options.output + "': " + problem);
}

bool listOutputs()
{
    ProjectGraph graph;
    if (!openProject(".", TargetOptions(), graph))
    {
        return false;
    }
    for (const ProjectOutput& output : graph.project.outputs)
    {
        const char* const kind = output.kind == OutputKind::Executable ? "program" : "library";
        std::cout << output.name << "\t" << kind << "\t"
                  << std::filesystem::path(output.source).lexically_relative(graph.project.folder).generic_string() << "\n";
    }
    return true;
}

int test(Options& options)
{
    if (options.programArguments.size() > 1)
    {
        fail("only one text can choose the tests to run", "put it in quotes if it has spaces, as in 'tempra test \"adds numbers\"'");
        return 2;
    }
    ProjectGraph graph;
    std::vector<Options> programs = {options};
    if (options.source.empty())
    {
        if (!openProject(".", options.target, graph))
        {
            return 1;
        }
        programs.clear();
        for (const ProjectOutput& output : graph.project.outputs)
        {
            programs.push_back(optionsFor(options, graph, output));
        }
    }
    if (!canRun(options))
    {
        return 1;
    }
    TestCount all;
    TestedModules tested;
    for (Options& program : programs)
    {
        const std::optional<TestCount> count = runTests(program, tested);
        if (!count)
        {
            return 1;
        }
        all.good += count->good;
        all.bad += count->bad;
    }
    if (tested.empty())
    {
        fail(options.source.empty() ? "the project has no tests" : "'" + options.source + "' and the files that it imports have no tests",
            "write one in any file, as in 'test \"adds numbers\" { expect(add(1, 2) == 3); }'");
        return 1;
    }
    const size_t sum = all.good + all.bad;
    if (sum == 0)
    {
        fail("no test has '" + options.programArguments[0] + "' in its name", "check the word, or leave it out to run all tests");
        return 1;
    }
    std::cout << sum << (sum == 1 ? " test, " : " tests, ") << all.bad << " failed\n";
    return all.bad == 0 ? 0 : 1;
}

int buildAndRun(Options& options, bool isDebugged)
{
    if (!canRun(options))
    {
        return 1;
    }
    const bool isTemporary = !options.source.empty();
    const llvm::scope_exit cleanup(
        [&]
        {
            if (isTemporary)
            {
                removeProgram(options);
            }
        });
    const bool isBuilt = isTemporary ? makeTemporaryProgram(options) && compile(options) : buildProgram(options);
    std::string program;
    std::vector<llvm::StringRef> command;
    if (!isBuilt || !findRunner(options, program, command))
    {
        return 1;
    }
    // Programs that work with the compiler, such as the editor, use the one that runs them.
    showThisCompiler();
    if (isDebugged)
    {
        return debugProgram(program, options.programArguments);
    }
    command.insert(command.end(), options.programArguments.begin(), options.programArguments.end());
    std::string problem;
    const int result = llvm::sys::ExecuteAndWait(program, command, std::nullopt, {}, 0, 0, &problem);
    if (result < 0)
    {
        // The shell reports a program that was stopped by a signal in this way.
        fail(problem.empty() ? "the program could not be run" : "the program was stopped: " + problem);
        return 134;
    }
    return result;
}

} // namespace tempra
