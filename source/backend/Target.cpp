#include "backend/Target.h"

#include "backend/IndexChecks.h"

#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/IR/DiagnosticInfo.h>
#include <llvm/IR/DiagnosticPrinter.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/MC/MCSubtargetInfo.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/ARMTargetParser.h>
#include <llvm/TargetParser/Host.h>

#include <algorithm>
#include <format>

namespace tempra
{

namespace
{

/// The errors that LLVM finds in inline assembly.
struct AssemblyErrors
{
    const llvm::Module& module;
    std::string text{};
};

class AssemblyHandler : public llvm::DiagnosticHandler
{
public:
    explicit AssemblyHandler(AssemblyErrors& errors) : errors(errors) {}

    bool handleDiagnostics(const llvm::DiagnosticInfo& information) override
    {
        if (information.getSeverity() != llvm::DS_Error)
        {
            return true;
        }
        uint64_t cookie = 0;
        std::string message;
        if (const auto* source = llvm::dyn_cast<llvm::DiagnosticInfoSrcMgr>(&information))
        {
            cookie = source->getLocCookie();
            message = source->getSMDiag().getMessage().str();
        }
        else
        {
            if (const auto* inlined = llvm::dyn_cast<llvm::DiagnosticInfoInlineAsm>(&information))
            {
                cookie = inlined->getLocCookie();
            }
            llvm::raw_string_ostream stream(message);
            llvm::DiagnosticPrinterRawOStream printer(stream);
            information.print(printer);
        }
        const llvm::NamedMDNode* places = errors.module.getNamedMetadata(AssemblyPlaces);
        if (places != nullptr && cookie > 0 && cookie <= places->getNumOperands())
        {
            const auto* place = llvm::cast<llvm::MDString>(places->getOperand(static_cast<unsigned>(cookie - 1))->getOperand(0));
            message = std::format("in the assembly at {}: {}", std::string_view(place->getString()), message);
        }
        if (errors.text.find(message) == std::string::npos) // Code can be there several times.
        {
            errors.text += (errors.text.empty() ? "" : "\n") + message;
        }
        return true;
    }

private:
    AssemblyErrors& errors;
};

} // namespace

std::string processorOf(const llvm::Triple& triple)
{
    return triple.isWasm() ? "wasm32" : triple.isAArch64() ? "aarch64" : triple.isX86_64() ? "x86_64" : triple.isX86() ? "i386" : "arm";
}

std::string floatUnitOf(const llvm::Triple& triple)
{
    if (!(triple.isARM() || triple.isThumb()) || hasNoSystem(triple) || llvm::ARM::parseArchVersion(triple.getArchName()) >= 8)
    {
        return "";
    }
    return llvm::ARM::parseArchVersion(triple.getArchName()) < 7 ? "vfp2" : triple.isAndroid() ? "neon" : "vfp3d16";
}

bool hasOwnAllocator(const TargetOptions& options, const llvm::Triple& triple)
{
    const bool isProgram =
        options.kind == OutputKind::Executable || options.kind == OutputKind::StaticLibrary || options.kind == OutputKind::SharedLibrary;
    return isProgram && (triple.isOSWindows() || triple.isMacOSX() || (triple.isOSLinux() && triple.isGNUEnvironment()));
}

TargetNames namesOf(const TargetOptions& options, const llvm::Triple& triple)
{
    TargetNames names;
    names.operatingSystem = triple.isOSDarwin() ? "MacOs"
        : triple.isOSWindows()                  ? "Windows"
        : triple.isOSLinux()                    ? "Linux"
        : isWeb(triple)                         ? "Web"
                                                : "None";
    names.architecture = triple.isAArch64() ? "Arm64"
        : isWeb(triple)                     ? "Wasm32"
        : triple.isX86_64()                 ? "X64"
        : triple.isX86()                    ? "X86"
                                            : "Arm32";
    constexpr const char* levels[] = {"None", "Some", "More", "Most", "Small", "Smallest"};
    names.optimization = levels[static_cast<size_t>(options.optimization)];
    names.checksOverflow = options.checksOverflow;
    names.isAndroid = triple.isAndroid();
    names.isProgram = options.kind == OutputKind::Executable;
    names.isThumb = triple.isThumb();
    names.hasFloat128InC = triple.isWasm() || (triple.isAArch64() && !triple.isOSDarwin() && !triple.isOSWindows()) ||
        (triple.isX86() && (triple.isOSLinux() || triple.isOSWindows()));
    return names;
}

std::unique_ptr<llvm::TargetMachine> createTarget(const TargetOptions& options, std::string& problem)
{
    static const bool isReady = []
    {
        llvm::InitializeAllTargetInfos();
        llvm::InitializeAllTargets();
        llvm::InitializeAllTargetMCs();
        llvm::InitializeAllAsmPrinters();
        llvm::InitializeAllAsmParsers();
        // LLVM thinks that putting single values into a vector is cheaper than it is. Where
        // it expects to win next to nothing, the code gets slower, often a lot.
        const auto threshold = llvm::cl::getRegisteredOptions().find("slp-threshold");
        if (threshold != llvm::cl::getRegisteredOptions().end())
        {
            static_cast<llvm::cl::opt<int>*>(threshold->second)->setValue(6);
        }
        // Programs for the web can have exceptions of C++ in them, and 'setjmp' of C.
        for (const char* name : {"wasm-enable-eh", "wasm-enable-sjlj"})
        {
            const auto exceptions = llvm::cl::getRegisteredOptions().find(name);
            if (exceptions != llvm::cl::getRegisteredOptions().end())
            {
                static_cast<llvm::cl::opt<bool>*>(exceptions->second)->setValue(true);
            }
        }
        return true;
    }();
    static_cast<void>(isReady);
    const llvm::Triple triple(options.triple.empty() ? llvm::sys::getDefaultTargetTriple() : llvm::Triple::normalize(options.triple));
    using Processor = llvm::Triple::ArchType;
    constexpr Processor supported[] = {
        Processor::x86_64, Processor::aarch64, Processor::x86, Processor::arm, Processor::thumb, Processor::wasm32};
    const bool isOldArm = (triple.isARM() || triple.isThumb()) && llvm::ARM::parseArchVersion(triple.getArchName()) < 6;
    if (!std::ranges::contains(supported, triple.getArch()) || isOldArm)
    {
        problem = std::format("the target '{}' is not supported. Use x64, arm64, x86, arm32 or web", triple.str());
        return nullptr;
    }
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, problem);
    if (target == nullptr)
    {
        return nullptr;
    }
    const auto level = options.optimization == Optimization::None ? llvm::CodeGenOptLevel::None
        : options.optimization == Optimization::Some              ? llvm::CodeGenOptLevel::Less
        : options.optimization == Optimization::Most              ? llvm::CodeGenOptLevel::Aggressive
                                                                  : llvm::CodeGenOptLevel::Default;
    // The oldest processors that systems still support.
    const bool isOldX86 = triple.isX86() && !triple.isX86_64();
    std::string processor = isOldX86 ? "i686" : triple.isX86() ? "x86-64" : triple.isOSDarwin() ? "apple-m1" : "generic";
    std::string features = isWeb(triple) ? WebFeatures : isOldX86 ? "+sse2" : "";
    if (const std::string unit = floatUnitOf(triple); !unit.empty() && options.processor.empty())
    {
        features = "+" + unit + (unit == "neon" ? "" : ",-neon");
    }
    if (options.processor == "native")
    {
        if (llvm::Triple(llvm::sys::getProcessTriple()).getArch() != triple.getArch())
        {
            problem = "'native' is the processor of this machine, which is not of the kind that the target needs";
            return nullptr;
        }
        processor = llvm::sys::getHostCPUName().str();
        for (const auto& [name, isThere] : llvm::sys::getHostCPUFeatures())
        {
            features += (features.empty() ? "" : ",") + std::string(isThere ? "+" : "-") + name.str();
        }
    }
    else if (!options.processor.empty())
    {
        const std::unique_ptr<llvm::MCSubtargetInfo> known(target->createMCSubtargetInfo(triple, "", ""));
        if (isWeb(triple) || !known->isCPUStringValid(options.processor))
        {
            problem = std::format("LLVM knows no processor '{}' for this target. 'native' is the one of this machine", options.processor);
            return nullptr;
        }
        processor = options.processor;
        features = isOldX86 ? "" : features;
    }
    if (isOldX86)
    {
        // The older unit computes with more digits than the types have, so results would differ
        // from those on all other processors, and even between two builds.
        const std::unique_ptr<llvm::MCSubtargetInfo> chosen(target->createMCSubtargetInfo(triple, processor, features));
        if (!chosen->checkFeatures("+sse2"))
        {
            problem =
                std::format("the processor '{}' has no SSE2, which numbers with a fraction need. The first ones with it are 'pentium4' "
                            "and 'athlon64'",
                    processor);
            return nullptr;
        }
    }
    llvm::TargetOptions machineOptions;
    machineOptions.UseInitArray = true; // Systems do not run the older `.ctors` any more.
    machineOptions.FunctionSections = true;
    machineOptions.DataSections = true;
    return std::unique_ptr<llvm::TargetMachine>(target->createTargetMachine(triple, processor, features, machineOptions,
        hasNoSystem(triple) || isWeb(triple) ? llvm::Reloc::Static : llvm::Reloc::PIC_, std::nullopt, level));
}

