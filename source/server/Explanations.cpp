#include "server/Answers.h"

#include "semantic/Layout.h"
#include "server/Keywords.h"
#include "syntax/Comments.h"
#include "syntax/Declarations.h"
#include "syntax/Walk.h"
#include "text/CommentText.h"

#include <llvm/ADT/StringExtras.h>

#include <algorithm>
#include <format>
#include <set>

// What an editor shows when the mouse rests on a name.

namespace tempra
{

namespace json = llvm::json;

namespace
{

constexpr std::pair<std::string_view, std::string_view> BuiltinFunctions[] = {
    {"cast", "To cast<To>(value)\n\nConverts a number, a character or an enum. Stops the program if the value does not fit."},
    {"truncate", "To truncate<To>(value)\n\nConverts an integer, and keeps only the bits that fit."},
    {"bitCast", "To bitCast<To>(value)\n\nThe same bytes as another type of the same size. This is unsafe for some types."},
    {"sizeOf", "usize sizeOf<T>()\n\nHow many bytes a value takes."},
    {"alignOf", "usize alignOf<T>()\n\nWhat the address of a value is a multiple of."},
    {"typeInfo", "TypeInfo typeInfo<T>()\n\nDescribes a type while the program is compiled."},
    {"typeName", "string typeName<T>()\n\nThe name of a type, as it is written in code."},
    {"embed", "[]uint8 embed(path)\n\nThe bytes of a file, which become a part of the program."},
    {"compileError", "never compileError(message)\n\nStops the compiler with this message where it is called."},
    {"uninitialized", "T uninitialized<T>()\n\nA value of any bytes, which must be written before it is read. This is unsafe."},
    {"offset", "raw *T offset(pointer, count)\n\nThe address so many values further. This is unsafe."},
    {"sliceFrom", "[]T sliceFrom(pointer, length)\n\nA slice of what begins at an address. This is unsafe."},
    {"volatileRead", "T volatileRead(pointer)\n\nReads exactly once, for hardware. This is unsafe."},
    {"volatileWrite", "void volatileWrite(pointer, value)\n\nWrites exactly once, for hardware. This is unsafe."},
    {"moveOut", "T moveOut(pointer)\n\nTakes the value out of the memory at a raw pointer, which is empty after that. This is unsafe."},
    {"moveInto", "void moveInto(pointer, own value)\n\nPuts a value into the empty memory at a raw pointer. This is unsafe."},
    {"destroy", "void destroy(pointer)\n\nEnds the value at a raw pointer with its destructor. This is unsafe."},
    {"hashOf", "uint64 hashOf(value)\n\nA number for a value, which is the same for equal values."},
    {"panic", "never panic(message)\n\nStops the program with this message and the place of the call."},
    {"expect", "void expect(condition)\n\nMakes a test fail if the condition is false, and shows both sides of a comparison."},
};

std::string_view aboutBuiltin(std::string_view name)
{
    const auto found = std::ranges::find(BuiltinFunctions, name, &std::pair<std::string_view, std::string_view>::first);
    return found != std::end(BuiltinFunctions) ? found->second : std::string_view();
}

std::string inFence(std::string_view text, std::string_view language)
{
    return std::format("```{}\n{}\n```", language, text);
}

/// 1234567 as "1,234,567".
std::string withCommas(std::string digits)
{
    for (size_t i = digits.size(); i > 3 + (digits[0] == '-' ? 1 : 0);)
    {
        i -= 3;
        digits.insert(i, ",");
    }
    return digits;
}

std::string aboutBuiltinType(const Type* type)
{
    switch (type->kind)
    {
    case TypeKind::Integer:
    {
        const auto limit = [&](bool isLargest)
        {
            const llvm::APSInt value =
                isLargest ? llvm::APSInt::getMaxValue(type->bits, !type->isSigned) : llvm::APSInt::getMinValue(type->bits, !type->isSigned);
            return withCommas(llvm::toString(value, 10));
        };
        return std::format("A whole number from {} to {}.{}", limit(false), limit(true),
            type->isPointerSized ? " As wide as an address, so it can count everything that fits into memory." : "");
    }
    case TypeKind::Float:
        return std::format("A number with a fraction, which keeps about {} digits.",
            type->bits == 16       ? 3
                : type->bits == 32 ? 7
                : type->bits == 64 ? 16
                                   : 34);
    case TypeKind::Bool: return "`true` or `false`.";
    case TypeKind::Character:
        return type->bits == 8 ? "One byte of a text in UTF-8. Letters outside of English take several."
            : type->bits == 16 ? "One unit of a text in UTF-16, as Windows uses it."
                               : "One character of Unicode.";
    case TypeKind::Slice: return "The address of a text in UTF-8, and its length in bytes. The same as `[]char8`.";
    case TypeKind::Void: return "No value.";
    case TypeKind::Never: return "Of what never comes back, such as a function that ends the program.";
    default: return "";
    }
}

bool isLink(const Definition* definition)
{
    if (definition == nullptr)
    {
        return false;
    }
    switch (definition->kind)
    {
    case NameKind::Module:
    case NameKind::Type:
    case NameKind::Function:
    case NameKind::Method:
    case NameKind::Global:
    case NameKind::Variant:
    case NameKind::Builtin: return true;
    default: return false;
    }
}

bool isNameCharacter(char c)
{
    return llvm::isAlnum(c) || c == '_';
}

/// What the declaration with this name says it is. Null if the checker never saw it.
const Definition* definitionOf(const View& view, const Module* module, const Node* node)
{
    const Name name = node != nullptr ? nameOf(node) : Name();
    if (!name || module == nullptr || module->file == nullptr)
    {
        return nullptr;
    }
    const uint32_t place = module->tree.source.tokens[name.token].range.begin;
    const NameUse* use = view.index.find(module, place);
    return use != nullptr && use->range.begin == place ? use->definition : nullptr;
}

const Definition* memberNamed(const View& view, const Module* module, const Node* owner, std::string_view name)
{
    for (const Node* member : owner != nullptr ? membersOf(owner) : List<Node*>())
    {
        if (nameOf(member).text == name)
        {
            return definitionOf(view, module, member);
        }
    }
    return nullptr;
}

const Definition* itemNamed(const View& view, const Module* module, std::string_view name)
{
    for (const Node* item : module->tree.items)
    {
        if (const auto* block = as<ExternBlock>(item))
        {
            for (const Node* member : block->members)
            {
                if (nameOf(member).text == name)
                {
                    return definitionOf(view, module, member);
                }
            }
        }
        else if (nameOf(item).text == name)
        {
            return definitionOf(view, module, item);
        }
    }
    return nullptr;
}

/// The type around a method or a field, or the type itself.
const Node* ownerOf(const Module& module, const Node* node)
{
    for (const Node* item : module.tree.items)
    {
        if (item == node || std::ranges::contains(membersOf(item), node))
        {
            return item;
        }
    }
    return nullptr;
}

/// What a name in the documentation of something means there, such as `File.close`.
std::optional<Definition> meaningOf(const View& view, const Module* module, const Node* owner, std::string_view path)
{
    const std::string_view first = path.substr(0, path.find('.'));
    const std::string_view rest = first.size() < path.size() ? path.substr(first.size() + 1) : std::string_view();
    const Definition* found = memberNamed(view, module, owner, first);
    found = found != nullptr ? found : itemNamed(view, module, first);
    if (found == nullptr)
    { // What needs no import.
        const Definition* core = itemNamed(view, &view.analysis.set.core, first);
        found = core != nullptr && core->kind == NameKind::Type ? core : nullptr;
    }
    const Module* imported = nullptr;
    if (found == nullptr)
    {
        for (const auto& [node, target] : module->imports)
        {
            const auto* import = as<ImportDecl>(node);
            if (import != nullptr && target != nullptr && std::ranges::contains(import->names, first, &Name::text))
            { // `import std.threads { Locked };`
                return meaningOf(view, target, nullptr, path);
            }
            if (import == nullptr || target == nullptr || !import->names.empty() || (import->alias ? import->alias.text : import->path.back().text) != first)
            {
                continue;
            }
            imported = target;
        }
    }
    if (imported != nullptr)
    {
        if (rest.empty())
        {
            return Definition{.kind = NameKind::Module, .name = std::string(first), .target = imported};
        }
        return meaningOf(view, imported, nullptr, rest);
    }
    if (found == nullptr)
    {
        if (const Type* type = view.analysis.program.types.find(first); type != nullptr && rest.empty())
        {
            return Definition{.kind = NameKind::Type, .name = std::string(first), .type = type};
        }
        if (!aboutBuiltin(first).empty() && rest.empty())
        {
            return Definition{.kind = NameKind::Builtin, .name = std::string(first)};
        }
        return std::nullopt;
    }
    if (rest.empty())
    {
        return *found;
    }
    const Node* inside =
        found->module != nullptr && found->module->file != nullptr ? findDeclaration(found->module->tree, found->range.begin) : nullptr;
    const Definition* member = memberNamed(view, found->module, inside, rest);
    return member != nullptr ? std::optional(*member) : std::nullopt;
}

/// A type from C, as a link needs it.
std::optional<Definition> inHeaders(const View& view, std::string_view name)
{
    if (view.analysis.headers == nullptr)
    {
        return std::nullopt;
    }
    for (const Module& header : view.analysis.set.headers)
    {
        if (view.analysis.headers->describe(header, name))
        {
            return Definition{.kind = NameKind::Global, .name = std::string(name), .module = &header};
        }
    }
    return std::nullopt;
}

} // namespace

/// The types that a type is made of.
static void addTypes(const View& view, const Type* type, std::map<std::string, Definition>& links, int depth = 0)
{
    if (type == nullptr || depth > 8)
    {
        return;
    }
    addTypes(view, type->element, links, depth + 1);
    addTypes(view, type->failure, links, depth + 1);
    for (const Type* parameter : type->parameters)
    {
        addTypes(view, parameter, links, depth + 1);
    }
    const TypeInfo* info = type->is(TypeKind::Struct) ? type->structure : type->is(TypeKind::Enum) ? type->enumeration : type->info;
    if (info == nullptr || type->is(TypeKind::Parameter))
    {
        return;
    }
    for (const GenericArgument& argument : info->arguments)
    {
        addTypes(view, argument.type, links, depth + 1);
    }
    if (type->is(TypeKind::Struct) && type->structure->isForeign)
    {
        if (const auto known = inHeaders(view, type->name))
        {
            links.try_emplace(known->name, *known);
        }
    }
    else if (const Definition* definition = definitionOf(view, info->module, info->origin))
    {
        links.try_emplace(definition->name, *definition);
    }
}

/// Size and alignment of a type. Nothing for what has none, or where an error left a gap.
static std::optional<Layout> layoutOf(const View& view, const Type* type)
{
    const std::function<bool(const Type*)> isKnown = [&](const Type* part) -> bool
    {
        const auto areKnown = [&](const auto& parts) { return std::ranges::all_of(parts, isKnown); };
        switch (part->kind)
        {
        case TypeKind::Error:
        case TypeKind::Void:
        case TypeKind::Never:
        case TypeKind::Interface:
        case TypeKind::Parameter:
        case TypeKind::Type: return false;
        case TypeKind::Array: return part->length < UnknownLength && isKnown(part->element);
        case TypeKind::Vector:
        case TypeKind::Optional: return isKnown(part->element);
        case TypeKind::Result: return (part->element->is(TypeKind::Void) || isKnown(part->element)) && isKnown(part->failure);
        case TypeKind::Struct:
        {
            const StructInfo& info = *part->structure;
            return info.isPlaced ||
                (info.state == State::Done && !info.isOpaque && !info.isAbstract &&
                    std::ranges::all_of(info.fields, [&](const Field& field) { return field.type != nullptr && isKnown(field.type); }) &&
                    (info.base == nullptr || isKnown(info.base->type)));
        }
        case TypeKind::Enum:
            return part->enumeration->state == State::Done && part->enumeration->tag != nullptr && !part->enumeration->isAbstract &&
                std::ranges::all_of(part->enumeration->variants, [&](const Variant& variant) { return areKnown(variant.payload); });
        default: return true;
        }
    };
    return isKnown(type) ? std::optional(Layouts(view.analysis.program.types).of(type)) : std::nullopt;
}

std::string Answers::codeOf(const View& view, const Definition& definition, Explanation& explanation)
{
    const Module* const module = definition.module;
    const std::string type = definition.type != nullptr ? toString(definition.type) : "";
    switch (definition.kind)
    {
    case NameKind::Module:
        return definition.target == nullptr ? "import " + definition.name
            : definition.target->isHeader ? std::format("import {} \"{}\"", definition.target->isCpp ? "cpp" : "c", definition.target->name)
                                          : "import " + definition.target->name;
    case NameKind::Local:
    case NameKind::Parameter:
        addTypes(view, definition.type, explanation.links);
        return std::format("{}{} {}", definition.isMutable ? "var " : "", type, definition.name);
    case NameKind::Builtin:
        if (const std::string_view about = aboutBuiltin(definition.name); !about.empty())
        {
            return std::string(about.substr(0, about.find('\n')));
        }
        return type + " " + definition.name;
    case NameKind::TypeParameter:
    case NameKind::ValueParameter:
        if (definition.kind == NameKind::ValueParameter)
        {
            return type + " " + definition.name;
        }
        return type.empty() ? definition.name : type;
    default: break;
    }
    if (module == nullptr)
    {
        return type.empty() ? definition.name : type; // A built-in type, or `Self`.
    }
    const Node* node = module->file != nullptr ? findDeclaration(module->tree, definition.range.begin) : nullptr;
    if (node == nullptr)
    {
        if (const auto known = describeInC(view, definition))
        {
            for (size_t i = 0; i < known->declaration.size();)
            {
                size_t end = i;
                while (end < known->declaration.size() && isNameCharacter(known->declaration[end]))
                {
                    ++end;
                }
                const std::string name = known->declaration.substr(i, end - i);
                i = std::max(end, i + 1);
                if (name.empty() || llvm::isDigit(name[0]) || name == definition.name)
                {
                    continue;
                }
                const auto other = view.analysis.headers->describe(*module, name);
                // Parameters often have the name of some function of C.
                if (other && (other->isType || name.contains('_') || std::ranges::any_of(name, [](char c) { return llvm::isUpper(c); })))
                {
                    explanation.links.try_emplace(name, Definition{.kind = NameKind::Global, .name = name, .module = module});
                }
            }
            return known->declaration;
        }
        return definition.kind == NameKind::Type ? type : type + " " + definition.name;
    }
    const auto& tokens = module->tree.source.tokens;
    const auto addNames = [&](uint32_t first, uint32_t end)
    {
        for (uint32_t i = first; i < end; ++i)
        {
            const NameUse* use = view.index.find(module, tokens[i].range.begin);
            if (use != nullptr && use->range.begin == tokens[i].range.begin && isLink(use->definition) &&
                (use->definition->module != module || use->definition->range.begin != definition.range.begin))
            {
                explanation.links.try_emplace(std::string(module->file->text(use->range)), *use->definition);
            }
        }
    };
    const uint32_t endOfCode = endOfHead(module->tree, node);
    addNames(node->firstToken, endOfCode);
    const uint32_t column = module->file->lineColumn(tokens[node->firstToken].range.begin).column - 1;
    std::string code = withoutIndentation(textOf(module->tree, node->firstToken, endOfCode), column);
    if (const auto* global = as<GlobalDecl>(node); global != nullptr && global->type == nullptr && !type.empty())
    {
        addTypes(view, definition.type, explanation.links);
        return std::format("{} {}", type, code);
    }
    if (code.size() > 1000)
    {
        code = code.substr(0, code.rfind(' ', 1000)) + " ...";
    }

    // Fields and variants say most about a type.
    const Type* whole = definition.kind == NameKind::Type ? definition.type : nullptr;
    const bool hasLayout = whole != nullptr && layoutOf(view, whole).has_value();
    const auto aboutMember = [&](const Node* member) -> std::string
    {
        const std::string_view name = nameOf(member).text;
        std::string text;
        if (hasLayout && whole->is(TypeKind::Struct))
        {
            const List<Field>& fields = whole->structure->fields;
            const auto found = std::ranges::find(fields, name, &Field::name);
            if (found != fields.end() && found->bitCount == 0)
            {
                text = bytesAt(Layouts(view.analysis.program.types).of(found->type).size, found->offset);
            }
        }
        else if (whole != nullptr && whole->is(TypeKind::Enum))
        {
            const auto found = std::ranges::find(whole->enumeration->variants, name, &Variant::name);
            if (found != whole->enumeration->variants.end() && found->value != nullptr)
            {
                text = llvm::toString(*found->value, 10);
            }
        }
        // What the writer says behind it, on the same line.
        const std::string_view file = module->file->text();
        const uint32_t end = tokens[member->endToken - 1].range.end;
        std::string_view rest = file.substr(end, std::min(file.find('\n', end), file.size()) - end);
        rest.remove_prefix(std::min(rest.find_first_not_of(" ,;"), rest.size()));
        if (rest.starts_with("//"))
        {
            rest.remove_prefix(std::min(rest.find_first_not_of("/ "), rest.size()));
            text += (text.empty() || rest.empty() ? "" : ". ") + std::string(rest);
        }
        return text;
    };
    constexpr size_t mostMembers = 40;
    std::vector<std::pair<std::string, std::string>> inside;
    size_t count = 0;
    for (const Node* member : membersOf(node))
    {
        const Modifiers* modifiers = modifiersOf(member);
        const bool isShown = member->kind == NodeKind::VariantDecl ||
            (member->kind == NodeKind::FieldDecl && (modifiers->access == Access::Public || hasLayout || Workspace::isOwn(view, *module)));
        if (isShown && ++count <= mostMembers)
        {
            const uint32_t end = endOfHead(module->tree, member);
            const uint32_t left = module->file->lineColumn(tokens[member->firstToken].range.begin).column - 1;
            inside.emplace_back(
                withoutIndentation(textOf(module->tree, member->firstToken, end), left) + (member->kind == NodeKind::FieldDecl ? ";" : ","),
                aboutMember(member));
            addNames(member->firstToken, end);
        }
    }
    if (count == 0)
    {
        return code;
    }
    return std::format("{}\n{{\n{}{}}}", code, linesWithComments(inside),
        count > mostMembers ? std::format("    // and {} more\n", count - mostMembers) : "");
}

std::string Answers::documentationOf(const View& view, const Definition& definition, Explanation& explanation)
{
    if (definition.kind == NameKind::Builtin)
    {
        const std::string_view about = aboutBuiltin(definition.name);
        return about.empty() ? "" : std::string(about.substr(about.find('\n') + 2));
    }
    if (const auto known = describeInC(view, definition))
    {
        const Module& header = *definition.module;
        const std::string text = markdownFromC(known->comment,
            [&](std::string_view name) { return name != definition.name && view.analysis.headers->describe(header, name).has_value(); });
        for (size_t i = 0; i < text.size();)
        {
            size_t end = i;
            while (end < text.size() && isNameCharacter(text[end]))
            {
                ++end;
            }
            const std::string name = text.substr(i, end - i);
            const bool isCode = i > 0 && text[i - 1] == '`';
            i = std::max(end, i + 1);
            if (isCode && !name.empty() && name != definition.name && !explanation.links.contains(name) &&
                view.analysis.headers->describe(header, name))
            {
                explanation.links.try_emplace(name, Definition{.kind = NameKind::Global, .name = name, .module = &header});
            }
        }
        return text;
    }
    const Module* module = definition.kind == NameKind::Module ? definition.target : definition.module;
    if (module == nullptr || module->file == nullptr)
    {
        return definition.kind == NameKind::Type && definition.type != nullptr ? aboutBuiltinType(definition.type) : "";
    }
    const Node* node = definition.kind == NameKind::Module ? nullptr : findDeclaration(module->tree, definition.range.begin);
    std::string text;
    if (definition.kind == NameKind::Module)
    {
        text = documentationOfFile(module->tree).text;
    }
    else if (node != nullptr)
    {
        text = documentationBefore(module->tree, node->firstToken).text;
    }
    const Node* owner = node != nullptr ? ownerOf(*module, node) : nullptr;
    for (size_t begin = text.find('`'); begin != std::string::npos;)
    {
        const size_t end = text.find('`', begin + 1);
        if (end == std::string::npos)
        {
            break;
        }
        if (end == begin + 1)
        { // A block of code begins or ends.
            const size_t next = text.find_first_not_of('`', begin);
            const size_t stop = next != std::string::npos ? text.find("```", next) : next;
            begin = stop != std::string::npos ? text.find('`', stop + 3) : stop;
            continue;
        }
        std::string_view name = std::string_view(text).substr(begin + 1, end - begin - 1);
        size_t length = 0;
        while (length < name.size() && (isNameCharacter(name[length]) || name[length] == '.'))
        {
            ++length;
        }
        name = name.substr(0, length);
        if (!name.empty() && name != definition.name && !explanation.links.contains(std::string(name)))
        {
            if (const auto meaning = meaningOf(view, module, owner, name); meaning && isLink(&*meaning))
            {
                explanation.links.try_emplace(std::string(name), *meaning);
            }
        }
        begin = text.find('`', end + 1);
    }
    return text;
}

/// The functions that a type or a module has, so that people can go on to them.
static std::string functionsIn(const View& view, const Definition& definition, std::map<std::string, Definition>& links)
{
    const Module* module = definition.kind == NameKind::Module ? definition.target : definition.module;
    if (module == nullptr || module->file == nullptr || (definition.kind != NameKind::Module && definition.kind != NameKind::Type))
    {
        return "";
    }
    const Node* node = definition.kind == NameKind::Type ? findDeclaration(module->tree, definition.range.begin) : nullptr;
    const auto list = [&](const auto& items, bool wantsFunctions)
    {
        std::string result;
        std::set<std::string> names;
        size_t count = 0;
        for (const Node* item : items)
        {
            const Modifiers* modifiers = modifiersOf(item);
            const bool isVisible = modifiers != nullptr &&
                (modifiers->access == Access::Public || Workspace::isOwn(view, *module) ||
                    (node != nullptr && node->kind == NodeKind::InterfaceDecl));
            const bool isWanted = wantsFunctions ? item->kind == NodeKind::FunctionDecl
                                                 : item->kind == NodeKind::StructDecl || item->kind == NodeKind::EnumDecl ||
                    item->kind == NodeKind::InterfaceDecl || item->kind == NodeKind::AliasDecl;
            const std::string name(nameOf(item).text);
            const bool isKnown = !name.empty() && !names.insert(name).second; // The same name with other parameters.
            if (!isVisible || !isWanted || name.empty() || isKnown || ++count > 40)
            {
                continue;
            }
            result += (result.empty() ? "`" : ", `") + name + "`";
            if (const Definition* known = definitionOf(view, module, item))
            {
                links.try_emplace(name, *known);
            }
        }
        return result + (count > 40 ? std::format(" and {} more", count - 40) : "");
    };
    std::string text;
    if (definition.kind == NameKind::Module)
    {
        if (const std::string types = list(module->tree.items, false); !types.empty())
        {
            text += "\n\n**Types:** " + types;
        }
        if (const std::string functions = list(module->tree.items, true); !functions.empty())
        {
            text += "\n\n**Functions:** " + functions;
        }
    }
    else if (node != nullptr)
    {
        if (const std::string functions = list(membersOf(node), true); !functions.empty())
        {
            text += "\n\n**Functions:** " + functions;
        }
    }
    return text;
}

static std::string aboutSize(uint64_t size, uint64_t alignment, uint64_t unused)
{
    const auto bytes = [](uint64_t count) { return withCommas(std::to_string(count)) + (count == 1 ? " byte" : " bytes"); };
    return std::format("**Size:** {}. **Alignment:** {}.{}", bytes(size), bytes(alignment),
        unused != 0 ? std::format(" **Unused:** {}.", bytes(unused)) : "");
}

Answers::Explanation Answers::describe(const View& view, const Definition& definition)
{
    const bool isC = definition.module != nullptr && definition.module->isHeader;
    Explanation result;
    if (!definition.overloads.empty())
    {
        // How to call it from here comes before what C++ says about it.
        constexpr size_t most = 8;
        std::string all;
        for (size_t i = 0; i < std::min(definition.overloads.size(), most); ++i)
        {
            const Function& each = *definition.overloads[i];
            all += (i > 0 ? "\n" : "") + resultOf(each) + definition.name + "(";
            for (const std::string& parameter : parametersOf(each))
            {
                all += (all.ends_with('(') ? "" : ", ") + parameter;
            }
            all += each.self != nullptr && each.self->mode == PassMode::Change ? ") var" : ")";
        }
        const size_t rest = definition.overloads.size() - std::min(definition.overloads.size(), most);
        result.text = inFence(all + (rest > 0 ? std::format("\n// and {} more", rest) : ""), "tempra") + "\n\n";
        if (!describeInC(view, definition))
        {
            return result; // This compiler adds it to the class.
        }
    }
    result.text += inFence(codeOf(view, definition, result), !isC ? "tempra" : definition.module->isCpp ? "cpp" : "c");

    const bool isValue = definition.kind == NameKind::Global || definition.kind == NameKind::Field || definition.kind == NameKind::Local ||
        definition.kind == NameKind::Parameter;
    if (const auto known = describeInC(view, definition))
    {
        if (known->size)
        {
            result.text += "\n\n" + aboutSize(*known->size, known->alignment, known->unused);
        }
        else if (known->isType)
        {
            result.text += "\n\nC keeps the inside of this type to itself, so programs only use pointers to it.";
        }
    }
    else if (definition.type != nullptr && (definition.kind == NameKind::Type || isValue))
    {
        if (const auto layout = layoutOf(view, definition.type))
        {
            uint64_t unused = 0;
            if (const Type* type = definition.type;
                definition.kind == NameKind::Type && type->is(TypeKind::Struct) && !type->structure->isUnion)
            {
                uint64_t used = 0;
                for (const Field& field : type->structure->fields)
                {
                    used += Layouts(view.analysis.program.types).of(field.type).size;
                }
                unused = used < layout->size ? layout->size - used : 0;
            }
            result.text += "\n\n" + aboutSize(layout->size, layout->alignment, unused);
        }
    }
    if (const std::string documentation = documentationOf(view, definition, result); !documentation.empty())
    {
        result.text += "\n\n" + documentation;
    }
    result.text += functionsIn(view, definition, result.links);
    return result;
}

json::Object Answers::rememberLinks(const std::shared_ptr<const View>& view, const Explanation& made)
{
    // Every view keeps a whole program, so only a few of them stay.
    std::set<const View*> views{view.get()};
    for (size_t i = explained.size(); i-- > 0;)
    {
        views.insert(explained[i].view.get());
        if (views.size() > 3 || explained.size() - i > 100)
        {
            explained.erase(explained.begin(), explained.begin() + static_cast<ptrdiff_t>(i) + 1);
            break;
        }
    }
    Explained& kept = explained.emplace_back(Explained{.view = view, .links = {}, .first = nextLink});
    json::Object links;
    for (const auto& [name, target] : made.links)
    {
        links[json::fixUTF8(name)] = nextLink++;
        kept.links.push_back(target);
    }
    return links;
}

json::Value Answers::explainAll(const std::shared_ptr<const View>& view, const Definition& definition)
{
    const Explanation made = describe(*view, definition);
    return json::Object{{"contents", markdown(made.text)}, {"name", json::fixUTF8(definition.name)}, {"links", rememberLinks(view, made)},
        {"location", locationOf(*view, definition)}};
}

std::optional<std::pair<Definition, SourceRange>> Answers::findInComment(const Place& place, uint32_t offset) const
{
    if (place.module == nullptr || place.module->isHeader)
    {
        return std::nullopt;
    }
    const auto& source = place.module->tree.source;
    const auto isHere = [&](SourceRange range) { return range.begin <= offset && offset <= range.end; };
    const auto comment = std::ranges::find_if(source.comments, isHere);
    if (comment == source.comments.end())
    {
        return std::nullopt;
    }
    const std::string_view text = place.module->file->text(*comment);
    size_t begin = offset - comment->begin;
    size_t end = begin;
    while (begin > 0 && (isNameCharacter(text[begin - 1]) || text[begin - 1] == '.'))
    {
        --begin;
    }
    while (end < text.size() && isNameCharacter(text[end]))
    {
        ++end;
    }
    while (begin < end && text[begin] == '.')
    {
        ++begin;
    }
    const std::string_view name = text.substr(begin, end - begin);
    if (name.empty() || (name[0] >= '0' && name[0] <= '9'))
    {
        return std::nullopt;
    }
    // A comment can speak about the members of the type that it is in front of, or in.
    const auto& items = place.module->tree.items;
    const auto next = std::ranges::find_if(items, [&](const Node* item)
        { return item->firstToken < item->endToken && offset < source.tokens[item->endToken - 1].range.end; });
    const Node* owner = next != items.end() ? *next : nullptr;
    std::optional<Definition> meaning = meaningOf(*place.view, place.module, owner, name);
    // Usual words can be names as well, so those have to look like code.
    const bool isCode = std::ranges::count(text.substr(0, begin), '`') % 2 == 1 || name.contains('.');
    if (!meaning || (!isCode && meaning->kind != NameKind::Type))
    {
        return std::nullopt;
    }
    const auto start = static_cast<uint32_t>(comment->begin + begin);
    return std::pair(std::move(*meaning), SourceRange{start, static_cast<uint32_t>(start + name.size())});
}

/// What the keyword at a place means.
json::Value Answers::aboutKeyword(const Module& module, uint32_t offset) const
{
    for (const Token& token : module.tree.source.tokens)
    {
        if (token.range.begin <= offset && offset < token.range.end && (isKeyword(token.kind) || token.kind == TokenKind::Name))
        {
            const std::string_view text = explainKeyword(module.file->text(token.range));
            if (text.empty())
            {
                return nullptr;
            }
            return json::Object{{"contents", markdown(std::string(text))}, {"range", rangeOf(module, token.range)}};
        }
    }
    return nullptr;
}

json::Value Answers::hover(const std::string& path, EditorPosition position)
{
    const Place place = find(path, position);
    if (place.module == nullptr)
    {
        return nullptr;
    }
    const uint32_t offset = workspace.offsetOf(*place.module->file, position);
    std::optional<std::pair<Definition, SourceRange>> found;
    if (place.definition != nullptr)
    {
        found.emplace(*place.definition, place.use->range);
    }
    else
    {
        found = findInComment(place, offset);
    }
    if (!found)
    {
        return aboutKeyword(*place.module, offset);
    }
    json::Value result = explainAll(place.view, found->first);
    (*result.getAsObject())["range"] = rangeOf(*place.module, found->second);
    return result;
}

json::Value Answers::explain(int64_t link)
{
    for (const Explained& each : explained)
    {
        const int64_t index = link - each.first;
        if (index >= 0 && static_cast<size_t>(index) < each.links.size())
        {
            // The next answer can remove this one.
            const std::shared_ptr<const View> view = each.view;
            return explainAll(view, Definition(each.links[static_cast<size_t>(index)]));
        }
    }
    return nullptr;
}

} // namespace tempra
