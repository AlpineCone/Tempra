#pragma once

#include <string>
#include <vector>

namespace tempra
{

/// Writes a page in Markdown about each module, from the comments in front of what is public there.
int writeDocs(const std::vector<std::string>& arguments);

} // namespace tempra
