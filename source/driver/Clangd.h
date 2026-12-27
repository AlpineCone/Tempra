#pragma once

#include <string>
#include <vector>

namespace tempra
{

/// `tempra clangd`: runs the clangd that is a part of this compiler, which helps editors with C and C++.
/// It takes the same arguments as clangd itself.
int runClangd(const char* program, const std::vector<std::string>& arguments);

} // namespace tempra
