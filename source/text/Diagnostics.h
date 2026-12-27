#pragma once

#include "text/SourceFile.h"

#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tempra
{

enum class Severity
{
    Error,
    Warning
};

/// What the compiler has to say besides errors.
enum class WarningLevel
{
    None,
    Usual, ///< Imports and variables that nothing uses.
    All ///< Also parameters, and what is private to a file.
};

/// Another place in the code that has to do with a problem.
struct DiagnosticLabel
{
    const SourceFile* file = nullptr; ///< Null for the file of the problem.
    SourceRange range;
    std::string text; ///< Such as "the value is moved here".
};

struct Diagnostic
{
    Severity severity = Severity::Error;
    SourceRange range;
    std::string message;
    /// How to fix it, when the compiler can tell. May be empty.
    std::string hint;
    /// The rule behind it. May be empty.
    std::string note;
    std::vector<DiagnosticLabel> labels;
    /// The section of `docs/errors.md` about it, which `tempra explain` shows. May be empty.
    std::string_view topic;
};

/// Adds to a problem that was just reported. Does nothing if that is not shown.
class Report
{
public:
    explicit Report(Diagnostic* problem = nullptr) : problem(problem) {}

    /// How to fix it.
    template <typename... Parts>
    Report& help(std::format_string<Parts...> text, Parts&&... parts)
    {
        return addTo(&Diagnostic::hint, std::format(text, std::forward<Parts>(parts)...));
    }

    Report& helpText(std::string text) { return addTo(&Diagnostic::hint, std::move(text)); }

    /// The rule behind it.
    template <typename... Parts>
    Report& note(std::format_string<Parts...> text, Parts&&... parts)
    {
        return addTo(&Diagnostic::note, std::format(text, std::forward<Parts>(parts)...));
    }

    /// Another place that has to do with it.
    Report& at(SourceRange range, std::string text, const SourceFile* file = nullptr)
    {
        if (problem != nullptr)
        {
            problem->labels.push_back({file, range, std::move(text)});
        }
        return *this;
    }

    /// The section of `docs/errors.md` about it. It has to be a literal.
    Report& explain(const char* topic)
    {
        if (problem != nullptr)
        {
            problem->topic = topic;
        }
        return *this;
    }

private:
    Diagnostic* problem;

    Report& addTo(std::string Diagnostic::* part, std::string text)
    {
        if (problem != nullptr && !text.empty())
        {
            std::string& all = problem->*part;
            all += (all.empty() ? "" : "; ") + text;
        }
        return *this;
    }
};

/// Collects the problems found in one file.
class Diagnostics
{
public:
    /// What is returned is only for adding to the problem at once.
    Report error(SourceRange range, std::string message, std::string hint = {});
    /// Whether an error at the same place was reported.
    bool hasErrorAt(SourceRange range) const;
    Report warning(SourceRange range, std::string message, std::string hint = {});

    bool hasErrors() const { return errorCount != 0; }

    size_t count() const { return errorCount; }

    const std::vector<Diagnostic>& all() const { return items; }

    /// Diagnostics in source order, each with its lines of code and a marker. With `hasColors`,
    /// for a terminal.
    std::string render(const SourceFile& file, bool hasColors = false) const;

    /// More errors than this help nobody, and limit the work on hostile input.
    static constexpr size_t maxErrors = 200;

private:
    std::vector<Diagnostic> items;
    size_t errorCount = 0;
};

} // namespace tempra