void optimize(llvm::Module& module, llvm::TargetMachine& target, const TargetOptions& options)
{
    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager components;
    llvm::ModuleAnalysisManager modules;
    // LLVM only does this when it is asked to: it computes neighbors, such as the
    // parts of a vector in a struct, with one instruction.
    llvm::PipelineTuningOptions tuning;
    tuning.SLPVectorization = options.optimization != Optimization::Some;
    llvm::PassBuilder passes(&target, tuning);
    passes.registerModuleAnalyses(modules);
    passes.registerCGSCCAnalyses(components);
    passes.registerFunctionAnalyses(functions);
    passes.registerLoopAnalyses(loops);
    passes.crossRegisterProxies(loops, functions, components, modules);
    // Loops have their final form there, and vectors come next.
    passes.registerVectorizerStartEPCallback(
        [](llvm::FunctionPassManager& manager, llvm::OptimizationLevel level)
        {
            if (level != llvm::OptimizationLevel::O1)
            {
                manager.addPass(IndexCheckPass());
            }
        });
    using Level = llvm::OptimizationLevel;
    if (options.optimization == Optimization::None)
    {
        passes.buildO0DefaultPipeline(Level::O0).run(module, modules);
        return;
    }
    // The levels for size are the usual one, and each function asks for less code.
    const Level level = options.optimization == Optimization::Some ? Level::O1
        : options.optimization == Optimization::Most               ? Level::O3
                                                                   : Level::O2;
    passes.buildPerModuleDefaultPipeline(level).run(module, modules);
}

