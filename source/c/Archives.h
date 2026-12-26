#pragma once

#include <llvm/ADT/StringRef.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tempra
{

/// A tar archive in the compiler, compressed with zstd.
struct PackedArchive
{
    const uint64_t* bytes; ///< In the order of little-endian numbers.
    size_t packedSize;
    size_t size; ///< Of the archive, or a little more.
};

extern const PackedArchive PackedClangHeaders;
extern const PackedArchive PackedLinux; ///< See tools/packLinux.
extern const PackedArchive PackedWindows; ///< See tools/packWindows.
extern const PackedArchive PackedGlibc; ///< See tools/packGlibc.
extern const PackedArchive PackedAndroid; ///< See tools/packAndroid.
extern const PackedArchive PackedMacos; ///< See tools/packMacos.
extern const PackedArchive PackedCpp; ///< See tools/packCpp.py.

/// The names and contents of the files in an archive.
using ArchiveFiles = std::vector<std::pair<std::string, llvm::StringRef>>;

/// Clang's own headers.
const ArchiveFiles& clangHeaders();
/// The sources and headers of the C library for Linux, and the functions of the
/// compiler library for all systems.
const ArchiveFiles& linuxFiles();
/// The headers, the start-up code and the names in the DLLs of Windows.
const ArchiveFiles& windowsFiles();
/// The headers of glibc and Linux, and the names in the libraries.
const ArchiveFiles& glibcFiles();
/// The headers of the libraries of Android, and the names in them.
const ArchiveFiles& androidFiles();
/// The names in the system library of macOS.
const ArchiveFiles& macosFiles();
/// The headers and sources of the library of C++, which are the same for all systems.
const ArchiveFiles& cppFiles();

} // namespace tempra
