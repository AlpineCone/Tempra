#pragma once

#include <llvm/ADT/StringRef.h>

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace llvm
{
class Triple;
}

namespace tempra
{

/// Whether the compiler brings along what programs for this target are linked
/// with, so that they need nothing from the system where they are built.
bool hasOwnLibrary(const llvm::Triple& triple);

/// Finds the folder with the files that a program is linked with instead of those
/// of the system. They are musl for Linux and mingw-w64 for Windows, and the
/// compiler compiles them the first time they are needed. Returns false after a
/// problem. The folder has:
/// - `start.o`, which comes first, or `startLibrary.o` for a DLL
/// - `libc.a`, with everything else
/// For programs that use the glibc of the system where they run, it also has files such
/// as `libm.so`, which say what is in the libraries there.
/// For Android, it has them for all libraries of the phone.
/// For macOS, it only has `libSystem.tbd`, which says what is in the library there.
bool findSystemLibrary(const llvm::Triple& triple, std::string& folder, std::string& problem);

/// Whether programs for this target use the glibc of the system where they run.
bool usesGlibc(const llvm::Triple& triple);

/// The file of a part of glibc that a program looks for when it starts, such as
/// `libm.so.6` for `m`. The dynamic linker itself is `ld`.
std::string glibcName(llvm::StringRef library, const llvm::Triple& triple);

/// Whether the compiler knows what is in this library for programs that use glibc.
bool isPartOfGlibc(llvm::StringRef library);

/// The parts of Windows that every program is linked with, besides its library of C.
constexpr const char* WindowsLibraries[] = {"kernel32", "user32", "advapi32", "shell32", "ntdll", "bcrypt"};

/// The functions in these parts of Windows that take their parameters in a way of their own on x86 with 32 bits.
std::set<std::string, std::less<>> windowsFunctions(const std::vector<std::string>& libraries);

/// Finds the static library with the functions for numbers that the processor cannot handle by itself, or
/// makes it. It is for programs that are linked with nothing else that has them.
bool findNumberLibrary(const llvm::Triple& triple, std::string& path, std::string& problem);

/// Finds the static library of C++ in this folder, or makes it. macOS has its own.
bool findCppLibrary(const llvm::Triple& triple, const std::string& folder, std::string& path, std::string& problem);

/// Finds what belongs to a library of Windows in this folder, or makes it: an
/// import library for a DLL, a static library, or both. Adds nothing to `paths` if
/// the compiler does not know the name.
bool findWindowsLibrary(
    const llvm::Triple& triple, const std::string& folder, const std::string& name, std::vector<std::string>& paths, std::string& problem);

} // namespace tempra