bool writeOutput(llvm::Module& module, llvm::TargetMachine& target, OutputKind kind, const std::string& path, std::string& problem)
{
    std::error_code failure;
    llvm::raw_fd_ostream stream(path, failure, llvm::sys::fs::OF_None);
    if (failure)
    {
        problem = std::format("cannot write '{}': {}", path, failure.message());
        return false;
    }
    if (kind == OutputKind::Intermediate)
    {
        module.print(stream, nullptr);
    }
    else
    {
        llvm::legacy::PassManager passes;
        const auto type = kind == OutputKind::Assembly ? llvm::CodeGenFileType::AssemblyFile : llvm::CodeGenFileType::ObjectFile;
        if (target.addPassesToEmitFile(passes, stream, nullptr, type))
        {
            problem = "this target cannot write such files";
            return false;
        }
        // Inline assembly is read only now.
        AssemblyErrors errors{module, {}};
        module.getContext().setDiagnosticHandler(std::make_unique<AssemblyHandler>(errors));
        passes.run(module);
        module.getContext().setDiagnosticHandler(nullptr);
        if (!errors.text.empty())
        {
            problem = errors.text;
            return false;
        }
    }
    stream.close();
    if (stream.has_error())
    {
        problem = std::format("cannot write '{}': {}", path, stream.error().message());
        stream.clear_error();
        return false;
    }
    return true;
}

} // namespace tempra
