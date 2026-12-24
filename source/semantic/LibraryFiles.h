#pragma once

#include "semantic/Module.h"

#include <string>

namespace tempra
{

/// The folder with the files of the library, for editors and debuggers. They are written there
/// at the first call.
const std::string& folderOfLibrary();

/// Where the file of a module is, also if it belongs to the library.
std::string pathOf(const Module& module);

/// The file `debugger.py`, which shows debuggers how to print the values of the language.
std::string debuggerScript();

} // namespace tempra
