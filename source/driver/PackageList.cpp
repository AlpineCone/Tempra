#include "driver/PackageList.h"

#include "driver/Format.h"
#include "driver/Options.h"
#include "syntax/Declarations.h"
#include "syntax/Parser.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <optional>

namespace tempra
{

namespace
{

/// The parts of a `project.tempra` that matter here.
struct ProjectFile
{
    SourceFile file;
    Diagnostics diagnostics;
    SyntaxTree tree;
    const StructLiteral* project = nullptr;
    const ArrayLiteral* packages = nullptr;
    bool isClear = false; ///< Whether it is clear where packages are listed, or would be.

    explicit ProjectFile(const std::string& text) : file("project.tempra", text)
    {
        parse(file, diagnostics, tree);
        for (const Node* item : tree.items)
        {
            const auto* const global = as<GlobalDecl>(item);
            if (global != nullptr && global->name.text == "project")
            {
                project = as<StructLiteral>(global->value);
            }
        }
        if (project != nullptr && !diagnostics.hasErrors())
        {
            const Node* const list = valueOf(*project, "packages");
            packages = as<ArrayLiteral>(list);
            isClear = list == nullptr || packages != nullptr;
        }
    }

    static const Node* valueOf(const StructLiteral& literal, std::string_view name)
    {
        const auto found = std::ranges::find(literal.fields, name, [](const FieldValue& field) { return field.name.text; });
        return found == literal.fields.end() ? nullptr : found->value;
    }

    uint32_t beginOf(uint32_t token) const { return tree.source.tokens[token].range.begin; }

    uint32_t endOf(uint32_t token) const { return tree.source.tokens[token].range.end; }

    const StructLiteral* packageOf(const std::string& name) const
    {
        if (packages == nullptr)
        {
            return nullptr;
        }
        for (const Node* each : packages->elements)
        {
            const auto* const package = as<StructLiteral>(each);
            const Node* const value = package != nullptr ? valueOf(*package, "name") : nullptr;
            if (value != nullptr && textOf(tree, value->firstToken, value->endToken) == "\"" + name + "\"")
            {
                return package;
            }
        }
        return nullptr;
    }

