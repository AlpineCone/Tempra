#include "c/Compile.h"

#include "Library.h"
#include "c/Cache.h"

#include <clang/CodeGen/CodeGenAction.h>
#include <clang/Driver/Compilation.h>
#include <clang/Driver/Driver.h>
#include <clang/Driver/Job.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendActions.h>
#include <clang/Frontend/TextDiagnosticPrinter.h>
#include <clang/Frontend/Utils.h>
#include <clang/Lex/PPCallbacks.h>
#include <clang/Lex/Preprocessor.h>
#include <llvm/ADT/ScopeExit.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>

#include <cstring>

namespace tempra
{

bool isCppSource(const std::string& path)
{
    const llvm::StringRef ending = llvm::sys::path::extension(path);
    return ending == ".cpp" || ending == ".cc" || ending == ".cxx" || ending == ".mm";
}

bool isObjectiveC(const std::string& path)
{
    const llvm::StringRef ending = llvm::sys::path::extension(path);
    return ending == ".m" || ending == ".mm";
}

bool isAssembly(const std::string& path)
{
    const llvm::StringRef ending = llvm::sys::path::extension(path);
    return ending == ".s" || ending == ".S";
}

bool isCSource(const std::string& path)
{
    return llvm::sys::path::extension(path) == ".c" || isCppSource(path) || isObjectiveC(path) || isAssembly(path);
}

bool assemble(const std::string& text, const std::string& name, const std::string& triple, const std::string& output, std::string& messages)
{
    TargetOptions options;
    options.triple = triple;
    const std::unique_ptr<llvm::TargetMachine> target = createTarget(options, messages);
    if (target == nullptr)
    {
        return false;
    }
    llvm::LLVMContext context;
    llvm::Module module(name, context);
    module.setTargetTriple(target->getTargetTriple());
    module.setDataLayout(target->createDataLayout());
    module.setModuleInlineAsm(text);
    return writeOutput(module, *target, OutputKind::Object, output, messages);
}

namespace
{

/// Finds out which files Clang reads, those of the system included, and whether they ask for the time.
class ReadFiles : public clang::DependencyCollector
{
public:
    bool usesTime = false;

    bool needSystemDependencies() override { return true; }

