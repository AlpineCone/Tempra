#include "c/Headers.h"

#include "c/CppReader.h"

namespace tempra
{

namespace
{

COptions forCpp(COptions options)
{
    options.isCpp = true;
    return options;
}

} // namespace

Headers::Headers(const COptions& options, Program& program)
    : c(std::make_unique<HeaderReader>(options, program)), cpp(std::make_unique<CppReader>(forCpp(options), program))
{
}

Headers::~Headers() = default;

HeaderReader& Headers::readerOf(const Module& header) const
{
    return header.isCpp ? *cpp : *c;
}

void Headers::read(ModuleSet& set)
{
    c->read(set);
    cpp->read(set);
    cpp->checkThrows(set);
}

std::optional<CSymbol> Headers::find(const Module& header, std::string_view name)
{
    return readerOf(header).find(header, name);
}

std::optional<Headers::Description> Headers::describe(const Module& header, std::string_view name)
{
    return readerOf(header).describe(header, name);
}

std::vector<Headers::Listed> Headers::list(const Module& header)
{
    return readerOf(header).list(header);
}

std::vector<std::unique_ptr<llvm::Module>> Headers::makeBridges(llvm::LLVMContext& context, bool isOptimized, const std::string& text,
    bool usesHeaders, const std::function<bool(const std::string&)>& isWanted, std::string& problem)
{
    std::vector<std::unique_ptr<llvm::Module>> made;
    made.push_back(c->makeBridges(context, isOptimized, text, usesHeaders, isWanted, problem));
    made.push_back(cpp->makeBridges(context, isOptimized, "", false, isWanted, problem));
    std::erase(made, nullptr);
    return made;
}

void Headers::complete(StructInfo& info)
{
    cpp->complete(info);
}

void Headers::addMethods(StructInfo& info, std::string_view name)
{
    cpp->addMethods(info, name);
}

void Headers::addConstructors(StructInfo& info)
{
    cpp->addConstructors(info);
}

void Headers::addAllMethods(StructInfo& info)
{
    cpp->addAllMethods(info);
}

const Headers::Items* Headers::itemsOf(const StructInfo& info)
{
    return cpp->itemsOf(info);
}

bool Headers::takesType(const clang::NamedDecl& generic, size_t index) const
{
    return CppReader::takesType(generic, index);
}

CSymbol Headers::instantiate(const Module& header, const clang::NamedDecl& generic, const std::vector<GenericArgument>& arguments)
{
    return cpp->instantiate(header, generic, arguments);
}

bool Headers::declares(const Module& header, const Function& function)
{
    return cpp->declares(header, function);
}

void Headers::setCore(std::function<const Type*(std::string_view)> coreType)
{
    cpp->coreType = std::move(coreType);
}

} // namespace tempra
