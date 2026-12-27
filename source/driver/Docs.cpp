#include "driver/Docs.h"

#include "driver/Format.h"
#include "driver/Options.h"
#include "syntax/Comments.h"
#include "syntax/Declarations.h"
#include "text/CommentText.h"
#include "text/Diagnostics.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>

namespace tempra
{

namespace
{

namespace fs = std::filesystem;

/// A module that gets a page.
struct Page
{
    std::string name; ///< As in an import.
    SourceFile file;
    SyntaxTree tree;
    std::map<std::string, std::string, std::less<>> places; ///< The heading for each name on this page, as links need it.

    Page(std::string name, const std::string& path, std::string text) : name(std::move(name)), file(path, std::move(text)) {}

    std::string fileName() const { return name + ".md"; }
};

bool isPublic(const Node* node)
{
    const Modifiers* modifiers = modifiersOf(node);
    return modifiers != nullptr && (modifiers->access == Access::Public || modifiers->access == Access::Protected);
}

bool hasMembers(const Node* node)
{
    return node->kind == NodeKind::StructDecl || node->kind == NodeKind::EnumDecl || node->kind == NodeKind::InterfaceDecl;
}

/// The link that GitHub and others make from a heading.
std::string linkOf(std::string_view heading)
{
    std::string link;
    for (const char c : heading)
    {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-')
        {
            link += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        else if (c == ' ')
        {
            link += '-';
        }
    }
    return link;
}

/// The first sentence, on one line.
std::string firstSentence(const std::string& text)
{
    std::string line;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const bool isEnd = text[i] == '\n';
        if (isEnd && i + 1 < text.size() && text[i + 1] == '\n')
        {
            break; // The end of the paragraph.
        }
        if (text[i] == '.' && (i + 1 == text.size() || text[i + 1] == ' ' || text[i + 1] == '\n'))
        {
            return line + '.';
        }
        line += isEnd ? ' ' : text[i];
    }
    while (line.ends_with(' ') || line.ends_with(':'))
    {
        line.pop_back();
    }
    return line;
}

/// Lets a text stand in a table.
std::string inCell(const std::string& text)
{
    std::string result;
    for (const char c : text)
    {
        result += c == '|' ? "\\|" : std::string(1, c);
    }
    return result;
}

std::string indented(const std::string& text, std::string_view margin)
{
    std::string result;
    for (size_t i = 0; i < text.size();)
    {
        const size_t end = std::min(text.find('\n', i), text.size());
        result += (end > i ? std::string(margin) : "") + text.substr(i, end - i) + '\n';
        i = end + 1;
    }
    return result;
}

class Writer
{
public:
    explicit Writer(std::deque<Page>& pages) : pages(pages) {}

    std::string write(const Page& written)
    {
        page = &written;
        const std::string about = linked(documentationOfFile(page->tree).text);
        std::string text = std::format("# {}\n\n{}", page->name, about.empty() ? "" : about + "\n");
        std::vector<const Node*> items;
        for (const Node* item : page->tree.items)
        {
            if (isPublic(item) && nameOf(item))
            {
                items.push_back(item);
            }
        }
        text += contents(items);
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (const std::string section = sectionBefore(items[i], i > 0 ? items[i - 1] : nullptr); !section.empty())
            {
                text += std::format("## {}\n\n", section);
            }
            const std::string_view name = nameOf(items[i]).text;
            if (i == 0 || nameOf(items[i - 1]).text != name)
            {
                text += std::format("### {}\n\n", name);
            }
            text += describe(items[i]);
        }
        while (text.ends_with("\n\n"))
        {
            text.pop_back();
        }
        return text;
    }

