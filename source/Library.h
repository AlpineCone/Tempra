#pragma once

namespace tempra
{

struct LibraryModule
{
    const char* name; ///< As it is imported: `std.console`.
    const char* text;
};

/// The modules of `library/std`. The last one has no name.
extern const LibraryModule LibraryModules[];

/// The files of `library/core`, which are one module. The last one is null. Compilers have a limit for the length of one literal.
extern const char* const CoreSources[];

/// The text of `docs/errors.md`, which `tempra explain` shows.
extern const char* const ErrorsPage;
/// The text of `runtime/debugger.py`.
extern const char* const DebuggerScript;
/// The text of `runtime/windows.c`.
extern const char* const WindowsRuntime;
/// More of that for programs without an operating system.
extern const char* const BareRuntime;
/// The text of `runtime/macos.c`.
extern const char* const MacosRuntime;
/// The text of `runtime/linux.c`.
extern const char* const LinuxRuntime;
/// The text of `runtime/linuxMemory.c`.
extern const char* const LinuxMemory;
/// The text of `runtime/allocator.c`, which is for all systems.
extern const char* const Allocator;
/// The text of `runtime/glibc.c`.
extern const char* const GlibcRuntime;
/// The text of `runtime/android.c`.
extern const char* const AndroidRuntime;
/// The files in `runtime/web`, by their names there. The last one has no name.
extern const LibraryModule WebFiles[];

} // namespace tempra
