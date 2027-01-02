#include "semantic/Checker.h"
#include "semantic/LibraryFiles.h"

#include <llvm/ADT/StringExtras.h>
#include <llvm/ADT/StringRef.h>

#include <algorithm>

namespace tempra
{

namespace
{

/// What other languages call something, and its name here.
struct Elsewhere
{
    std::string_view theirs;
    std::string_view ours;
};

constexpr Elsewhere OtherTypes[] = {
    {"int", "int32"},
    {"long", "int64"},
    {"short", "int16"},
    {"char", "char8"},
    {"float", "float32"},
    {"double", "float64"},
    {"decimal", "float64"},
    {"uint", "uint32"},
    {"ulong", "uint64"},
    {"ushort", "uint16"},
    {"size_t", "usize"},
    {"ptrdiff_t", "isize"},
    {"byte", "uint8"},
    {"sbyte", "int8"},
    {"unsigned", "uint32"},
    {"signed", "int32"},
    {"int8_t", "int8"},
    {"int16_t", "int16"},
    {"int32_t", "int32"},
    {"int64_t", "int64"},
    {"uint8_t", "uint8"},
    {"uint16_t", "uint16"},
    {"uint32_t", "uint32"},
    {"uint64_t", "uint64"},
    {"i8", "int8"},
    {"i16", "int16"},
    {"i32", "int32"},
    {"i64", "int64"},
    {"i128", "int128"},
    {"u8", "uint8"},
    {"u16", "uint16"},
    {"u32", "uint32"},
    {"u64", "uint64"},
    {"u128", "uint128"},
    {"f32", "float32"},
    {"f64", "float64"},
    {"Int", "int32"},
    {"boolean", "bool"},
    {"Boolean", "bool"},
    {"Bool", "bool"},
    {"String", "string"},
    {"text", "string"},
    {"string_view", "str"},
    {"Vec", "List"},
    {"ArrayList", "List"},
    {"list", "List"},
    {"Dictionary", "Map"},
    {"HashMap", "Map"},
    {"dict", "Map"},
    {"map", "Map"},
    {"HashSet", "Set"},
    {"set", "Set"},
    {"let", "val"},
    {"const", "val"},
    {"auto", "val"},
};

constexpr Elsewhere OtherMembers[] = {
    {"append", "add"},
    {"push", "add"},
    {"push_back", "add"},
    {"pushBack", "add"},
    {"emplace_back", "add"},
    {"Add", "add"},
    {"put", "set"},
    {"pop", "removeLast"},
    {"pop_back", "removeLast"},
    {"size", "length"},
    {"size", "count"},
    {"len", "length"},
    {"len", "count"},
    {"count", "length"},
    {"Count", "length"},
    {"Count", "count"},
    {"Length", "length"},
    {"length", "count"},
    {"empty", "isEmpty"},
    {"has", "contains"},
    {"includes", "contains"},
    {"containsKey", "contains"},
    {"ContainsKey", "contains"},
    {"indexOf", "find"},
    {"IndexOf", "find"},
    {"erase", "remove"},
    {"delete", "remove"},
    {"strip", "trim"},
    {"Trim", "trim"},
    {"println", "printLine"},
    {"print_line", "printLine"},
    {"writeLine", "printLine"},
    {"WriteLine", "printLine"},
    {"Write", "print"},
    {"log", "printLine"},
    {"readline", "readLine"},
    {"ReadLine", "readLine"},
    {"input", "readLine"},
};

/// What to write for names that are not there, but that beginners expect.
constexpr Elsewhere OtherNames[] = {
    {"nullptr", "write 'null'"},
    {"None", "write 'null'"},
    {"nil", "write 'null'"},
    {"NULL", "write 'null'"},
    {"undefined", "write 'null'"},
    {"True", "write 'true'"},
    {"False", "write 'false'"},
    {"self", "write 'this'"},
    {"super", "write 'base'"},
    {"print", "write 'console.print(...)' or 'console.printLine(...)', with 'import std.console;' at the start of the file"},
    {"println", "write 'console.printLine(...)', with 'import std.console;' at the start of the file"},
    {"printf", "write 'console.print(...)', with 'import std.console;' at the start of the file"},
    {"puts", "write 'console.printLine(...)', with 'import std.console;' at the start of the file"},
    {"cout", "write 'console.printLine(...)', with 'import std.console;' at the start of the file"},
    {"input", "write 'console.readLine()', with 'import std.console;' at the start of the file"},
    {"sizeof", "write 'sizeOf<int32>()'"},
    {"static_cast", "write 'cast<int32>(value)'"},
    {"reinterpret_cast", "write 'bitCast<int32>(value)'"},
    {"assert", "write 'if (!condition) { panic(\"...\"); }', or 'expect(condition)' in a test"},
    {"move", "leave it out. A value moves by itself when it gets a new owner"},
    {"malloc", "write 'new', as in 'new [0; count]' for an array"},
    {"free", "leave it out. A value is released by itself when its owner ends"},
    {"abs", "write 'value.abs()', with 'import std.math;' at the start of the file"},
    {"sqrt", "write 'value.sqrt()', with 'import std.math;' at the start of the file"},
    {"len", "write 'value.length'"},
    {"exit", "return from 'main', which can have an 'int32' as its result"},
};

/// Whether two names differ only by letters in the other case or by '_'.
bool isSameWord(std::string_view a, std::string_view b)
{
    const auto plain = [](std::string_view name)
    {
        std::string result;
        for (const char c : name)
        {
            if (c != '_')
            {
                result += llvm::toLower(c);
            }
        }
        return result;
    };
    return plain(a) == plain(b);
}

/// Whether two letters next to each other are the wrong way round, as in "lenght".
bool isSwapped(std::string_view a, std::string_view b)
{
    const auto [left, right] = std::ranges::mismatch(a, b);
    return a.size() == b.size() && a.end() - left > 1 && left[0] == right[1] && left[1] == right[0] &&
        std::equal(left + 2, a.end(), right + 2);
}

} // namespace

std::string Checker::nearestOf(std::string_view name, const std::set<std::string_view>& names)
{
    std::string_view nearest;
    // Short names are all alike, so a wrong letter in one of them says nothing.
    unsigned distance = name.size() < 3 ? 0 : static_cast<unsigned>(name.size()) / 4 + 2;
    for (const std::string_view each : names)
    {
        if (each == name || each.empty() || !(llvm::isAlpha(each[0]) || each[0] == '_'))
        {
            continue;
        }
        if (isSameWord(each, name) || (name.size() > 2 && isSwapped(each, name)))
        {
            return std::string(each);
        }
        // Two letters that are the same by chance are no reason to name something.
        const unsigned found = distance > 1 ? llvm::StringRef(name).edit_distance(each, true, distance) : distance;
        if (found < distance && found * 2 < each.size())
        {
            nearest = each;
            distance = found;
        }
    }
    return std::string(nearest);
}

std::string Checker::meantName(std::string_view name)
{
    std::set<std::string_view> names;
    for (const Local* local : body.locals)
    {
        names.insert(local->name);
    }
    for (const auto& [each, symbol] : symbols())
    {
        names.insert(each);
    }
    for (const auto& [each, symbol] : symbolsOf[&set.core])
    {
        if (symbol.access == Access::Public)
        {
            names.insert(each);
        }
    }
    if (currentType != nullptr)
    {
        addMembers(currentType->type, names);
    }
    // A name of this program comes before what other languages have.
    const std::string nearest = nearestOf(name, names);
    if (!nearest.empty() && isSameWord(nearest, name))
    {
        return std::format("did you mean '{}'?", nearest);
    }
    for (const Elsewhere& each : OtherNames)
    {
        if (each.theirs == name)
        {
            return std::string(each.ours);
        }
    }
    if (const std::string source = libraryModuleNamed(name); !source.empty())
    {
        return std::format("write 'import {};' at the start of the file", source);
    }
    return nearest.empty() ? "check the spelling, or declare it first" : std::format("did you mean '{}'?", nearest);
}

void Checker::addMembers(const Type* type, std::set<std::string_view>& names)
{
    if (type == nullptr)
    {
        return;
    }
    if (type->is(TypeKind::Struct))
    {
        for (const Field& field : type->structure->fields)
        {
            names.insert(field.name);
        }
    }
    for (const TypeInfo* info = infoOf(type); info != nullptr;)
    {
        for (const auto& [name, methods] : info->methods)
        {
            names.insert(name);
        }
        info = info->type != nullptr && info->type->is(TypeKind::Struct) ? info->type->structure->base : nullptr;
    }
    if (type->isRow() || type->is(TypeKind::Slice))
    {
        names.insert("length");
    }
    if (type->is(TypeKind::Slice))
    {
        names.insert({"isEmpty", "pointer"});
    }
}

std::string Checker::meantMember(const Type* type, std::string_view name)
{
    std::set<std::string_view> names;
    addMembers(type, names);
    for (const auto& [each, functions] : extensions)
    {
        if (!methodsOf(type, each).empty())
        {
            names.insert(each);
        }
    }
    return meantOf(name, names);
}

std::string Checker::meantOf(std::string_view name, const std::set<std::string_view>& names)
{
    for (const Elsewhere& each : OtherMembers)
    {
        if (each.theirs == name && names.contains(each.ours))
        {
            return std::format("write '{}'", each.ours);
        }
    }
    const std::string nearest = nearestOf(name, names);
    return nearest.empty() ? "" : std::format("did you mean '{}'?", nearest);
}

std::string Checker::meantField(const Type* type, std::string_view name)
{
    std::set<std::string_view> names;
    std::string all;
    for (const Field& field : type->structure->fields)
    {
        names.insert(field.name);
        all += std::format("{}'{}'", all.empty() ? "" : ", ", field.name);
    }
    const std::string meant = meantOf(name, names);
    return !meant.empty()                    ? meant
        : all.empty()                        ? "it has no fields"
        : type->structure->fields.size() > 8 ? ""
                                             : std::format("its fields are {}", all);
}

std::string Checker::meantVariant(const EnumInfo& info, std::string_view name)
{
    std::set<std::string_view> names;
    std::string all;
    for (const Variant& variant : info.variants)
    {
        names.insert(variant.name);
        all += std::format("{}'{}'", all.empty() ? "" : ", ", variant.name);
    }
    const std::string meant = nearestOf(name, names);
    return !meant.empty()          ? std::format("did you mean '{}'?", meant)
        : info.variants.size() > 8 ? ""
                                   : std::format("its values are {}", all);
}

std::string Checker::suggestType(std::string_view name)
{
    std::set<std::string_view> names;
    const auto addTypes = [&](const Symbols& all, bool isOther)
    {
        for (const auto& [each, symbol] : all)
        {
            const bool isType = symbol.type != nullptr || symbol.generic != nullptr || symbol.alias != nullptr;
            if (isType && (!isOther || symbol.access == Access::Public))
            {
                names.insert(each);
            }
        }
    };
    addTypes(symbols(), false);
    addTypes(symbolsOf[&set.core], true);
    if (const auto* const found = std::ranges::find(OtherTypes, name, &Elsewhere::theirs); found != std::end(OtherTypes))
    {
        return found->ours == "val" ? "write 'val' to let the compiler find the type, or 'var' if the variable changes"
                                    : std::format("write '{}'", found->ours);
    }
    for (const std::string_view each : {"int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64",
             "usize", "isize", "bool", "char8", "char32", "str", "void"})
    {
        names.insert(each);
    }
    const std::string nearest = nearestOf(name, names);
    return nearest.empty() ? "check the spelling, or import the module that declares it" : std::format("did you mean '{}'?", nearest);
}

void Checker::noteUse(const void* made, SourceRange range)
{
    const FirstUse* const outer = currentUse();
    if (outer != nullptr)
    {
        firstUses.try_emplace(made, *outer); // Generic code that uses other generic code.
    }
    else if (instanceName().empty() && !isOfLibrary(*module))
    {
        firstUses.try_emplace(made, FirstUse{module, range});
    }
}

const Checker::FirstUse* Checker::currentUse() const
{
    if (body.function != nullptr)
    {
        if (const auto found = firstUses.find(body.function); found != firstUses.end())
        {
            return &found->second;
        }
    }
    const auto found = currentType != nullptr ? firstUses.find(currentType->type) : firstUses.end();
    return found != firstUses.end() ? &found->second : nullptr;
}

std::string Checker::shown(SourceRange range) const
{
    const std::string_view text = module->file->text(range);
    return text.empty() || text.size() > 40 || text.contains('\n') ? "..." : std::string(text);
}

Report Checker::pointTo(Report report, const Module* where, SourceRange range, std::string text)
{
    // Nobody can change the files of the library or of a header, so only those of the program are shown.
    if (where != nullptr && where != &set.core && where->file != nullptr && !where->isLibrary && !where->isHeader &&
        range.end > range.begin)
    {
        report.at(range, std::move(text), where == module ? nullptr : where->file.get());
    }
    return report;
}

Report Checker::pointTo(Report report, const Function& function, std::string text)
{
    if (function.declaration == nullptr || function.module == nullptr || !function.declaration->name)
    {
        return report;
    }
    return pointTo(report, function.module, function.module->tree.source.tokens[function.declaration->name.token].range, std::move(text));
}

} // namespace tempra