    /// Finds out which headings the page will have.
    static void findPlaces(Page& page)
    {
        page.places.clear();
        std::map<std::string, int> counts;
        std::string_view last;
        const Node* before = nullptr;
        Writer self(page);
        counts[linkOf(page.name)] = 1;
        for (const Node* item : page.tree.items)
        {
            const std::string_view name = isPublic(item) ? nameOf(item).text : std::string_view();
            if (name.empty())
            {
                continue;
            }
            if (const std::string section = self.sectionBefore(item, before); !section.empty())
            {
                ++counts[linkOf(section)];
            }
            before = item;
            if (name == last)
            {
                continue;
            }
            last = name;
            const std::string link = linkOf(name);
            const int count = counts[link]++;
            page.places.try_emplace(std::string(name), count == 0 ? link : std::format("{}-{}", link, count));
        }
    }

private:
    std::deque<Page>& pages;
    const Page* page = nullptr;
    const Node* owner = nullptr; ///< The type whose members are being described.
    std::deque<Page> none;

    explicit Writer(const Page& page) : pages(none), page(&page) {}

    std::string documentationOf(const Node* node) const
    {
        if (const Documentation documentation = documentationBefore(page->tree, node->firstToken); !documentation.text.empty())
        {
            return documentation.text;
        }
        // Behind it, on the same line.
        const uint32_t end = page->tree.source.tokens[node->endToken - 1].range.end;
        const std::string_view text = page->file.text();
        std::string_view rest = text.substr(end, std::min(text.find('\n', end), text.size()) - end);
        rest.remove_prefix(std::min(rest.find_first_not_of(" ,;"), rest.size()));
        if (!rest.starts_with("//"))
        {
            return {};
        }
        rest.remove_prefix(std::min(rest.find_first_not_of("/ "), rest.size()));
        return std::string(rest) + (rest.ends_with('.') ? "\n" : ".\n");
    }

    /// The text of a line such as "// ------- lists" between two declarations.
    std::string sectionBefore(const Node* node, const Node* before) const
    {
        const auto& tokens = page->tree.source.tokens;
        const uint32_t end = tokens[node->firstToken].range.begin;
        const uint32_t begin = before != nullptr ? tokens[before->endToken - 1].range.end : 0;
        std::string section;
        for (const SourceRange range : page->tree.source.comments)
        {
            const std::string_view comment = page->file.text(range);
            if (range.begin >= begin && range.begin < end && comment.starts_with("// ----"))
            {
                const size_t start = comment.find_first_not_of("- ", 2);
                section = start == std::string_view::npos ? "" : std::string(comment.substr(start));
            }
        }
        while (!section.empty() && std::isspace(static_cast<unsigned char>(section.back())) != 0)
        {
            section.pop_back();
        }
        if (!section.empty())
        {
            section[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(section[0])));
        }
        return section;
    }

    /// How to use something, without its body and what everyone knows.
    std::string codeOf(const Node* node) const
    {
        const auto& tokens = page->tree.source.tokens;
        const Modifiers* modifiers = modifiersOf(node);
        uint32_t first = node->firstToken;
        if (modifiers != nullptr && modifiers->access != Access::File)
        { // Attributes are in front of it.
            first = modifiers->isFromBlock     ? modifiers->startToken
                : modifiers->access == Access::Public ? modifiers->accessToken + 1
                                                      : modifiers->accessToken;
        }
        uint32_t end = endOfHead(page->tree, node);
        if (const auto* global = as<GlobalDecl>(node); global != nullptr && global->type != nullptr)
        {
            end = global->name.token + 1; // Its value is in the text if it matters.
        }
        if (const auto* function = as<FunctionDecl>(node); function != nullptr && end > first && tokens[end - 1].kind == TokenKind::Arrow)
        {
            --end;
        }
        const uint32_t column = page->file.lineColumn(tokens[node->firstToken].range.begin).column - 1;
        return withoutIndentation(textOf(page->tree, first, end), column);
    }

    /// Whether the members of a type say what this one is. They do not need `public` in some.
    bool isShown(const Node* member) const
    {
        const auto* function = as<FunctionDecl>(member);
        return (function == nullptr || function->function != FunctionKind::Destructor) &&
            (member->kind == NodeKind::VariantDecl || owner->kind == NodeKind::InterfaceDecl || isPublic(member) ||
                (as<StructDecl>(owner) != nullptr && as<StructDecl>(owner)->structure == StructKind::Union));
    }