    void attachToPreprocessor(clang::Preprocessor& preprocessor) override
    {
        struct Macros : clang::PPCallbacks
        {
            bool& usesTime;

            explicit Macros(bool& usesTime) : usesTime(usesTime) {}

            void MacroExpands(const clang::Token& name, const clang::MacroDefinition&, clang::SourceRange, const clang::MacroArgs*) override
            {
                const llvm::StringRef text = name.getIdentifierInfo()->getName();
                usesTime |= text == "__DATE__" || text == "__TIME__" || text == "__TIMESTAMP__";
            }
        };

        DependencyCollector::attachToPreprocessor(preprocessor);
        preprocessor.addPPCallbacks(std::make_unique<Macros>(usesTime));
    }
};

/// What Clang is told about a file, without what it should make of it. `options` fit to its language.
std::vector<std::string> argumentsFor(const std::string& source, const COptions& options, const std::vector<std::string>& flags)
{
    std::vector<std::string> arguments = clangCommand(options);
    arguments.insert(arguments.end(), flags.begin(), flags.end());
    if (options.isCpp && !options.isLibraryItself)
    {
        arguments.push_back(
            "-std=" + (options.standards.cpp.empty() ? "c++23" : options.standards.cpp)); // The default is older for Windows.
    }
    else if (!options.isLibraryItself && !options.standards.c.empty() && !isAssembly(source))
    {
        arguments.push_back("-std=" + options.standards.c);
    }
    arguments.insert(arguments.end(), options.flags.begin(), options.flags.end());
    if (isObjectiveC(source) && llvm::Triple(options.triple).isOSDarwin())
    {
        arguments.push_back("-fobjc-arc"); // Xcode does the same for new projects.
    }
    return arguments;
}

/// Compiles `source`, which may be one of `extraFiles` in the virtual folder.
/// `readFiles` gets the paths of all files that were read for that, and `usesTime` whether the result depends on the time.
bool compileFile(const std::string& source, const COptions& given, const std::vector<std::string>& flags, const std::string& output,
    std::string& messages, const std::vector<std::pair<std::string, std::string>>& extraFiles = {},
    std::vector<std::string>* readFiles = nullptr, bool* usesTime = nullptr)
{
    COptions options = given;
    options.isCpp = isCppSource(source);
    std::vector<std::string> arguments = argumentsFor(source, options, flags);
    if (isAssembly(source))
    {
        arguments.insert(arguments.end(), {"-E", "-P", "-x", "assembler-with-cpp", source});
    }
    else
    {
        arguments.insert(arguments.end(), {"-ffunction-sections", "-fdata-sections", "-c", source, "-o", output});
    }
    std::vector<const char*> pointers;
    for (const std::string& argument : arguments)
    {
        pointers.push_back(argument.c_str());
    }

    llvm::raw_string_ostream stream(messages);
    clang::DiagnosticOptions diagnosticOptions;
    clang::TextDiagnosticPrinter printer(stream, diagnosticOptions);
    const auto diagnostics = llvm::makeIntrusiveRefCnt<clang::DiagnosticsEngine>(
        llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>(), diagnosticOptions, &printer, false);
    // Some files of the library of C++ are in C.
    const auto files = createFileSystem(given.isLibraryItself ? given : options, extraFiles);
    if (source.ends_with(".s"))
    { // Only `.S` has directives for the preprocessor.
        const auto text = files->getBufferForFile(source);
        if (!text)
        {
            stream << "cannot read '" << source << "'\n";
            return false;
        }
        if (readFiles != nullptr)
        {
            readFiles->push_back(source);
        }
        return assemble((*text)->getBuffer().str(), source, options.triple, output, messages);
    }
    clang::driver::Driver driver(arguments[0], options.triple, *diagnostics, "tempra", files);
    const std::unique_ptr<clang::driver::Compilation> compilation(driver.BuildCompilation(pointers));
    if (compilation == nullptr || compilation->containsError() || diagnostics->hasErrorOccurred())
    {
        return false;
    }
    for (const clang::driver::Command& job : compilation->getJobs())
    {
        // The first argument, -cc1, says which part of Clang runs.
        const llvm::ArrayRef<const char*> all = job.getArguments();
        if (all.empty() || llvm::StringRef(all[0]) != "-cc1")
        {
            stream << "cannot run '" << job.getExecutable() << "' for this file\n";
            return false;
        }
        auto invocation = std::make_shared<clang::CompilerInvocation>();
        if (!clang::CompilerInvocation::CreateFromArgs(*invocation, all.drop_front(), *diagnostics))
        {
            return false;
        }
        // Clang leaves its memory to the end of its process. This one goes on, maybe with a thousand more files.
        invocation->getFrontendOpts().DisableFree = false;
        invocation->getCodeGenOpts().DisableFree = false;
        clang::CompilerInstance compiler(std::move(invocation));
        compiler.setVirtualFileSystem(files);
        compiler.createDiagnostics(&printer, false);
        const auto seen = std::make_shared<ReadFiles>();
        if (readFiles != nullptr)
        {
            compiler.addDependencyCollector(seen);
        }
        const llvm::scope_exit report(
            [&]
            {
                if (readFiles != nullptr)
                {
                    readFiles->insert(readFiles->end(), seen->getDependencies().begin(), seen->getDependencies().end());
                }
                if (usesTime != nullptr)
                {
                    *usesTime |= seen->usesTime;
                }
            });
        if (isAssembly(source))
        {
            compiler.getFrontendOpts().OutputFile = output;
            clang::PrintPreprocessedAction print;
            if (!compiler.ExecuteAction(print))
            {
                return false;
            }
            continue;
        }
        clang::EmitObjAction emit;
        if (!compiler.ExecuteAction(emit))
        {
            return false;
        }
    }
    if (!isAssembly(source))
    {
        return true;
    }
    // The text is where the object file goes now.
    const auto text = llvm::MemoryBuffer::getFile(output);
    if (!text)
    {
        stream << "cannot read '" << output << "'\n";
        return false;
    }
    return assemble((*text)->getBuffer().str(), source, options.triple, output, messages);
}

} // namespace

bool compileInternal(const std::string& source, const COptions& options, const std::vector<std::string>& flags, const std::string& output,
    std::string& messages)
{
    return compileFile(std::string(VirtualFolder) + "/" + source, options, flags, output, messages);
}

namespace
{

/// The flags for Clang that depend on what is built.
std::vector<std::string> flagsFor(const TargetOptions& target)
{
    std::vector<std::string> flags;
    constexpr const char* levels[] = {"-O0", "-O1", "-O2", "-O3", "-Os", "-Oz"};
    flags.emplace_back(levels[static_cast<size_t>(target.optimization)]);
    if (target.optimization != Optimization::None)
    {
        flags.emplace_back("-DNDEBUG");
    }
    if (target.hasDebugInfo)
    {
        flags.push_back("-g");
    }
    if (target.kind == OutputKind::SharedLibrary)
    {
        flags.push_back("-fvisibility=hidden");
    }
    return flags;
}

std::vector<std::string> flagsForWarnings(const COptions& options, bool isQuiet)
{
    if (isQuiet || options.warnings == WarningLevel::None)
    {
        return {"-w"};
    }
    std::vector<std::string> flags;
    if (options.warnings == WarningLevel::All)
    {
        flags.insert(flags.end(), {"-Wall", "-Wextra"});
    }
    if (options.warningsAreErrors)
    {
        flags.push_back("-Werror");
    }
    return flags;
}

} // namespace

std::vector<std::string> commandForOthers(const std::string& source, const COptions& given, const TargetOptions& target)
{
    COptions options = given;
    options.isCpp = isCppSource(source);
    const std::string folder = writeOwnFiles(options);
    if (folder.empty())
    {
        return {};
    }
    std::vector<std::string> flags = flagsFor(target);
    const std::vector<std::string> warnings = flagsForWarnings(options, false);
    flags.insert(flags.end(), warnings.begin(), warnings.end());
    std::vector<std::string> command = argumentsFor(source, options, flags);
    // Another version of Clang has other headers of its own, and finds them by itself.
    std::erase_if(command, [](const std::string& argument) { return argument.starts_with("-resource-dir="); });
    for (std::string& argument : command)
    {
        if (argument.starts_with(VirtualFolder))
        {
            argument.replace(0, std::strlen(VirtualFolder), folder);
        }
    }
    command.insert(command.end(), {"-c", source});
    return command;
}

std::vector<std::string> commandForC(const COptions& options, const TargetOptions& target)
{
    std::vector<std::string> command = clangCommand(options);
    const std::vector<std::string> flags = flagsFor(target);
    command.insert(command.end(), flags.begin(), flags.end());
    command.insert(command.end(), options.flags.begin(), options.flags.end());
    return command;
}

bool compileC(const std::string& source, bool isQuiet, const COptions& options, const TargetOptions& target, const std::string& output,
    std::string& messages, std::vector<std::string>& readFiles, bool& usesTime)
{
    std::vector<std::string> flags = flagsFor(target);
    const std::vector<std::string> warnings = flagsForWarnings(options, isQuiet);
    flags.insert(flags.end(), warnings.begin(), warnings.end());
    return compileFile(source, options, flags, output, messages, {}, &readFiles, &usesTime);
}

bool compileRuntime(const COptions& options, const TargetOptions& target, bool hasTempra, bool hasC, std::vector<std::string>& objects,
    std::string& messages)
{
    struct Part
    {
        std::string text;
        std::vector<std::string> flags;
    };

    const llvm::Triple triple(options.triple);
    std::vector<Part> parts;
    if (hasNoSystem(triple))
    {
        parts.push_back({std::string(WindowsRuntime) + BareRuntime, {"-O2", "-fno-builtin"}});
    }
    else if (triple.isWindowsMSVCEnvironment())
    {
        parts.push_back({WindowsRuntime, {"-O2"}});
    }
    else if (triple.isMacOSX() && hasC)
    {
        parts.push_back({MacosRuntime, {"-O2"}});
    }
    if (hasTempra && hasOwnAllocator(target, triple))
    {
        // Without the headers of the system, the result depends on nothing else.
        parts.push_back({Allocator, {"-O2", "-ffreestanding", "-fvisibility=hidden"}});
        if (!triple.isOSWindows())
        {
            parts.back().flags.emplace_back("-fPIC");
        }
    }
    COptions plain{.triple = options.triple,
        .sysroot = options.sysroot,
        .includePaths = {},
        .defines = {},
        .isSelfContained = options.isSelfContained};
    const std::string folder = findCacheFolder("runtime");
    if (folder.empty())
    {
        messages = "there is no folder for object files";
        return false;
    }
    bool hasCompiled = false;
    for (const Part& part : parts)
    {
        // With the library of the system, ARM64 gets other atomics.
        std::string all = compilerId() + "\n" + options.triple + (options.isSelfContained ? "\nalone\n" : "\n") + part.text;
        for (const std::string& flag : part.flags)
        {
            all += "\n" + flag;
        }
        const std::string& path = objects.emplace_back(folder + "/" + hashOf(all) + ".o");
        if (llvm::sys::fs::exists(path))
        {
            markAsUsed(path);
            continue;
        }
        // Another compiler may do the same at this time.
        llvm::SmallString<128> unfinished;
        if (llvm::sys::fs::createUniqueFile(folder + "/unfinished-%%%%%%%%", unfinished))
        {
            messages = "cannot write to '" + folder + "'";
            return false;
        }
        const llvm::scope_exit cleanup([&] { llvm::sys::fs::remove(unfinished); });
        if (!compileFile(std::string(VirtualFolder) + "/runtime.c", plain, part.flags, std::string(unfinished), messages,
                {{"runtime.c", part.text}}))
        {
            return false;
        }
        if (llvm::sys::fs::rename(unfinished, path) && !llvm::sys::fs::exists(path))
        {
            messages = "cannot write '" + path + "'";
            return false;
        }
        hasCompiled = true;
    }
    if (hasCompiled)
    {
        removeUnused(folder);
    }
    return true;
}

} // namespace tempra
