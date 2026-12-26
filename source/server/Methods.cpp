#include "server/Methods.h"
#include "syntax/Declarations.h"

#include <algorithm>
#include <format>
#include <functional>

namespace tempra
{

std::string SignatureWriter::prefixFor(const Module* module)
{
    if (module == nullptr || module == &target || module->name.empty() || (module->isLibrary && module->name == "core"))
    {
        return {};
    }
    for (const auto& [node, imported] : target.imports)
    {
        if (imported != module)
        {
            continue;
        }
        if (const auto* const header = as<HeaderImportDecl>(node))
        {
            return header->alias ? std::string(header->alias.text) + "." : "";
        }
        const auto* const declaration = as<ImportDecl>(node);
        if (declaration != nullptr && !declaration->path.empty())
        {
            return std::string((declaration->alias ? declaration->alias : declaration->path.back()).text) + ".";
        }
    }
    if (module->isHeader)
    {
        return {}; // Nobody knows how this file would find the header.
    }
    std::string name = module->name;
    if (!module->isLibrary && module->package != target.package && target.package != nullptr)
    {
        for (const auto& [known, package] : target.package->dependencies)
        {
            if (package == module->package)
            {
                name = module->name == package->mainModule ? known : known + "." + module->name;
            }
        }
    }
    if (!std::ranges::contains(missing, name))
    {
        missing.push_back(name);
    }
    return name.substr(name.rfind('.') + 1) + ".";
}

std::string SignatureWriter::nameOf(const TypeInfo& info, std::string_view name)
{
    std::string text = prefixFor(info.module) + std::string(name.substr(0, name.find('<')));
    if (!info.arguments.empty() && name.contains('<'))
    {
        std::string arguments;
        for (const GenericArgument& argument : info.arguments)
        {
            if (argument.type == nullptr)
            {
                return prefixFor(info.module) + std::string(name); // Has values, which are written as they are.
            }
            arguments += (arguments.empty() ? "" : ", ") + typeOf(argument.type);
        }
        text += "<" + arguments + ">";
    }
    return text;
}

std::string SignatureWriter::typeOf(const Type* type)
{
    const auto inner = [&]
    {
        const std::string text = typeOf(type->element);
        return type->element->is(TypeKind::Function) ? "(" + text + ")" : text;
    };
    const std::string mode = std::string(type->isOwned() ? "own " : type->isRaw() ? "raw " : "");
    const std::string change = type->isMutable && !type->isOwned() ? "var " : "";
    switch (type->kind)
    {
    case TypeKind::Pointer:
    case TypeKind::InterfacePointer: return mode + "*" + change + inner();
    case TypeKind::Slice:
    {
        std::string text = toString(type);
        return text == "str" ? text : mode + "[]" + change + inner();
    }
    case TypeKind::Array: return type->length >= UnknownLength ? toString(type) : std::format("[{}]{}", type->length, inner());
    case TypeKind::Optional: return "?" + inner();
    case TypeKind::Result: return typeOf(type->failure) + "!" + inner();
    case TypeKind::Function:
    {
        std::string text = typeOf(type->element) + "(";
        for (size_t i = 0; i < type->parameters.size(); ++i)
        {
            const bool showsOwner = type->modes[i] == PassMode::Take && !type->parameters[i]->isOwned();
            text += i == 0 ? "" : ", ";
            text += type->modes[i] == PassMode::Change ? "var " : showsOwner ? "own " : "";
            text += typeOf(type->parameters[i]);
        }
        text += ")";
        return mode.empty() ? text : mode + "(" + text + ")";
    }
    case TypeKind::Struct: return nameOf(*type->structure, type->name);
    case TypeKind::Enum: return nameOf(*type->enumeration, type->name);
    case TypeKind::Interface: return nameOf(*type->info, type->name);
    default: return toString(type);
    }
}

std::string SignatureWriter::signatureOf(const Function& function, const std::vector<std::string>& names)
{
    const FunctionDecl& declaration = *function.declaration;
    const SyntaxTree& tree = function.module->tree;
    const auto& tokens = tree.source.tokens;
    // In the same file, everything can stay as somebody wrote it, such as the names of aliases.
    const bool isSameFile = function.module == &target && (function.owner == nullptr || function.owner->arguments.empty());
    std::string text = function.isUnsafe ? "unsafe " : "";
    if (function.infersErrors && function.result != nullptr && function.result->is(TypeKind::Result))
    {
        // The errors that were found are a part of the type, if they have one name.
        text += function.result->failure->is(TypeKind::Enum) ? typeOf(function.result) : "!" + typeOf(function.success);
    }
    else if (declaration.result != nullptr && (isSameFile || function.type == nullptr))
    {
        text += textOf(tree, declaration.result->firstToken, declaration.result->endToken);
    }
    else
    {
        text += typeOf(function.result);
    }
    // An operator has more than one token.
    const uint32_t head = endOfHead(tree, &declaration);
    uint32_t name = declaration.name.token;
    if (declaration.function == FunctionKind::Operator && name > 0 && declaration.result != nullptr)
    {
        name = declaration.result->endToken;
    }
    uint32_t end = declaration.name.token + 1;
    while (declaration.function == FunctionKind::Operator && end < head && tokens[end].kind != TokenKind::LeftParen)
    {
        ++end;
    }
    text += " " + textOf(tree, name, end);
    if (declaration.function == FunctionKind::Computed)
    {
        return text;
    }
    text += "(";
    for (size_t i = 0; i < declaration.parameters.size(); ++i)
    {
        const Parameter& parameter = declaration.parameters[i];
        text += i == 0 ? "" : ", ";
        for (const Name& attribute : parameter.attributes)
        {
            text += std::string(attribute.text) + " ";
        }
        const std::string written = i < names.size() ? names[i] : std::string(parameter.name.text);
        if (parameter.isVariadic)
        {
            text += "...";
            continue;
        }
        const Type* const type = i < function.parameters.size() ? function.parameters[i]->type : nullptr;
        const bool isWritten = parameter.type != nullptr && (isSameFile || type == nullptr);
        const std::string shown = isWritten ? textOf(tree, parameter.type->firstToken, parameter.type->endToken) : typeOf(type);
        const bool showsOwner = parameter.mode == PassMode::Take && !shown.starts_with("own ");
        text += parameter.mode == PassMode::Change ? "var " : showsOwner ? "own " : "";
        text += shown + (written.empty() ? "" : " " + written);
    }
    text += ")";
    text += declaration.receiver == PassMode::Change ? " var" : declaration.receiver == PassMode::Take ? " own" : "";
    for (size_t i = 0; i < declaration.sources.size(); ++i)
    {
        std::string source(declaration.sources[i].text);
        for (size_t k = 0; k < std::min(names.size(), declaration.parameters.size()); ++k)
        {
            source = declaration.parameters[k].name.text == source ? names[k] : source;
        }
        text += (i == 0 ? " from " : ", ") + source;
    }
    return text;
}

void sortAsWritten(std::vector<const Function*>& methods)
{
    std::vector<const TypeInfo*> owners;
    for (const Function* method : methods)
    {
        if (!std::ranges::contains(owners, method->owner))
        {
            owners.push_back(method->owner);
        }
    }
    std::ranges::stable_sort(methods, {},
        [&](const Function* method) { return std::pair(std::ranges::find(owners, method->owner), method->declaration->name.token); });
}

std::vector<const Function*> overridableMethods(const StructInfo& info)
{
    std::vector<const Function*> result;
    if (info.base == nullptr)
    {
        return result;
    }
    const std::vector<Function*>& inherited = info.base->slots;
    for (size_t i = 0; i < inherited.size(); ++i)
    {
        const Function* const method = inherited[i];
        const bool isReplaced = i < info.slots.size() && info.slots[i] != method;
        const bool isHidden = method->access == Access::File && method->module != info.module && !method->isPure;
        // The errors of such a method are not known before its body is checked, which is too late.
        const bool isUnknown = method->infersErrors && !method->owner->arguments.empty();
        if (!isReplaced && !isHidden && !isUnknown && method->declaration != nullptr && method->module != nullptr)
        {
            result.push_back(method);
        }
    }
    sortAsWritten(result);
    std::ranges::stable_partition(result, [](const Function* method) { return method->isPure; });
    return result;
}

std::string accessBefore(Access access)
{
    switch (access)
    {
    case Access::Public: return "public ";
    case Access::Protected: return "protected ";
    case Access::Internal: return "internal ";
    default: return {};
    }
}

const TypeInfo* findType(const Program& program, const Module& module, const Node* declaration)
{
    const TypeInfo* found = nullptr;
    const auto look = [&](const TypeInfo& info)
    {
        if (info.origin == declaration && info.module == &module && (found == nullptr || info.isIdentity))
        {
            found = &info;
        }
    };
    std::ranges::for_each(program.structs, look);
    std::ranges::for_each(program.enums, look);
    std::ranges::for_each(program.interfaces, look);
    return found;
}

const Node* typeAround(const SyntaxTree& tree, uint32_t offset)
{
    const auto& tokens = tree.source.tokens;
    const Node* found = nullptr;
    for (const Node* item : tree.items)
    {
        const bool isType = item->kind == NodeKind::StructDecl || item->kind == NodeKind::EnumDecl || item->kind == NodeKind::InterfaceDecl;
        if (isType && item->endToken > item->firstToken && tokens[item->firstToken].range.begin <= offset &&
            (offset <= tokens[item->endToken - 1].range.end || tokens[item->endToken].kind == TokenKind::EndOfFile))
        {
            found = item;
        }
    }
    return found;
}

} // namespace tempra
