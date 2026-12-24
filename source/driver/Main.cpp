#include "middle/Analyze.h"
#include "semantic/Check.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

using namespace tempra;

namespace
{

constexpr std::string_view usage = "Usage: tempra check <file>\n"
                                   "       tempra graph <file> <function>   shows a function as the compiler sees it\n";

bool readFile(const std::string& path, std::string& text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

int checkFile(const std::string& path, std::string_view shown)
{
    ModuleSet set;
    if (!loadModules(path, readFile, set))
    {
        std::fprintf(stderr, "The file '%s' cannot be read.\n", path.c_str());
        return 1;
    }
    Program program(64);
    Middle middle;
    if (!set.hasSyntaxErrors())
    {
        check(set, program);
    }
    if (!set.hasErrors())
    {
        analyze(program, middle);
    }
    for (const auto& [function, graph] : middle.graphs)
    {
        if (function->name == shown)
        {
            std::fputs(dump(*graph).c_str(), stdout);
        }
    }
    std::fputs(set.render().c_str(), stderr);
    return set.hasErrors() ? 1 : 0;
}

} // namespace

int main(int count, char** arguments)
{
    if (count == 3 && std::string_view(arguments[1]) == "check")
    {
        return checkFile(arguments[2], "");
    }
    if (count == 4 && std::string_view(arguments[1]) == "graph")
    {
        return checkFile(arguments[2], arguments[3]);
    }
    std::fputs(usage.data(), stderr);
    return 1;
}
