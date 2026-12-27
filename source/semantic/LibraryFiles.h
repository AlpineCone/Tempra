#pragma once

#include "semantic/Module.h"

#include <string>
#include <string_view>

namespace tempra
{

/// The folder with the files of the library, for editors and debuggers. They are written there
/// at the first call.
const std::string& folderOfLibrary();

/// Where the file of a module is, also if it belongs to the library.
std::string pathOf(const Module& module);

/// The module of `library/std` with a function that acts like a method of this name on values of
/// a type. Empty if there is none.
std::string libraryModuleWith(std::string_view method, std::string_view type);

/// The module of `library/std` whose last name is this one, such as `std.console` for `console`.
/// Empty if there is none.
std::string libraryModuleNamed(std::string_view name);

/// The file `debugger.py`, which shows debuggers how to print the values of the language.
std::string debuggerScript();

} // namespace tempra
