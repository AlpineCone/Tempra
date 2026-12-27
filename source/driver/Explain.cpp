#include "driver/Explain.h"

#include "Library.h"
#include "driver/Options.h"

#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Process.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string_view>

namespace tempra
{

namespace
{

struct Section
{
    llvm::StringRef group; ///< Such as "Text".
    llvm::StringRef name;
    llvm::StringRef text;
};

std::vector<Section> readSections()
{
    std::vector<Section> sections;
    llvm::StringRef group;
    llvm::StringRef rest = ErrorsPage;
    bool isCode = false;
    while (!rest.empty())
    {
        const llvm::StringRef all = rest;
        llvm::StringRef line;
        std::tie(line, rest) = rest.split('\n');
        line = line.rtrim('\r');
        isCode ^= line.starts_with("```");
        if (isCode || !line.starts_with("##"))
        {
            if (!sections.empty() && !sections.back().name.empty())
            {
                // Everything up to the end of this line.
                llvm::StringRef& text = sections.back().text;
                text = llvm::StringRef(text.data(), static_cast<size_t>(rest.data() - text.data()));
            }
        }
        else if (line.consume_front("### "))
        {
            sections.push_back({group, line, rest.take_front(0)});
        }
        else
        {
            group = line.drop_front(3);
            sections.push_back({group, "", all.take_front(0)});
        }
    }
    std::erase_if(sections, [](const Section& section) { return section.name.empty(); });
    return sections;
}

/// Adds a paragraph in lines that are easy to read.
void addWrapped(std::string& out, llvm::StringRef text)
{
    constexpr size_t Width = 90;
    size_t column = 0;
    while (!text.empty())
    {
        const auto [word, others] = text.split(' ');
        if (column != 0 && column + 1 + word.size() > Width)
        {
            out += '\n';
            column = 0;
        }
        out += (column == 0 ? "" : " ") + word.str();
        column += word.size() + (column == 0 ? 0 : 1);
        text = others;
    }
    out += '\n';
}

/// Writes Markdown for a terminal: code moves to the right, and stands without the marks around it.
std::string shown(const Section& section, bool hasColors)
{
    const auto paint = [&](std::string_view color, llvm::StringRef text)
    { return hasColors ? std::format("\x1b[{}m{}\x1b[0m", color, std::string_view(text)) : text.str(); };
    std::string out = paint("1", section.name) + "\n\n";
    bool isCode = false;
    bool wasWrong = false; // The block of code before.
    llvm::StringRef rest = section.text.trim();
    while (!rest.empty())
    {
        llvm::StringRef line;
        std::tie(line, rest) = rest.split('\n');
        line = line.rtrim('\r');
        if (line.starts_with("```"))
        {
            isCode = !isCode;
            const bool isWrong = rest.take_front(rest.find("```")).contains("// Error");
            if (isCode && wasWrong && !isWrong)
            {
                out += "This is right:\n\n";
            }
            wasWrong = isCode ? isWrong : wasWrong;
            continue;
        }
        if (!isCode)
        {
            std::string text = line.str();
            std::ranges::replace(text, '`', '\''); // As in the messages.
            addWrapped(out, text);
            continue;
        }
        const size_t comment = line.find("// ");
        const llvm::StringRef code = line.take_front(comment);
        const llvm::StringRef said = line.drop_front(code.size());
        out += line.empty() ? "\n"
                            : "    " + code.str() + (said.empty() ? "" : paint(said.starts_with("// Error") ? "31" : "90", said)) + "\n";
    }
    return out;
}

/// The name that is closest to what someone typed. Empty if none is close.
std::string nearestTo(llvm::StringRef name, const std::vector<Section>& sections)
{
    llvm::StringRef nearest;
    unsigned distance = 6;
    for (const Section& each : sections)
    {
        const bool isPart = name.size() > 3 && each.name.contains(name);
        if (const unsigned found = isPart ? 1 : name.edit_distance(each.name, true, distance); found < distance)
        {
            nearest = each.name;
            distance = found;
        }
    }
    return nearest.str();
}

} // namespace

int explainError(const std::vector<std::string>& arguments)
{
    const std::vector<Section> sections = readSections();
    if (arguments.empty())
    {
        std::string out = "Write 'tempra explain <name>' for one of these:\n";
        llvm::StringRef group;
        for (const Section& each : sections)
        {
            if (group != each.group)
            {
                group = each.group;
                out += std::format("\n{}\n", std::string_view(group));
            }
            out += std::format("  {}\n", std::string_view(each.name));
        }
        std::fputs(out.c_str(), stdout);
        return 0;
    }
    if (arguments.size() > 1)
    {
        fail(
            "'tempra explain' takes one name", "write the name that stands in brackets behind the error, as in 'tempra explain immutable'");
        return 2;
    }
    const std::string name = llvm::StringRef(arguments[0]).trim("[]").lower();
    const auto found = std::ranges::find(sections, llvm::StringRef(name), &Section::name);
    if (found == sections.end())
    {
        const std::string nearest = nearestTo(name, sections);
        fail(std::format("there is no error with the name '{}'", arguments[0]),
            nearest.empty() ? "'tempra explain' lists all names"
                            : std::format("did you mean '{}'? 'tempra explain' lists all names", nearest));
        return 1;
    }
    const char* const isUnwanted = std::getenv("NO_COLOR");
    const bool hasColors = (isUnwanted == nullptr || *isUnwanted == '\0') && llvm::sys::Process::StandardOutHasColors();
    if (hasColors)
    {
        llvm::sys::Process::UseANSIEscapeCodes(true);
    }
    std::fputs(shown(*found, hasColors).c_str(), stdout);
    return 0;
}

} // namespace tempra