    std::string contents(const std::vector<const Node*>& items) const
    {
        if (items.size() < 3)
        {
            return {};
        }
        std::string text = "| Name | What it is |\n|---|---|\n";
        std::string_view last;
        for (const Node* item : items)
        {
            const std::string_view name = nameOf(item).text;
            if (name == last)
            {
                continue;
            }
            last = name;
            text += std::format("| [`{}`](#{}) | {} |\n", name, page->places.find(name)->second, inCell(firstSentence(documentationOf(item))));
        }
        return text + '\n';
    }

    std::string describe(const Node* node)
    {
        std::string code = codeOf(node);
        std::string members;
        if (hasMembers(node))
        {
            owner = node;
            std::vector<std::pair<std::string, std::string>> variants;
            const bool isSimple = std::ranges::all_of(membersOf(node), [&](const Node* member)
                { return member->kind != NodeKind::VariantDecl || documentationOf(member).find('\n') + 1 >= documentationOf(member).size(); });
            for (const Node* member : membersOf(node))
            {
                if (!isShown(member))
                {
                    continue;
                }
                const std::string about = documentationOf(member);
                if (member->kind == NodeKind::VariantDecl && isSimple)
                {
                    variants.emplace_back(codeOf(member) + ",", about.substr(0, about.find('\n')));
                    continue;
                }
                std::string shown = codeOf(member);
                if (member->kind == NodeKind::FieldDecl && shown.contains('\n'))
                {
                    shown = shown.substr(0, shown.find('\n')) + " ...";
                }
                members += shown.contains('\n') ? "- ```tempra declaration\n" + indented(shown, "  ") + "  ```\n" : std::format("- `{}`\n", shown);
                if (!about.empty())
                {
                    members += '\n' + indented(linked(about), "  ");
                }
                members += '\n';
            }
            if (!variants.empty())
            {
                code += "\n{\n" + linesWithComments(variants) + "}";
            }
        }
        std::string text = std::format("```tempra declaration\n{}\n```\n\n", code);
        if (const std::string about = documentationOf(node); !about.empty())
        {
            text += linked(about) + '\n';
        }
        owner = nullptr;
        return text + members;
    }

    /// Where a name in a comment leads.
    std::optional<std::string> targetOf(std::string_view name) const
    {
        const std::string_view first = name.substr(0, name.find('.'));
        const auto on = [&](const Page& other, std::string_view wanted) -> std::optional<std::string>
        {
            const auto found = other.places.find(wanted.substr(0, wanted.find('.')));
            if (found == other.places.end())
            {
                return std::nullopt;
            }
            return (&other == page ? "" : other.fileName()) + "#" + found->second;
        };
        for (const Page& other : pages)
        {
            const std::string_view whole = other.name;
            if (&other != page && name == whole)
            {
                return other.fileName();
            }
            const bool isNamed = first.size() < name.size() && whole.substr(whole.rfind('.') + 1) == first;
            if (const auto found = isNamed ? on(other, name.substr(first.size() + 1)) : std::nullopt)
            {
                return found;
            }
        }
        if (const auto here = on(*page, name))
        {
            return here;
        }
        for (const Page& other : pages)
        { // Only types, because functions often have the name of something else.
            if (std::isupper(static_cast<unsigned char>(first[0])) != 0)
            {
                if (const auto found = on(other, name))
                {
                    return found;
                }
            }
        }
        return std::nullopt;
    }

