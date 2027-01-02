#pragma once

#include "semantic/Ir.h"

#include <llvm/IR/Module.h>
#include <llvm/Target/TargetMachine.h>

#include <memory>
#include <string>

namespace tempra
{

enum class Optimization : uint8_t
{
    None, ///< -O0
    Some, ///< -O1
    More, ///< -O2
    Most, ///< -O3
    Small, ///< -Os
    Smallest, ///< -Oz
};

/// What is made of a program.
enum class OutputKind : uint8_t
{
    Executable,
    StaticLibrary,
    SharedLibrary,
    Object,
    Assembly,
    Intermediate, ///< The code of LLVM as text.
};

struct TargetOptions
{
    std::string triple{}; ///< Empty for this machine.
    std::string processor{}; ///< The oldest one that has to run it, or `native`. Empty for the usual one.
    Optimization optimization = Optimization::None;
    OutputKind kind = OutputKind::Executable;
    bool checksOverflow = true;
    bool hasDebugInfo = false;
    bool runsTests = false; ///< Whether the program runs its tests instead of `main`.
};

/// Whether programs for this target run without an operating system.
inline bool hasNoSystem(const llvm::Triple& triple)
{
    return triple.getOS() == llvm::Triple::UnknownOS;
}

/// Whether the code in Tempra gets its memory from `runtime/allocator.c` under its own names, instead
/// of from the C library. That is slower on most systems, except for musl, which already contains
/// the same allocator. Object files do without, so that they fit into any program.
bool hasOwnAllocator(const TargetOptions& options, const llvm::Triple& triple);

/// What WebAssembly has besides its first version. Every browser with WebGPU knows it.
constexpr const char* WebFeatures = "+simd128";

/// The name of a processor in the archives with the system libraries.
std::string processorOf(const llvm::Triple& triple);

/// What a processor of ARM with 32 bits has for numbers with a fraction, if nobody names one. Linux
/// passes such numbers in its registers. Not every old one has NEON, so Tempra does not expect it there.
std::string floatUnitOf(const llvm::Triple& triple);

/// Whether programs for this target run in a browser.
inline bool isWeb(const llvm::Triple& triple)
{
    return triple.isWasm();
}

/// The names of the target, as the program can ask for them.
TargetNames namesOf(const TargetOptions& options, const llvm::Triple& triple);

/// Returns null and sets `problem` if the target is unknown.
std::unique_ptr<llvm::TargetMachine> createTarget(const TargetOptions& options, std::string& problem);

void optimize(llvm::Module& module, llvm::TargetMachine& target, const TargetOptions& options);

/// The metadata that lists where each piece of inline assembly stands.
constexpr const char* AssemblyPlaces = "tempra.assembly";

/// Writes an object file, or one with assembly or with code of LLVM. Returns
/// false and sets `problem` if that fails.
bool writeOutput(llvm::Module& module, llvm::TargetMachine& target, OutputKind kind, const std::string& path, std::string& problem);

} // namespace tempra
