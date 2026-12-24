#include "driver/Build.h"

#include "backend/CodeGenerator.h"
#include "backend/Linker.h"
#include "c/Compile.h"
#include "c/ObjectFiles.h"
#include "semantic/Check.h"

#include <llvm/ADT/ScopeExit.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Program.h>
#include <llvm/TargetParser/Host.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>

namespace tempra
{

namespace
{

bool readFile(const std::string& path, std::string& text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file || llvm::sys::fs::is_directory(path))
    {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

/// The name of the output if the command does not give one.
std::string defaultOutput(const Options& options, const llvm::Triple& triple)
{
    const std::string name = llvm::sys::path::stem(options.source).str();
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
    // An app is a library that the phone loads.
    return triple.isAndroid() ? "lib" + name + ".so" : name + (isWindows ? ".exe" : "");
}

bool makeTemporaryFile(const char* ending, std::string& path)
{
    llvm::SmallString<128> made;
    if (const std::error_code failure = llvm::sys::fs::createTemporaryFile("tempra", ending, made))
    {
        return fail("cannot make a temporary file: " + failure.message());
    }
    path = std::string(made);
    return true;
}

/// Compiles the C files and puts everything together.
bool finish(const Options& options, const std::string& object, const llvm::Triple& triple)
{
    std::vector<std::string> fromC;
    std::string messages;
    const bool isGood = compileSources(options.cSources, {}, cOptions(options), options.target, fromC, messages);
    std::cerr << messages;
    if (!isGood)
    {
        return false;
    }
    std::string problem;
    std::string runtime;
    const llvm::scope_exit cleanup([&] { llvm::sys::fs::remove(runtime); });
    LinkOptions linking;
    linking.objects.push_back(object);
    const bool needsRuntime = triple.isWindowsMSVCEnvironment() || hasNoSystem(triple) ||
        (triple.isMacOSX() && !(options.cSources.empty() && options.objects.empty()));
    if (needsRuntime)
    {
        if (!makeTemporaryFile("o", runtime))
        {
            return false;
        }
        if (!compileRuntime(cOptions(options), runtime, problem))
        {
            return fail("the runtime could not be compiled\n" + problem);
        }
        linking.objects.push_back(runtime);
    }
    linking.objects.insert(linking.objects.end(), fromC.begin(), fromC.end());
    linking.objects.insert(linking.objects.end(), options.objects.begin(), options.objects.end());
    if (options.target.kind == OutputKind::StaticLibrary)
    {
        const std::string ending = triple.isOSWindows() ? ".obj" : ".o";
        const size_t made = needsRuntime ? 2 : 1;
        std::vector<std::pair<std::string, std::string>> members;
        for (size_t i = 0; i < linking.objects.size(); ++i)
        {
            const std::string name = i == 0 ? llvm::sys::path::stem(options.source).str() + ending
                : i < made                  ? "tempraRuntime" + ending
                : i < made + fromC.size()   ? llvm::sys::path::filename(options.cSources[i - made]).str() + ending
                                            : llvm::sys::path::filename(linking.objects[i]).str();
            members.emplace_back(name, linking.objects[i]);
        }
        return makeArchive(members, options.output, triple, problem) || fail("cannot write '" + options.output + "': " + problem);
    }
    linking.usesCpp = std::ranges::any_of(options.cSources, isCppSource);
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

bool analyze(const Options& options, Analysis& analysis)
{
    if (!loadModules(options.source, readFile, analysis.set))
    {
        return fail("cannot read '" + options.source + "'");
    }
    const llvm::Triple triple(tripleOf(options));
    analysis.program.hasFloat128 = triple.isOSLinux();
    analysis.program.target = namesOf(options.target, triple);
    analysis.headers = std::make_unique<Headers>(cOptions(options), analysis.program);
    // Broken syntax would only lead to more errors about the same places.
    if (!analysis.set.hasSyntaxErrors())
    {
        analysis.headers->read(analysis.set);
        check(analysis.set, *analysis.headers, analysis.program);
    }
    if (!analysis.set.hasErrors())
    {
        analyze(analysis.program, analysis.middle);
    }
    std::cerr << analysis.set.render();
    return !analysis.set.hasErrors();
}

bool build(Options& options)
{
    const llvm::Triple triple(tripleOf(options));
    if (options.output.empty())
    {
        options.output = defaultOutput(options, triple);
    }
    Analysis analysis;
    if (!analyze(options, analysis))
    {
        return false;
    }
    if (options.target.runsTests)
    {
        if (analysis.program.tests.empty())
        {
            return fail("'" + options.source + "' and the files that it imports have no tests");
        }
    }
    else if (options.target.kind == OutputKind::Executable && analysis.program.main == nullptr && !hasNoSystem(triple))
    {
        return fail("'" + options.source + "' has no function 'main'");
    }
    std::string problem;
    const std::unique_ptr<llvm::TargetMachine> target = createTarget(options.target, problem);
    if (target == nullptr)
    {
        return fail(problem);
    }
    llvm::LLVMContext context;
    const MakeBridges makeBridges = [&](const std::string& text, bool usesHeaders, std::string& message)
    { return analysis.headers->makeBridges(context, options.target.optimization != Optimization::None, text, usesHeaders, message); };
    const std::unique_ptr<llvm::Module> module =
        generate(analysis.program, analysis.middle, context, makeBridges, *target, options.target, problem);
    if (module == nullptr)
    {
        return fail(problem);
    }
    optimize(*module, *target, options.target);
    const OutputKind kind = options.target.kind;
    if (kind == OutputKind::Object || kind == OutputKind::Assembly || kind == OutputKind::Intermediate)
    {
        return writeOutput(*module, *target, kind, options.output, problem) || fail(problem);
    }
    std::string object;
    if (!makeTemporaryFile("o", object))
    {
        return false;
    }
    const llvm::scope_exit cleanup([&] { llvm::sys::fs::remove(object); });
    if (!writeOutput(*module, *target, OutputKind::Object, object, problem))
    {
        return fail(problem);
    }
    return finish(options, object, target->getTargetTriple());
}

namespace
{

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
            return fail("'" + options.runner + "' was not found");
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
    return !options.runner.empty() ||
        (triple.getArch() == own.getArch() && triple.getOS() == own.getOS() && triple.isAndroid() == own.isAndroid()) ||
        fail("the program is for another system, so name an emulator with '--runner'");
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

} // namespace

int test(Options& options)
{
    options.target.runsTests = true;
    if (options.programArguments.size() > 1)
    {
        fail("give only one part of the names of the tests to run");
        return 2;
    }
    std::string progress;
    const llvm::scope_exit cleanup(
        [&]
        {
            llvm::sys::fs::remove(options.output);
            llvm::sys::fs::remove(progress);
        });
    if (!canRun(options) || !makeTemporaryFile(llvm::Triple(tripleOf(options)).isOSWindows() ? "exe" : "", options.output) ||
        !makeTemporaryFile("txt", progress) || !build(options))
    {
        return 1;
    }
    std::string program;
    std::vector<llvm::StringRef> before;
    if (!findRunner(options, program, before))
    {
        return 1;
    }
    // A test that stops the program is known from the file with the progress. The program is
    // started again then for the tests behind that one.
    TestCount count;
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
            return 1;
        }
        count = countTests(lines);
        if (!count.running)
        {
            if (result != 0)
            {
                fail("the program with the tests stopped" + (problem.empty() ? "" : ": " + problem));
                return 1;
            }
            break;
        }
        std::cerr << "the test stopped the program\n\n";
        first = *count.running + 1;
    }
    const size_t sum = count.good + count.bad;
    if (sum == 0)
    {
        fail("no test has '" + options.programArguments[0] + "' in its name");
        return 1;
    }
    std::cout << sum << (sum == 1 ? " test, " : " tests, ") << count.bad << " failed\n";
    return count.bad == 0 ? 0 : 1;
}

int buildAndRun(Options& options)
{
    if (!canRun(options) || !makeTemporaryFile(llvm::Triple(tripleOf(options)).isOSWindows() ? "exe" : "", options.output))
    {
        return 1;
    }
    const llvm::scope_exit cleanup([&] { llvm::sys::fs::remove(options.output); });
    std::string program;
    std::vector<llvm::StringRef> command;
    if (!build(options) || !findRunner(options, program, command))
    {
        return 1;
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
