#pragma once

namespace tempra
{

struct LibraryModule
{
    const char* name; ///< As it is imported: `std.console`.
    const char* text;
};

/// The modules of `library/std`. The last one has no name.
extern const LibraryModule libraryModules[];

/// The files of `library/core`, which are one module. The last one is null. Compilers have a limit for the length of one literal.
extern const char* const coreSources[];

/// The text of `runtime/windows.c`.
extern const char* const windowsRuntime;
/// More of that for programs without an operating system.
extern const char* const bareRuntime;
/// The text of `runtime/macos.c`.
extern const char* const macosRuntime;
/// The text of `runtime/linux.c`.
extern const char* const linuxRuntime;
/// The text of `runtime/glibc.c`.
extern const char* const glibcRuntime;
/// The text of `runtime/android.c`.
extern const char* const androidRuntime;

} // namespace tempra
