#pragma once

#include "syntax/Parser.h"

#include <string>

namespace tempra
{

/// The text of a file in the style of Tempra. Only spaces and line breaks change: where a
/// line may end is up to the writer, while indentation, spaces inside of lines and the places
/// of braces are not. The file must have no errors.
std::string format(const SyntaxTree& tree);

} // namespace tempra
