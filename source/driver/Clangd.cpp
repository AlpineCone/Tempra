#include "driver/Clangd.h"

#include "c/Clang.h"
#include "driver/Options.h"

#include <clangd/ClangdMain.h>
#include <llvm/ADT/STLExtras.h>
#include <llvm/TargetParser/Host.h>

namespace tempra
{

int runClangd(const char* program, const std::vector<std::string>& arguments)
{
    std::vector<std::string> all = {program};
    // Its own headers, such as stddef.h, which it would look for in a folder next to the compiler.
    if (llvm::none_of(arguments, [](const std::string& argument) { return argument.find("-resource-dir") != std::string::npos; }))
    {
        COptions options;
        options.triple = llvm::sys::getDefaultTargetTriple();
        const std::string folder = writeOwnFiles(options);
        if (folder.empty())
        {
            fail("the headers of Clang could not be written to the folder for caches");
            return 1;
        }
        all.push_back("--resource-dir=" + folder);
    }
    all.insert(all.end(), arguments.begin(), arguments.end());
    std::vector<char*> values;
    for (std::string& argument : all)
    {
        values.push_back(argument.data());
    }
    values.push_back(nullptr);
    return clang::clangd::clangdMain(static_cast<int>(all.size()), values.data());
}

} // namespace tempra