    /// Makes links out of the names in a comment.
    std::string linked(const std::string& text) const
    {
        std::string result;
        bool isCode = false;
        for (size_t i = 0; i < text.size();)
        {
            const size_t end = std::min(text.find('\n', i), text.size());
            const std::string line = text.substr(i, end - i);
            i = end + 1;
            const bool isFence = line.starts_with("```");
            if (isFence || isCode || line.starts_with("    "))
            {
                isCode = isCode != isFence;
                result += line + '\n';
                continue;
            }
            for (size_t at = 0; at < line.size();)
            {
                const size_t open = line.find('`', at);
                const size_t close = open == std::string::npos ? open : line.find('`', open + 1);
                if (close == std::string::npos)
                {
                    result += line.substr(at);
                    break;
                }
                const std::string name = line.substr(open + 1, close - open - 1);
                const bool isName =
                    !name.empty() && std::ranges::all_of(name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.'; });
                const bool isOwn = owner != nullptr && name == nameOf(owner).text;
                const std::optional<std::string> target = isName && !isOwn ? targetOf(name) : std::nullopt;
                result += line.substr(at, open - at) + (target ? std::format("[`{}`]({})", name, *target) : std::format("`{}`", name));
                at = close + 1;
            }
            result += '\n';
        }
        return result;
    }
};

/// "std.files" for "library/std/files.tempra" in the folder "library".
std::string nameFor(const fs::path& file, const fs::path& folder)
{
    std::string name = file.lexically_relative(folder).replace_extension().generic_string();
    std::ranges::replace(name, '/', '.');
    return name;
}

bool writeText(const fs::path& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary);
    return static_cast<bool>((file << text).flush()) || fail("cannot write '" + path.generic_string() + "'");
}

} // namespace

int writeDocs(const std::vector<std::string>& arguments)
{
    std::string output = "docs";
    std::vector<std::string> sources;
    for (size_t i = 0; i < arguments.size(); ++i)
    {
        if (arguments[i] == "-o" && i + 1 < arguments.size())
        {
            output = arguments[++i];
        }
        else if (arguments[i].starts_with("-"))
        {
            fail("unknown option '" + arguments[i] + "'", "write 'tempra docs [folder] [-o <folder>]'");
            return 2;
        }
        else
        {
            sources.push_back(arguments[i]);
        }
    }
    std::error_code ignored;
    if (sources.empty())
    {
        sources.push_back(fs::is_directory("source", ignored) ? "source" : ".");
    }
    std::deque<Page> pages;
    for (const std::string& source : sources)
    {
        std::vector<std::string> paths;
        const bool isFolder = fs::is_directory(source, ignored);
        if (isFolder)
        {
            addFiles(source, paths);
        }
        else
        {
            paths.push_back(source);
        }
        for (const std::string& path : paths)
        {
            std::string text;
            if (!readFile(path, text))
            {
                fail("cannot read '" + path + "'");
                return 1;
            }
            std::string name = isFolder ? nameFor(path, source) : fs::path(path).stem().string();
            Page& page = pages.emplace_back(std::move(name), path, std::move(text));
            Diagnostics diagnostics;
            parse(page.file, diagnostics, page.tree, ParseMode::File);
            if (diagnostics.hasErrors())
            {
                std::cerr << diagnostics.render(page.file, showsColors());
                return 1;
            }
            const bool isEmpty = std::ranges::none_of(page.tree.items, [](const Node* item) { return isPublic(item) && nameOf(item); });
            if (isEmpty)
            {
                pages.pop_back();
            }
        }
    }
    if (pages.empty())
    {
        fail("there is nothing to describe, because no declaration is public", "write 'public' before what others can use");
        return 1;
    }
    for (Page& page : pages)
    {
        Writer::findPlaces(page);
    }
    fs::create_directories(output, ignored);
    Writer writer(pages);
    std::string index = "# Modules\n";
    for (const std::string& source : sources)
    { // What somebody wants to say about all of them.
        if (std::string text; readFile((fs::path(source) / "README.md").string(), text))
        {
            std::erase(text, '\r');
            index = text;
        }
    }
    index += "\n| Module | What it is for |\n|---|---|\n";
    for (const Page& page : pages)
    {
        if (!writeText(fs::path(output) / page.fileName(), writer.write(page)))
        {
            return 1;
        }
        index += std::format("| [`{}`]({}) | {} |\n", page.name, page.fileName(), inCell(firstSentence(documentationOfFile(page.tree).text)));
    }
    return writeText(fs::path(output) / "README.md", index) ? 0 : 1;
}

} // namespace tempra
