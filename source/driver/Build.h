#pragma once

#include "c/Headers.h"
#include "driver/Options.h"
#include "middle/Analyze.h"
#include "semantic/Index.h"
#include "semantic/Module.h"

namespace tempra
{

/// A program that was read and checked.
struct Analysis
{
    Options options; ///< Changed to what the imports of the program need.
    ModuleSet set;
    Program program;
    std::unique_ptr<Headers> headers;
    Middle middle;
};

/// Reads the files of a program. Returns false if the first one cannot be read.
bool readProgram(const Options& options, const FileReader& read, Analysis& analysis);

/// Looks for errors in a program that was read. They are in its modules.
void checkProgram(Analysis& analysis, Index* index = nullptr);

/// Reads and checks a program, and prints what is wrong with it.
bool analyze(const Options& options, Analysis& analysis);

/// Only looks for errors, in a file or in the project of this folder.
bool check(const Options& options);

/// Builds what the options ask for, or the project of this folder.
bool build(Options& options);

/// Puts the files in C and the objects into a static library, and nothing else.
bool buildSources(const Options& options);

/// Prints a line for each program and library of the project.
bool listOutputs();

/// Runs the tests of a program and of the files that it imports, or those of a project.
/// Returns 1 if one failed.
int test(Options& options);

/// Builds a program, or that of a project, and runs it, in a debugger if that is wanted.
/// Returns its exit code.
int buildAndRun(Options& options, bool isDebugged);

} // namespace tempra
