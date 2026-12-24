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

/// The text of `library/core.tempra`.
extern const char* const coreSource;

} // namespace tempra