    /// Whether a comma follows the last thing before the token that closes a list.
    bool hasComma(uint32_t closing) const { return tree.source.tokens[closing - 1].kind == TokenKind::Comma; }
};

std::string quoted(const std::string& value)
{
    std::string text = "\"";
    for (const char c : value)
    {
        text += c == '"' || c == '\\' ? std::string("\\") + c : c == '{' || c == '}' ? std::string(2, c) : std::string(1, c);
    }
    return text + "\"";
}

} // namespace

PackageList::PackageList(const std::filesystem::path& folder) : path(folder / "project.tempra")
{
    if (readFile(path.generic_string(), text))
    {
        const ProjectFile file(text);
        isInStyle = !file.diagnostics.hasErrors() && formatText(path.generic_string(), text) == text;
    }
}

std::string PackageList::textOf(const ProjectPackage& package)
{
    std::string made = "Package\n{\n";
    for (const auto& [name, value] : {std::pair("name", &package.name), std::pair("path", &package.path),
             std::pair("address", &package.address), std::pair("version", &package.version), std::pair("folder", &package.folder),
             std::pair("commit", &package.commit), std::pair("hash", &package.hash), std::pair("prebuilt", &package.prebuilt)})
    {
        if (!value->empty())
        {
            made += std::format("    {} = {},\n", name, quoted(*value));
        }
    }
    return made + "}";
}

void PackageList::replace(size_t begin, size_t end, const std::string& better)
{
    text.replace(begin, end - begin, better);
}

bool PackageList::add(const ProjectPackage& package)
{
    const ProjectFile file(text);
    if (!file.isClear)
    {
        return false;
    }
    // Each line of the package is as far to the right as the list is.
    std::string entry;
    for (const char c : textOf(package))
    {
        entry += c == '\n' ? std::string("\n        ") : std::string(1, c);
    }
    if (file.packages == nullptr)
    {
        const uint32_t closing = file.project->endToken - 1;
        const uint32_t end = file.endOf(closing - 1);
        const bool needsComma = !file.project->fields.empty() && !file.hasComma(closing);
        replace(end, end, std::format("{}\n    packages = [\n        {},\n    ],", needsComma ? "," : "", entry));
        return true;
    }
    const uint32_t closing = file.packages->endToken - 1;
    const uint32_t end = file.endOf(closing - 1);
    const bool needsComma = !file.packages->elements.empty() && !file.hasComma(closing);
    const bool hasLine = text.substr(end, file.beginOf(closing) - end).contains('\n');
    replace(end, end, std::format("{}\n        {},{}", needsComma ? "," : "", entry, hasLine ? "" : "\n    "));
    return true;
}

bool PackageList::remove(const std::string& name)
{
    const ProjectFile file(text);
    const StructLiteral* const package = file.packageOf(name);
    if (package == nullptr)
    {
        return false;
    }
    size_t begin = file.beginOf(package->firstToken);
    const bool hasComma = file.tree.source.tokens[package->endToken].kind == TokenKind::Comma;
    const size_t end = file.endOf(package->endToken - (hasComma ? 0 : 1));
    // The space in front goes too, but not a comment.
    begin = text.find_last_not_of(" \t\r\n", begin - 1) + 1;
    replace(begin, end, "");
    if (file.packages->elements.size() == 1)
    {
        const size_t next = text.find_first_not_of(" \t\r\n", begin);
        if (text[begin - 1] == '[' && text[next] == ']')
        {
            replace(begin, next, "");
        }
    }
    return true;
}

bool PackageList::set(const std::string& name, const std::string& field, const std::string& value)
{
    const ProjectFile file(text);
    const StructLiteral* const package = file.packageOf(name);
    if (package == nullptr)
    {
        return false;
    }
    if (const Node* const old = ProjectFile::valueOf(*package, field); old != nullptr)
    {
        replace(file.beginOf(old->firstToken), file.endOf(old->endToken - 1), quoted(value));
        return true;
    }
    const uint32_t closing = package->endToken - 1;
    const uint32_t end = file.endOf(closing - 1);
    const char* const comma = file.hasComma(closing) ? "" : ",";
    // Where the brace has a line of its own, the field gets one too.
    const size_t line = text.rfind('\n', file.beginOf(closing)) + 1;
    const std::string before = text.substr(line, file.beginOf(closing) - line);
    const bool hasLine = before.find_first_not_of(" \t") == std::string::npos;
    replace(end, end,
        hasLine ? std::format("{}\n{}    {} = {},", comma, before, field, quoted(value))
                : std::format("{} {} = {}", comma, field, quoted(value)));
    return true;
}

bool PackageList::clear(const std::string& name, const std::string& field)
{
    const ProjectFile file(text);
    const StructLiteral* const package = file.packageOf(name);
    if (package == nullptr)
    {
        return false;
    }
    if (const Node* const old = ProjectFile::valueOf(*package, field); old != nullptr)
    {
        const bool hasComma = file.tree.source.tokens[old->endToken].kind == TokenKind::Comma;
        const uint32_t begin = file.beginOf(old->firstToken - 2); // In front of it are the name and '='.
        // The space in front goes too, but not a comment.
        const size_t start = text.find_last_not_of(" \t\r\n", begin - 1) + 1;
        replace(start, file.endOf(old->endToken - (hasComma ? 0 : 1)), "");
    }
    return true;
}

bool PackageList::save() const
{
    const std::string made = isInStyle ? formatText(path.generic_string(), text).value_or(text) : text;
    std::ofstream stream(path, std::ios::binary);
    stream << made;
    return stream.flush().good() || fail("cannot write '" + path.generic_string() + "'");
}

} // namespace tempra
