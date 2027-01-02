#include "text/Diagnostics.h"

#include <algorithm>
#include <format>

namespace tempra
{

std::string sentence(std::string_view text)
{
    const size_t lineEnd = text.find('\n');
    std::string line(text.substr(0, lineEnd));
    if (line.empty())
    {
        return std::string(text);
    }
    const std::string_view word = std::string_view(line).substr(0, line.find(' '));
    if (word.find_first_of("./\\:_") == std::string_view::npos && line[0] >= 'a' && line[0] <= 'z')
    {
        line[0] = static_cast<char>(line[0] - 'a' + 'A');
    }
    const bool hasMore = lineEnd != std::string_view::npos && lineEnd + 1 < text.size();
    if (std::string_view(".!?:").find(line.back()) == std::string_view::npos)
    {
        line += hasMore ? ':' : '.';
    }
    return lineEnd == std::string_view::npos ? line : line + std::string(text.substr(lineEnd));
}

Report Diagnostics::error(SourceRange range, std::string message, std::string hint)
{
    // Code may be looked at more than once.
    if (std::ranges::any_of(items, [&](const Diagnostic& item) { return item.range.begin == range.begin && item.message == message; }))
    {
        return Report();
    }
    if (++errorCount > maxErrors)
    {
        return Report();
    }
    items.push_back({Severity::Error, range, std::move(message), std::move(hint), {}, {}, {}, false});
    return Report(&items.back());
}

bool Diagnostics::hasErrorAt(SourceRange range) const
{
    return std::ranges::any_of(
        items, [&](const Diagnostic& item) { return item.severity == Severity::Error && item.range.begin == range.begin; });
}

Report Diagnostics::warning(SourceRange range, std::string message, std::string hint)
{
    if (items.size() >= maxErrors)
    {
        return Report();
    }
    items.push_back({Severity::Warning, range, std::move(message), std::move(hint), {}, {}, {}, false});
    return Report(&items.back());
}

namespace
{

/// Writes a problem with the code around it.
class Renderer
{
public:
    Renderer(std::string& out, bool hasColors) : out(out), hasColors(hasColors) {}

    void write(const Diagnostic& item, const SourceFile& file)
    {
        const bool isError = item.severity == Severity::Error;
        const char* const color = isError ? Red : Yellow;
        writePlace(file, item.range);
        paint(color, isError ? "error: " : "warning: ");
        paint(Bold, item.shownMessage());
        if (!item.topic.empty())
        {
            paint(Gray, std::format(" [{}]", item.topic));
        }
        out += '\n';

        // Everything in this file is one excerpt, and each other file has its own.
        std::vector<Mark> marks{{item.range, "", color, '^'}};
        for (const DiagnosticLabel& label : item.labels)
        {
            if (label.file == nullptr || label.file == &file)
            {
                marks.push_back({label.range, sentence(label.text), Blue, '-'});
            }
        }
        const int width = writeExcerpt(file, std::move(marks));
        writeAdvice(width, "note", item.note);
        writeAdvice(width, "help", item.hint);
        for (const DiagnosticLabel& label : item.labels)
        {
            if (label.file != nullptr && label.file != &file)
            {
                writePlace(*label.file, label.range);
                paint(Blue, "note: ");
                out += sentence(label.text) + '\n';
                writeExcerpt(*label.file, {{label.range, "", Blue, '-'}});
            }
        }
    }

private:
    static constexpr const char* Bold = "\x1b[1m";
    static constexpr const char* Red = "\x1b[1;31m";
    static constexpr const char* Yellow = "\x1b[1;33m";
    static constexpr const char* Blue = "\x1b[1;34m";
    static constexpr const char* Green = "\x1b[1;32m";
    static constexpr const char* Gray = "\x1b[90m";

    struct Mark
    {
        SourceRange range;
        std::string text;
        const char* color;
        char sign;
        LineColumn place{};
    };

    std::string& out;
    bool hasColors;

    void paint(const char* color, std::string_view text)
    {
        if (hasColors)
        {
            out += std::format("{}{}\x1b[0m", color, text);
        }
        else
        {
            out += text;
        }
    }

    void writePlace(const SourceFile& file, SourceRange range)
    {
        const LineColumn place = file.lineColumn(range.begin);
        paint(Bold, std::format("{}:{}:{}:", file.path(), place.line, place.column));
        out += ' ';
    }

    /// Lines with marks below them. Returns how wide their numbers are.
    int writeExcerpt(const SourceFile& file, std::vector<Mark> marks)
    {
        uint32_t last = 0;
        for (Mark& mark : marks)
        {
            mark.place = file.lineColumn(mark.range.begin);
            last = std::max(last, mark.place.line);
        }
        // The first one is what it is about, and stays in front of others in its line.
        std::ranges::stable_sort(marks, {}, [](const Mark& mark) { return mark.place.line; });
        const int width = static_cast<int>(std::to_string(last).size());
        uint32_t shown = 0;
        for (const Mark& mark : marks)
        {
            const std::string_view line = file.lineText(mark.place.line);
            if (mark.place.line != shown)
            {
                if (shown != 0 && mark.place.line > shown + 2)
                {
                    paint(Gray, std::format("  {:>{}}", "...", width));
                    out += '\n';
                }
                else if (shown != 0 && mark.place.line == shown + 2)
                {
                    writeLine(width, shown + 1, file.lineText(shown + 1));
                }
                writeLine(width, mark.place.line, line);
                shown = mark.place.line;
            }
            paint(Gray, std::format("  {:{}} |", "", width));
            out += ' ';
            // Repeat tabs so that the marker lines up whatever the tab width is.
            const size_t indent = std::min<size_t>(mark.place.column - 1, line.size());
            for (size_t i = 0; i < indent; ++i)
            {
                if (line[i] == '\t')
                {
                    out += '\t';
                }
                else if (isStart(line[i]))
                {
                    out += ' ';
                }
            }
            const std::string_view marked = line.substr(indent, mark.range.end - mark.range.begin);
            const auto length = static_cast<size_t>(std::ranges::count_if(marked, isStart));
            paint(mark.color, std::string(std::max<size_t>(length, 1), mark.sign) + (mark.text.empty() ? "" : " " + mark.text));
            out += '\n';
        }
        return width;
    }

    void writeLine(int width, uint32_t number, std::string_view line)
    {
        paint(Gray, std::format("  {:>{}} |", number, width));
        out += std::format(" {}\n", line);
    }

    void writeAdvice(int width, std::string_view kind, std::string_view text)
    {
        if (!text.empty())
        {
            out += std::format("  {:{}} = ", "", width);
            paint(kind == "help" ? Green : Blue, std::format("{}:", kind));
            out += std::format(" {}\n", sentence(text));
        }
    }

    /// Whether a character begins with this byte of UTF-8.
    static bool isStart(char byte) { return (static_cast<unsigned char>(byte) & 0xC0) != 0x80; }
};

} // namespace

std::string Diagnostics::render(const SourceFile& file, bool hasColors) const
{
    std::vector<const Diagnostic*> sorted;
    for (const Diagnostic& item : items)
    {
        sorted.push_back(&item);
    }
    std::ranges::stable_sort(sorted, {}, [](const Diagnostic* item) { return item->range.begin; });

    std::string out;
    Renderer renderer(out, hasColors);
    for (const Diagnostic* item : sorted)
    {
        renderer.write(*item, file);
    }
    if (errorCount > maxErrors)
    {
        out += std::format("{}: {} more errors are not shown.\n", file.path(), errorCount - maxErrors);
    }
    return out;
}

} // namespace tempra
