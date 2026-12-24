#include "semantic/Check.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

using namespace tempra;

namespace
{

constexpr std::string_view usage = "Usage: tempra check <file>\n";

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

int checkFile(const std::string& path)
{
    ModuleSet set;
    if (!loadModules(path, readFile, set))
    {
        std::fprintf(stderr, "The file '%s' cannot be read.\n", path.c_str());
        return 1;
    }
    Program program(64);
    if (!set.hasSyntaxErrors())
    {
        check(set, program);
    }
    std::fputs(set.render().c_str(), stderr);
    return set.hasErrors() ? 1 : 0;
}

} // namespace

int main(int count, char** arguments)
{
    if (count == 3 && std::string_view(arguments[1]) == "check")
    {
        return checkFile(arguments[2]);
    }
    std::fputs(usage.data(), stderr);
    return 1;
}
