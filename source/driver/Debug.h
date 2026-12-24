#pragma once

#include <string>
#include <vector>

namespace tempra
{

/// Runs a program in the debugger of this system, which learns how to show the values of the
/// language. Returns its exit code.
int debugProgram(const std::string& program, const std::vector<std::string>& arguments);

/// Runs `tempra debug-adapter`: the debugger of this system answers an editor over the standard
/// input and output, with the Debug Adapter Protocol. With `--describe`, only prints which
/// debugger that is, and the path of the script that shows it how to print values. LLDB has to
/// be told by the editor to load it.
int runDebugAdapter(const std::vector<std::string>& arguments);

} // namespace tempra
