#include "server/Keywords.h"

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace tempra
{

namespace
{

constexpr Keyword EveryKeyword[] = {
    // Declarations.
    {"import", "import $0;", "use another module"},
    {"import names", "import ${1:module} { $0 };", "use some names of another module without its name"},
    {"import c", "import c \"${1:header.h}\" as ${2:name};", "use a C header"},
    {"public", {}, "everyone can use it"},
    {"internal", {}, "the whole project can use it"},
    {"public block", "public\n{\n    $0\n}", "everyone can use what is in it"},
    {"internal block", "internal\n{\n    $0\n}", "the whole project can use what is in it"},
    {"protected", {}, "classes made from this one can use it"},
    {"struct", "struct ${1:Name}\n{\n    $0\n}", "a type that is copied or moved as a value"},
    {"class", "class ${1:Name}\n{\n    $0\n}", "a type whose objects stay in one place"},
    {"open class", "open class ${1:Name}\n{\n    $0\n}", "a class that others can be made from"},
    {"abstract class", "abstract class ${1:Name}\n{\n    $0\n}", "a class that is only there for others to be made from"},
    {"ref struct", "ref struct ${1:Name}\n{\n    $0\n}", "a struct that may hold borrowed pointers"},
    {"packed struct", "packed struct ${1:Name}\n{\n    $0\n}", "a struct without space between its fields"},
    {"extern struct", "extern struct ${1:Name}\n{\n    $0\n}", "a struct as C lays it out"},
    {"enum", "enum ${1:Name}\n{\n    $0\n}", "a type with a few possible values"},
    {"union", "union ${1:Name}\n{\n    $0\n}", "fields that share their bytes"},
    {"interface", "interface ${1:Name}\n{\n    $0\n}", "methods that a type must have"},
    {"type", "type ${1:Name} = $0;", "another name for a type"},
    {"test", "test \"${1:what it shows}\"\n{\n    $0\n}", "run by 'tempra test'"},
    {"extern", "extern \"C\"\n{\n    $0\n}", "functions from C"},
    {"main", "void main()\n{\n    $0\n}", "where the program starts"},
    {"function", "${1:void} ${2:name}(${3:})\n{\n    $0\n}", "a new function"},
    // Members.
    {"short function", "${1:int32} ${2:name}(${3:}) => $0;", "a function with a body of one line"},
    {"method", "${1:void} ${2:name}(${3:})\n{\n    $0\n}", "a new method"},
    {"short method", "${1:int32} ${2:name}(${3:}) => $0;", "a method with a body of one line"},
    {"signature", "${1:void} ${2:name}(${3:});$0", "a method that a type must have"},
    {"computed value", "${1:int32} ${2:name} => $0;", "reads like a field"},
    {"constructor", "this(${1:})\n{\n    $0\n}", "makes a new value"},
    {"destructor", "~this()\n{\n    $0\n}", "runs at the end of a value"},
    {"operator", "${1:Self} operator ${2:+}(${3:Self} other)\n{\n    $0\n}", "what '+' and others mean for this type"},
    {"static", {}, "belongs to the type, not to a value"},
    {"virtual", {}, "other classes can replace it"},
    {"override", "override $0", "replaces a method of the base class"},
    {"abstract", {}, "every class made from this one must have it"},
    // Statements.
    {"if", "if (${1:condition})\n{\n    $0\n}", {}},
    {"if is", "if (${1:value} is .${2:Name}(${3:data}))\n{\n    $0\n}", "names what comes with a value of an enum"},
    {"if val", "if (val ${1:name} = ${2:value})\n{\n    $0\n}", "names a value if it is not null"},
    {"else", "else\n{\n    $0\n}", {}},
    {"else if", "else if (${1:condition})\n{\n    $0\n}", {}},
    {"while", "while (${1:condition})\n{\n    $0\n}", {}},
    {"while val", "while (val ${1:name} = ${2:value})\n{\n    $0\n}", "until the value is null"},
    {"for", "for (${1:item} in ${2:items})\n{\n    $0\n}", "each value of a list"},
    {"for fields", "for ((${1:x}, ${2:y}) in ${3:items})\n{\n    $0\n}", "the fields of each value of a list"},
    {"for range", "for (${1:i} in 0..${2:count})\n{\n    $0\n}", "each number"},
    {"switch", "switch (${1:value})\n{\n    $0\n}", {}},
    {"return", {}, {}},
    {"fail", {}, "return an error"},
    {"break", "break;$0", {}},
    {"continue", "continue;$0", {}},
    {"defer", {}, "at the end of the block"},
    {"errdefer", {}, "at the end of the block, after an error"},
    {"val", "val ${1:name} = $0;", "a value that stays the same"},
    {"val else", "val .${1:Name}(${2:data}) = ${3:value} else return;$0", "takes the data out of a value of an enum, or leaves"},
    {"var", "var ${1:name} = $0;", "a variable that can change"},
    {"unsafe", {}, "the compiler cannot check this"},
    {"unsafe block", "unsafe\n{\n    $0\n}", "the compiler cannot check this"},
    {"comptime", {}, "while the program is compiled"},
    {"discard this", "discard this;$0", "end this value without its destructor"},
    {"asm", "asm(\"$0\");", "instructions of the processor"},
    // Values.
    {"if value", "if (${1:condition}) ${2:first} else $0", "one of two values"},
    {"try", {}, "return the error, if there is one"},
    {"catch", "catch (${1:error})\n{\n    $0\n}", "what to do after an error"},
    {"new", {}, "a value in memory of its own"},
    {"this", {}, "the value that the method was called on"},
    {"base", {}, "the methods of the base class"},
    {"true", {}, {}},
    {"false", {}, {}},
    {"null", {}, "no value"},
};

/// What an editor tells about a keyword when the mouse rests on it.
constexpr std::pair<std::string_view, std::string_view> Explanations[] = {
    {"abstract",
        "A class that has no objects of its own, or a method that every class made from this one must have.\n\n"
        "```tempra\nabstract class Shape\n{\n    public abstract float64 area();\n}\n```"},
    {"as", "Gives an import another name.\n\n```tempra\nimport std.console as terminal;\n```"},
    {"asm", "Instructions of the processor. It is unsafe, because the compiler does not know what they do."},
    {"async", "Reserved for a later version of the language."},
    {"await", "Reserved for a later version of the language."},
    {"base", "The base class: `: base(...)` runs its constructor, and `base.draw()` its method."},
    {"break", "Leaves the loop, or the one with this label.\n\n```tempra\nbreak outer;\n```"},
    {"catch", "What happens instead if the call before it fails.\n\n```tempra\nval size = parse(text) catch (error) 0;\n```"},
    {"class", "A type whose objects are made with `new` and stay in one place. Only an `open class` can be the base of another one."},
    {"comptime", "Runs while the program is compiled, so the result is a constant."},
    {"continue", "Goes on with the next round of the loop, or of the one with this label."},
    {"defer", "Runs at the end of the block, however it is left. The last one runs first."},
    {"discard", "`discard this;` ends a value in a method with `own`, without its destructor."},
    {"else",
        "What happens, or which value it is, if the condition is false. In a `switch`, it stands for every other value. Behind "
        "`val .Circle(r) = shape`, it leaves if the value is another one."},
    {"enum",
        "A type with a few possible values, which can hold data.\n\n"
        "```tempra\nenum Shape\n{\n    Circle(float64 radius),\n    Square(float64 side),\n}\n```"},
    {"errdefer", "Runs at the end of the block, but only if the function fails."},
    {"extern", "Something that C defines, or that C can use, or a struct as C lays it out."},
    {"fail", "Leaves the function with an error.\n\n```tempra\nfail FileError.NotFound;\n```"},
    {"false", "The `bool` that is not true."},
    {"for",
        "Runs for each value of a list, or for each number.\n\n"
        "```tempra\nfor (name in names) { }\nfor (var number in numbers) { number += 1; }\nfor (i in 0..10) { }\nfor ((x, y) in points) { }\n```"},
    {"if",
        "Runs only if the condition is true. With `else`, it can also give one of two values. With `val`, it asks whether there is a "
        "value, and names it. Behind the pattern of a `switch`, it is one more condition.\n\n"
        "```tempra\nif (val user = find(id)) { }\n```"},
    {"import",
        "Uses another module, some of its names, or a C header.\n\n"
        "```tempra\nimport std.console;\nimport std.threads { Locked };\nimport c \"SDL3/SDL.h\" as sdl;\n```"},
    {"in", "Stands in front of what a `for` goes through. Between two values, it asks whether a value is in a range.\n\n"
           "```tempra\nif (letter in 'a'..='z') { }\n```"},
    {"interface", "Methods that a type must have. A type that has them says so: `struct Circle : Shape`."},
    {"internal", "The whole project can use this, but nobody else. `internal { ... }` says it for all declarations in the braces."},
    {"is", "Whether an enum has this value, with names for the data that comes with it.\n\n```tempra\nif (shape is .Circle(radius)) { }\n```"},
    {"new", "Makes a value in memory of its own, which is freed when its owner ends. `new?` gives `null` if there is no memory left."},
    {"null", "No value, for types that begin with `?`."},
    {"operator", "Says what an operator means for this type.\n\n```tempra\nPoint operator +(Point other) { }\n```"},
    {"override", "Replaces a `virtual` or `abstract` method of the base class."},
    {"own",
        "Takes over the value. The caller cannot use it any more, and it ends here unless it is passed on. "
        "In front of a pointer, it frees what it points to."},
    {"private", "Not needed: without a word in front, only this file can use a name."},
    {"protected", "Only this class and those made from it can use this."},
    {"public",
        "Everyone can use this. In front of braces, it counts for all declarations in them.\n\n"
        "```tempra\npublic\n{\n    int32 width;\n    int32 height;\n}\n```"},
    {"raw", "A pointer as C has it. Nobody checks whether something is there, so using it is unsafe."},
    {"ref", "A `ref struct` may hold borrowed pointers, so it cannot live longer than what they point to."},
    {"return", "Leaves the function, with its result."},
    {"static", "Belongs to the type itself, and is called with its name: `Color.fromText(text)`."},
    {"struct", "A type with fields and methods, which is copied or moved as a value."},
    {"switch",
        "Picks one of several cases. All possible values must have one.\n\n"
        "```tempra\nswitch (shape)\n{\n    .Circle(radius) => 3.14 * radius * radius,\n    .Square(side) => side * side,\n}\n```"},
    {"test", "Code that `tempra test` runs.\n\n```tempra\ntest \"adding\" { expect(1 + 1 == 2); }\n```"},
    {"this",
        "The value that a method was called on. In front of the first parameter of a function, it lets the function be called like a "
        "method. `this(...)` is a constructor, and `~this()` a destructor."},
    {"true", "The `bool` that is not false."},
    {"try", "Gives the result of a call. If the call fails, the function fails with the same error."},
    {"type", "Another name for a type.\n\n```tempra\ntype Names = List<string>;\n```"},
    {"union", "Fields that share the same bytes. Reading them is unsafe."},
    {"unsafe", "Allows what the compiler cannot check, such as calls to C and raw pointers."},
    {"val", "A value that stays the same. In a condition, it names a value if it is not `null`.\n\n```tempra\nif (val user = find(id)) { }\n```"},
    {"var", "A variable that can change. In front of a parameter, the function changes the value of the caller, who writes `var` as well."},
    {"virtual", "A method that other classes can replace with `override`."},
    {"while",
        "Runs again and again as long as the condition is true. With `val`, it runs until the value is `null`.\n\n"
        "```tempra\nwhile (val line = lines.next()) { }\n```"},
    {"yield", "Reserved for a later version of the language."},
};

class Finder
{
public:
    Finder(std::string_view text, const std::vector<Token>& all, uint32_t place) : text(text), tokens(all)
    {
        for (count = 0; count < tokens.size() && tokens[count].kind != TokenKind::EndOfFile && tokens[count].range.end <= place; ++count)
        {
            const TokenKind kind = tokens[count].kind;
            openers.push_back(none);
            // Something that starts at the left side is a new declaration, even if a bracket before it is still open.
            const uint32_t begin = tokens[count].range.begin;
            if ((begin == 0 || text[begin - 1] == '\n') && (isKeyword(kind) || kind == TokenKind::Name))
            {
                open.clear();
            }
            if (kind == TokenKind::LeftBrace || kind == TokenKind::LeftParen || kind == TokenKind::LeftBracket)
            {
                open.push_back(count);
            }
            else if ((kind == TokenKind::RightBrace || kind == TokenKind::RightParen || kind == TokenKind::RightBracket) && !open.empty())
            {
                openers[count] = open.back();
                open.pop_back();
            }
        }
        if (place > 0 && text[place - 1] == '\n')
        {
            open.clear();
        }
    }

    KeywordsHere find()
    {
        const size_t outer = open.empty() ? none : open.back();
        const Body body = outer == none ? Body::Top : bodyOf(outer);
        const TokenKind last = before(count);
        if (is(last,
                {TokenKind::Dot, TokenKind::Val, TokenKind::As, TokenKind::Enum, TokenKind::Union, TokenKind::Interface, TokenKind::Class,
                    TokenKind::Break, TokenKind::Continue, TokenKind::Type, TokenKind::Import, TokenKind::Test, TokenKind::Extern}) ||
            (last == TokenKind::Struct && !isValue(before(count - 1))))
        {
            result.isNewName = last != TokenKind::Dot && last != TokenKind::Import;
            if (last == TokenKind::Extern)
            {
                addKeyword("struct", "extern struct");
            }
            return std::move(result);
        }
        if (last == TokenKind::Tilde && isType(body))
        {
            result.isNewName = true;
            result.keywords.push_back({"this", "this()\n{\n    $0\n}", "runs at the end of a value"});
            return std::move(result);
        }
        if (last == TokenKind::Discard)
        {
            result.isNewName = true;
            result.keywords.push_back({"this", "this;", {}});
            return std::move(result);
        }
        if (last == TokenKind::Operator)
        {
            result.isNewName = true;
            return std::move(result);
        }
        switch (body)
        {
        case Body::Top:
        case Body::Struct:
        case Body::Class:
        case Body::Enum:
        case Body::Union:
        case Body::Interface: inDeclarations(body); break;
        case Body::Code: inCode(); break;
        case Body::Cases: inCases(); break;
        case Body::Parameters: inParameters(outer); break;
        case Body::Header: inHeader(outer); break;
        case Body::Other:
            if (isInLoopNames())
            {
                result.isNewName = true;
                break;
            }
            inValue();
            break;
        }
        return std::move(result);
    }

private:
    enum class Body
    {
        Top,
        Struct,
        Class,
        Enum,
        Union,
        Interface,
        Code,
        Cases,
        Parameters,
        Header,
        Other
    };
    static constexpr size_t none = static_cast<size_t>(-1);

    std::string_view text;
    const std::vector<Token>& tokens;
    size_t count = 0; ///< How many tokens are in front of the place.
    std::vector<size_t> openers; ///< For each closing bracket, where it was opened.
    std::vector<size_t> open; ///< The brackets around the place.
    KeywordsHere result;

    static bool is(TokenKind kind, std::initializer_list<TokenKind> kinds) { return std::ranges::find(kinds, kind) != kinds.end(); }

    /// The kind of the token in front of this one.
    TokenKind before(size_t index) const { return index == 0 || index > count ? TokenKind::EndOfFile : tokens[index - 1].kind; }

    static bool isType(Body body) { return is(body, {Body::Struct, Body::Class, Body::Enum}); }

    /// Whether the token in front of this one is a name with this text.
    bool isWord(size_t index, std::string_view word) const
    {
        const SourceRange range = index == 0 || index > count ? SourceRange() : tokens[index - 1].range;
        return text.substr(range.begin, range.end - range.begin) == word;
    }

    void add(std::initializer_list<std::string_view> names)
    {
        for (const std::string_view name : names)
        {
            const auto found = std::ranges::find(EveryKeyword, name, &Keyword::name);
            if (found != std::end(EveryKeyword))
            {
                result.keywords.push_back(*found);
            }
        }
    }

    /// The rest of a keyword with several words, after the first of them.
    void addKeyword(std::string_view rest, std::string_view whole)
    {
        const auto found = std::ranges::find(EveryKeyword, whole, &Keyword::name);
        result.keywords.push_back({rest, found->code.substr(whole.size() - rest.size()), found->about});
    }

    /// Whether a value follows after this token.
    static bool isValue(TokenKind last)
    {
        return is(last,
            {TokenKind::Assign, TokenKind::Return, TokenKind::LeftParen, TokenKind::LeftBracket, TokenKind::Comma, TokenKind::Arrow,
                TokenKind::In, TokenKind::QuestionQuestion, TokenKind::AndAnd, TokenKind::OrOr, TokenKind::EqualEqual, TokenKind::NotEqual,
                TokenKind::Bang, TokenKind::Less, TokenKind::LessEqual, TokenKind::Greater, TokenKind::GreaterEqual, TokenKind::Plus,
                TokenKind::Minus, TokenKind::Star, TokenKind::Slash, TokenKind::Percent, TokenKind::Pipe, TokenKind::Caret,
                TokenKind::Tilde, TokenKind::Fail, TokenKind::PlusAssign, TokenKind::MinusAssign, TokenKind::StarAssign,
                TokenKind::SlashAssign, TokenKind::Range, TokenKind::RangeInclusive, TokenKind::Else, TokenKind::Comptime,
                TokenKind::ShiftLeft, TokenKind::Colon, TokenKind::New});
    }

    /// The kind of the token in front of the brackets that end with this token.
    TokenKind headOf(size_t closing) const
    {
        return closing < count && openers[closing] != none ? before(openers[closing]) : TokenKind::EndOfFile;
    }

    /// Whether this bracket is the one of `public { ... }`.
    bool isAccessBlock(size_t opener) const
    {
        return tokens[opener].kind == TokenKind::LeftBrace && is(before(opener), {TokenKind::Public, TokenKind::Internal});
    }

    /// Whether the place is in `public { ... }`, so that no such word can be written there.
    bool isInAccessBlock() const
    {
        for (size_t i = open.size(); i > 0; --i)
        {
            const size_t opener = open[i - 1];
            if (isAccessBlock(opener))
            {
                return true;
            }
            if (before(opener) != TokenKind::String || before(opener - 1) != TokenKind::Extern)
            {
                return false;
            }
        }
        return false;
    }

    Body bodyOf(size_t opener) const
    {
        if (tokens[opener].kind == TokenKind::LeftBracket)
        {
            return Body::Other;
        }
        if (tokens[opener].kind == TokenKind::LeftParen)
        {
            const TokenKind head = before(opener);
            if (is(head, {TokenKind::If, TokenKind::While, TokenKind::For, TokenKind::Switch, TokenKind::Catch}))
            {
                return Body::Header;
            }
            const auto parent = std::ranges::find(open, opener);
            const Body around = parent == open.begin() ? Body::Top : bodyOf(*(parent - 1));
            // A default value of a field can have calls, but those come after a '='.
            for (size_t i = opener; i > 0 && !is(tokens[i - 1].kind, {TokenKind::Semicolon, TokenKind::LeftBrace, TokenKind::RightBrace});
                 --i)
            {
                if (tokens[i - 1].kind == TokenKind::Assign)
                {
                    return Body::Other;
                }
            }
            return is(head, {TokenKind::Name, TokenKind::Greater, TokenKind::This}) &&
                    is(around, {Body::Top, Body::Struct, Body::Class, Body::Enum, Body::Interface})
                ? Body::Parameters
                : Body::Other;
        }
        // A brace: what it belongs to stands before it.
        const TokenKind last = before(opener);
        if (isAccessBlock(opener))
        {
            const auto parent = std::ranges::find(open, opener);
            return parent == open.begin() ? Body::Top : bodyOf(*(parent - 1));
        }
        if (last == TokenKind::RightParen)
        {
            const TokenKind head = headOf(opener - 1);
            return head == TokenKind::Switch ? Body::Cases : Body::Code;
        }
        if (last == TokenKind::String && before(opener - 1) == TokenKind::Extern)
        {
            return Body::Top;
        }
        if (last == TokenKind::Struct)
        {
            return Body::Struct;
        }
        for (size_t i = opener; i > 0; --i)
        {
            switch (tokens[i - 1].kind)
            {
            case TokenKind::Struct: return Body::Struct;
            case TokenKind::Class: return Body::Class;
            case TokenKind::Enum: return Body::Enum;
            case TokenKind::Union: return Body::Union;
            case TokenKind::Interface: return Body::Interface;
            case TokenKind::Name:
                if (isWord(i, "from") && is(before(i - 1), {TokenKind::RightParen, TokenKind::Var, TokenKind::Own}))
                {
                    return Body::Code;
                }
                continue;
            case TokenKind::Less:
            case TokenKind::Greater:
            case TokenKind::Colon:
            case TokenKind::Comma:
            case TokenKind::Dot: continue;
            default: break;
            }
            break;
        }
        return is(last, {TokenKind::Name, TokenKind::Greater}) ? Body::Other : Body::Code; // Fields of a value, or a block.
    }

    /// Whether the place is in the inner parentheses of `for ((x, y) in points)`.
    bool isInLoopNames() const
    {
        return open.size() > 1 && tokens[open.back()].kind == TokenKind::LeftParen && open[open.size() - 2] + 1 <= open.back() &&
            tokens[open[open.size() - 2]].kind == TokenKind::LeftParen && before(open[open.size() - 2]) == TokenKind::For &&
            is(before(open.back()), {TokenKind::LeftParen, TokenKind::Comma});
    }

    static bool is(Body body, std::initializer_list<Body> bodies) { return std::ranges::find(bodies, body) != bodies.end(); }

    void inDeclarations(Body body)
    {
        std::vector<TokenKind> words; // Those in front of the declaration.
        size_t i = count;
        for (; i > 0; --i)
        {
            const TokenKind kind = tokens[i - 1].kind;
            if (kind == TokenKind::RightParen && openers[i - 1] != none && before(openers[i - 1]) == TokenKind::Attribute)
            {
                i = openers[i - 1]; // An attribute with values.
            }
            else if (is(kind,
                         {TokenKind::Public, TokenKind::Internal, TokenKind::Protected, TokenKind::Static, TokenKind::Virtual,
                             TokenKind::Override, TokenKind::Abstract, TokenKind::Unsafe, TokenKind::Comptime, TokenKind::Ref}))
            {
                words.push_back(kind);
            }
            else if (kind != TokenKind::Attribute)
            {
                break;
            }
        }
        const auto has = [&](std::initializer_list<TokenKind> wanted)
        { return std::ranges::any_of(words, [&](TokenKind word) { return is(word, wanted); }); };
        const bool isWritten = has({TokenKind::Public, TokenKind::Internal, TokenKind::Protected});
        const bool isInBlock = isInAccessBlock();
        const bool hasAccess = isWritten || isInBlock;
        const TokenKind start = before(i);
        const bool isStart = is(start, {TokenKind::EndOfFile, TokenKind::Semicolon, TokenKind::LeftBrace, TokenKind::RightBrace});
        if (body == Body::Enum && words.empty() && !isInBlock && is(start, {TokenKind::Comma, TokenKind::LeftBrace}))
        {
            result.isNewName = true; // Another variant, though a method can follow too.
            if (start == TokenKind::Comma)
            {
                add({"public", "public block"});
            }
            return;
        }
        if (!isStart && !(body == Body::Enum && start == TokenKind::Comma))
        {
            insideDeclaration(body, i);
            return;
        }
        if (has({TokenKind::Comptime}))
        {
            return;
        }
        if (has({TokenKind::Ref}))
        {
            result.isNewName = true;
            addKeyword("struct", "ref struct");
            return;
        }
        if (body == Body::Top && has({TokenKind::Abstract}))
        {
            result.isNewName = true;
            addKeyword("class", "abstract class");
            return;
        }
        result.wantsTypes = true;
        addPointers();
        if (has({TokenKind::Unsafe}))
        {
            if (body == Body::Top)
            {
                add({"import c"});
            }
            return;
        }
        if (body == Body::Top)
        {
            result.prefersKeywords = true;
            add({"struct", "class", "enum", "interface", "function", "short function", "import", "import names", "import c", "open class", "abstract class", "ref struct",
                "type", "val", "var", "unsafe", "extern", "union", "packed struct", "extern struct"});
            if (!hasAccess)
            {
                add({"public", "internal", "public block", "internal block", "test", "main", "comptime"});
            }
            return;
        }
        if (has({TokenKind::Static, TokenKind::Virtual, TokenKind::Override, TokenKind::Abstract}))
        {
            add({"unsafe"});
            return;
        }
        result.prefersKeywords = !isWritten;
        if (body == Body::Interface)
        {
            add({"signature", "unsafe"});
            return;
        }
        if (body == Body::Union)
        {
            if (!hasAccess)
            {
                add({"public", "internal", "public block", "internal block"});
            }
            return;
        }
        if (!hasAccess)
        {
            add({"public", "internal", "public block", "internal block"});
        }
        if (body == Body::Class)
        {
            if (!hasAccess)
            {
                add({"protected"});
            }
            add({"virtual", "override", "abstract"});
        }
        add({"method", "short method", "static", "computed value", "operator", "unsafe"});
        if (body != Body::Enum)
        {
            add({"constructor"});
        }
        if (!isWritten && body != Body::Enum)
        {
            add({"destructor"});
        }
    }

    /// After the first words of a declaration, where `end` is the token that is not one of them.
    void insideDeclaration(Body body, size_t end)
    {
        const TokenKind last = before(end);
        size_t first = end;
        bool isAssigned = false;
        for (; first > 0 && !is(tokens[first - 1].kind, {TokenKind::Semicolon, TokenKind::LeftBrace, TokenKind::RightBrace}); --first)
        {
            isAssigned = isAssigned || is(tokens[first - 1].kind, {TokenKind::Assign, TokenKind::Arrow});
        }
        if (isAssigned)
        {
            inValue();
        }
        else if (last == TokenKind::RightParen)
        { // After the parameters.
            const bool isConstructor = headOf(end - 1) == TokenKind::This;
            result.isNewName = true;
            if (isType(body) && !isConstructor)
            {
                result.keywords.push_back({"var", {}, "it changes the value"});
                result.keywords.push_back({"own", {}, "it takes the value over"});
            }
            if (!isConstructor)
            {
                result.keywords.push_back({"from", {}, "what the result points into"});
            }
        }
        else if (last == TokenKind::Colon && before(end - 1) == TokenKind::RightParen)
        { // What a constructor runs first.
            result.isNewName = true;
            result.keywords.push_back({"this", "this($0)", "another constructor"});
            if (body == Body::Class)
            {
                result.keywords.push_back({"base", "base($0)", "the constructor of the base class"});
            }
        }
        else if (last == TokenKind::Name && isWord(end, "open") && first + 1 >= end - 1 && body == Body::Top)
        {
            addKeyword("class", "open class");
            result.isNewName = true;
        }
        else if (last == TokenKind::Name && isWord(end, "packed") && first + 1 >= end - 1 && body == Body::Top)
        {
            addKeyword("struct", "packed struct");
            result.isNewName = true;
        }
        else if (is(last, {TokenKind::Name, TokenKind::Greater}))
        {
            result.isNewName = true;
        }
        else
        {
            result.wantsTypes = is(last, {TokenKind::Var, TokenKind::Star, TokenKind::Own, TokenKind::Raw});
            if (last != TokenKind::Var)
            {
                addPointers();
            }
        }
    }

    /// Words of types, which depend on what is in front of them.
    void addPointers()
    {
        const TokenKind last = before(count);
        if (is(last, {TokenKind::Star, TokenKind::RightBracket}))
        {
            result.keywords.push_back({"var", {}, "can change what it points to"});
        }
        if (is(last, {TokenKind::Own, TokenKind::Raw}))
        {
            return;
        }
        result.keywords.push_back({"own", {}, "a pointer that frees what it points to"});
        result.keywords.push_back({"raw", {}, "a pointer as C has it"});
    }

    void inParameters(size_t opener)
    {
        const TokenKind last = before(count);
        const size_t parent = open.size() > 1 ? open[open.size() - 2] : none;
        const bool isMethod = parent != none && is(bodyOf(parent), {Body::Struct, Body::Class, Body::Enum, Body::Interface});
        const bool isFirst = last == TokenKind::LeftParen;
        if (is(last, {TokenKind::Name, TokenKind::Greater}) && opener + 1 < count)
        {
            result.isNewName = true;
            return;
        }
        if (last == TokenKind::Assign)
        {
            inValue();
            return;
        }
        result.wantsTypes = true;
        if (isFirst && !isMethod && before(opener) != TokenKind::This)
        {
            result.keywords.push_back({"this", {}, "lets it be called like a method"});
        }
        if (isFirst || is(last, {TokenKind::Comma, TokenKind::This, TokenKind::Attribute}))
        {
            result.keywords.push_back({"var", {}, "can change the value of the caller"});
            result.keywords.push_back({"own", {}, "takes the value over"});
            result.keywords.push_back({"raw", {}, "a pointer as C has it"});
        }
        else
        {
            addPointers();
        }
    }

    /// Inside of the parentheses after 'if', 'while', 'for', 'switch' and 'catch'.
    void inHeader(size_t opener)
    {
        const TokenKind head = before(opener);
        if (head == TokenKind::Catch)
        {
            result.isNewName = true;
            return;
        }
        if (head == TokenKind::For)
        {
            const auto start = tokens.begin() + static_cast<std::ptrdiff_t>(opener);
            const auto end = tokens.begin() + static_cast<std::ptrdiff_t>(count);
            if (std::ranges::none_of(start, end, [](const Token& token) { return token.kind == TokenKind::In; }))
            {
                result.isNewName = true;
                const TokenKind last = before(count);
                if (last == TokenKind::Name)
                {
                    result.keywords.push_back({"in", {}, {}});
                }
                else if (is(last, {TokenKind::LeftParen, TokenKind::Star, TokenKind::Comma}))
                {
                    result.keywords.push_back({"var", {}, "can change the values"});
                }
                return;
            }
            if (is(before(count), {TokenKind::Name, TokenKind::Integer, TokenKind::RightParen, TokenKind::RightBracket}) && !isWord(count, "by"))
            { // Behind the sequence.
                result.isNewName = true;
                const auto isSaid = [&](std::string_view word)
                {
                    for (size_t i = opener; i < count; ++i)
                    {
                        if (tokens[i].kind == TokenKind::Name && isWord(i + 1, word))
                        {
                            return true;
                        }
                    }
                    return false;
                };
                if (!isSaid("reversed"))
                {
                    if (!isSaid("by"))
                    {
                        result.keywords.push_back({"by", {}, "how far to go in each round"});
                    }
                    result.keywords.push_back({"reversed", {}, "from the last one to the first"});
                }
                return;
            }
        }
        inValue();
        if (is(head, {TokenKind::If, TokenKind::While}) &&
            is(before(count), {TokenKind::LeftParen, TokenKind::AndAnd}))
        {
            result.keywords.push_back({"val", "val ${1:name} = $0", "names the value if it is not null"});
        }
    }

    void inCode()
    {
        const TokenKind last = before(count);
        const bool isAfterBlock = last == TokenKind::RightBrace;
        if (is(last, {TokenKind::Semicolon, TokenKind::LeftBrace, TokenKind::RightBrace}))
        {
            startStatement();
            addPointers();
            if (isAfterBlock && openers[count - 1] != none)
            {
                const size_t brace = openers[count - 1];
                const bool isIf = before(brace) == TokenKind::RightParen && headOf(brace - 1) == TokenKind::If;
                if (isIf)
                {
                    add({"else", "else if"});
                }
            }
            return;
        }
        if (last == TokenKind::Else && before(count - 1) == TokenKind::RightBrace)
        {
            add({"if"});
            return;
        }
        if (last == TokenKind::Comptime)
        {
            const TokenKind start = before(count - 1);
            if (is(start, {TokenKind::Semicolon, TokenKind::LeftBrace, TokenKind::RightBrace}))
            {
                add({"if", "for", "for range", "while", "val", "var"});
                result.wantsTypes = true;
                return;
            }
        }
        if (last == TokenKind::Var)
        {
            result.wantsTypes = true;
            if (before(count - 1) == TokenKind::Star || before(count - 1) == TokenKind::Amp)
            {
                result.wantsTypes = before(count - 1) == TokenKind::Star;
            }
            return;
        }
        if (is(last, {TokenKind::Defer, TokenKind::ErrDefer}))
        {
            add({"unsafe"});
            return;
        }
        if (last == TokenKind::Unsafe)
        {
            add({"asm"});
            return;
        }
        if (is(last, {TokenKind::Own, TokenKind::Raw}))
        {
            result.wantsTypes = true;
            return;
        }
        inValue();
    }

    void startStatement()
    {
        result.wantsTypes = true;
        add({"if", "if val", "if is", "for", "for range", "for fields", "while", "while val", "switch", "return", "val", "val else", "var", "try", "defer", "errdefer", "fail", "unsafe",
            "unsafe block", "comptime", "asm"});
        addThis(true);
        for (const size_t brace : open)
        {
            if (tokens[brace].kind == TokenKind::LeftBrace && before(brace) == TokenKind::RightParen &&
                is(headOf(brace - 1), {TokenKind::While, TokenKind::For}))
            {
                add({"break", "continue"});
                break;
            }
        }
    }

    void inCases()
    {
        const TokenKind last = before(count);
        if (is(last, {TokenKind::LeftBrace, TokenKind::Comma, TokenKind::RightBrace}))
        {
            result.isPattern = true;
            result.keywords.push_back({"else", "else => $0", "every other value"});
            return;
        }
        if (!isInArm() && !isValue(last))
        { // Behind a pattern.
            result.isNewName = true;
            result.keywords.push_back({"if", "if (${1:condition})$0", "only if this is true as well"});
            return;
        }
        inValue();
        if (last == TokenKind::Arrow)
        {
            add({"return", "fail", "break", "continue"});
        }
    }

    /// Whether there is a '=>' since the last case of a 'switch'.
    bool isInArm() const
    {
        for (size_t i = count; i > open.back() + 1; --i)
        {
            if (openers[i - 1] != none)
            {
                i = openers[i - 1] + 1;
            }
            else if (tokens[i - 1].kind == TokenKind::Arrow)
            {
                return true;
            }
            else if (tokens[i - 1].kind == TokenKind::Comma)
            {
                return false;
            }
        }
        return false;
    }

    void inValue()
    {
        const TokenKind last = before(count);
        if (last == TokenKind::Amp)
        {
            result.keywords.push_back({"var", {}, "a pointer that can change it"});
            return;
        }
        if (last == TokenKind::Try)
        {
            add({"unsafe"});
            return;
        }
        if (last == TokenKind::RightParen && is(headOf(count - 1), {TokenKind::If, TokenKind::Catch}))
        {
            addValues();
            return;
        }
        if (last == TokenKind::Less && count > 1 && tokens[count - 1].range.begin == tokens[count - 2].range.end)
        {
            result.wantsTypes = true; // As in 'List<'.
            return;
        }
        if (last == TokenKind::RightBracket && isSlice(count - 1))
        {
            result.wantsTypes = true; // As in '[]' or '[4]'.
            result.keywords.push_back({"var", {}, "a slice that can change its items"});
            result.keywords.push_back({"own", {}, "a pointer that frees what it points to"});
            return;
        }
        if (isValue(last))
        {
            addValues();
            if (last == TokenKind::QuestionQuestion || last == TokenKind::Else)
            {
                add({"return", "fail", "break", "continue"});
            }
            return;
        }
        if (is(last,
                {TokenKind::Name, TokenKind::RightParen, TokenKind::RightBracket, TokenKind::RightBrace, TokenKind::Integer,
                    TokenKind::Float, TokenKind::String, TokenKind::Character, TokenKind::True, TokenKind::False, TokenKind::Null}))
        {
            // After a value: its error, or the other branch.
            result.isNewName = true;
            if (last == TokenKind::RightParen)
            {
                add({"catch"});
            }
            size_t branches = 0;
            for (size_t i = count; i > 0 && !is(tokens[i - 1].kind, {TokenKind::Semicolon, TokenKind::LeftBrace}); --i)
            {
                if (tokens[i - 1].kind == TokenKind::Else)
                {
                    break;
                }
                branches += tokens[i - 1].kind == TokenKind::If ? 1 : 0;
            }
            if (branches > 0)
            {
                result.keywords.push_back({"else", {}, "the other value"});
            }
            else if (isUnpacking())
            {
                result.keywords.push_back({"else", "else return;$0", "what to do if it is another value of the enum"});
            }
        }
    }

    /// Whether the statement begins with `val .Name`, and has no `else` yet.
    bool isUnpacking() const
    {
        size_t i = count;
        while (i > 0 && !is(tokens[i - 1].kind, {TokenKind::Semicolon, TokenKind::LeftBrace, TokenKind::RightBrace, TokenKind::Else}))
        {
            --i;
        }
        return i + 1 < count && tokens[i].kind == TokenKind::Val && tokens[i + 1].kind == TokenKind::Dot;
    }

    /// Whether the brackets that end with this token begin a type, and do not pick an item.
    bool isSlice(size_t end) const
    {
        size_t depth = 0;
        for (size_t i = end + 1; i-- > 0;)
        {
            depth += tokens[i].kind == TokenKind::RightBracket ? 1 : 0;
            depth -= tokens[i].kind == TokenKind::LeftBracket ? 1 : 0;
            if (depth == 0)
            {
                return !is(before(i), {TokenKind::Name, TokenKind::RightParen, TokenKind::RightBracket, TokenKind::RightBrace,
                                          TokenKind::Greater, TokenKind::String, TokenKind::This});
            }
        }
        return false;
    }

    /// The words for the value of a method, if this is in one.
    void addThis(bool isStatement)
    {
        size_t type = 0;
        while (type < open.size() && (tokens[open[type]].kind != TokenKind::LeftBrace || !isType(bodyOf(open[type]))))
        {
            ++type;
        }
        if (type + 1 >= open.size())
        {
            return;
        }
        // What stands between the last member and the body of this one.
        const size_t body = open[type + 1];
        bool isStatic = false;
        bool isOwning = false;
        for (size_t i = body;
             i > open[type] + 1 && !is(tokens[i - 1].kind, {TokenKind::Semicolon, TokenKind::LeftBrace, TokenKind::RightBrace}); --i)
        {
            isStatic = isStatic || tokens[i - 1].kind == TokenKind::Static;
            isOwning = isOwning || (tokens[i - 1].kind == TokenKind::Own && before(i - 1) == TokenKind::RightParen);
        }
        if (isStatic)
        {
            return;
        }
        add({"this"});
        if (bodyOf(open[type]) == Body::Class)
        {
            add({"base"});
        }
        if (isStatement && isOwning)
        {
            add({"discard this"});
        }
    }

    void addValues()
    {
        add({"if value", "switch", "true", "false", "null", "try", "new", "unsafe", "comptime"});
        addThis(false);
        if (is(before(count), {TokenKind::LeftParen, TokenKind::Comma}) && !open.empty() &&
            tokens[open.back()].kind == TokenKind::LeftParen)
        {
            result.keywords.push_back({"var", {}, "lets the function change it"});
            result.keywords.push_back({"own", "own (${1:}) => $0", "a function that keeps what it uses"});
        }
        const auto value = std::ranges::find(result.keywords, std::string_view("if value"), &Keyword::name);
        value->name = "if";
    }
};

} // namespace

std::string_view explainKeyword(std::string_view name)
{
    const auto found = std::ranges::find(Explanations, name, &std::pair<std::string_view, std::string_view>::first);
    return found != std::end(Explanations) ? found->second : std::string_view();
}

KeywordsHere keywordsAt(std::string_view text, const TokenList& tokens, uint32_t place)
{
    return Finder(text, tokens.tokens, place).find();
}

} // namespace tempra
