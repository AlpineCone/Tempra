// Tests of the lexer and the parser. Run without arguments.
//
// parserTests --verdicts reads code from standard input, one case per line, and
// prints 1 for each that parses and 0 for each that does not. A line starts with
// `start` for declarations or `statements` for the inside of a function.
// tests/grammar/check.py compares them with the formal grammar.

#include "syntax/Parser.h"

#include <format>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using namespace tempra;

int Checks = 0;
int Failures = 0;

void expect(bool condition, const std::string& message)
{
    ++Checks;
    if (!condition)
    {
        ++Failures;
        std::cerr << "FAILED: " << message << "\n\n";
    }
}

struct Result
{
    bool ok;
    std::string messages;
    std::string tree;
};

Result parseText(const std::string& text, ParseMode mode)
{
    const SourceFile file("test.tempra", text);
    Diagnostics diagnostics;
    SyntaxTree tree;
    parse(file, diagnostics, tree, mode);
    return {!diagnostics.hasErrors(), diagnostics.render(file), dump(tree)};
}

std::string readFile(const std::string& path)
{
    std::ifstream stream(std::string(TEMPRA_ROOT "/") + path, std::ios::binary);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    expect(!buffer.str().empty(), "cannot read " + path);
    return buffer.str();
}

struct Sample
{
    std::string text;
    ParseMode mode;
    std::string origin;
};

/// The samples of the grammar. Each starts with a line such as `=== file imports`.
std::vector<Sample> readSamples(const std::string& path)
{
    std::vector<Sample> samples;
    std::istringstream lines(readFile(path));
    int number = 0;
    for (std::string line; std::getline(lines, line);)
    {
        ++number;
        if (line.starts_with("=== "))
        {
            samples.push_back(
                {"", line.starts_with("=== file ") ? ParseMode::File : ParseMode::Statements, std::format("{}:{}", path, number)});
        }
        else if (!samples.empty())
        {
            samples.back().text += line + "\n";
        }
    }
    return samples;
}

void testSamples()
{
    const std::vector<Sample> good = readSamples("tests/grammar/accept.txt");
    const std::vector<Sample> bad = readSamples("tests/grammar/reject.txt");
    expect(good.size() > 15 && bad.size() > 15, "the samples are there");
    for (const Sample& sample : good)
    {
        const Result result = parseText(sample.text, sample.mode);
        expect(result.ok && !result.tree.contains("<error>"), sample.origin + " should parse\n" + result.messages);
    }
    for (const Sample& sample : bad)
    {
        expect(!parseText(sample.text, sample.mode).ok, sample.origin + " should not parse");
    }
}

void testTrees()
{
    struct Case
    {
        std::string text;
        std::string tree;
    };

    const Case cases[] = {
        {"val x = a + b * c - d;", "(local x (- (+ a (* b c)) d))"},
        {"val x = a & b == c;", "(local x (== (& a b) c))"},
        {"val x = a is .B && c || d + e is .F(g, var h, *_);", "(local x (|| (&& (is a .B) c) (is (+ d e) (.F g var h *_))))"},
        {"val x = own a.b is .C(_);", "(local x (is own (member a b) (.C _)))"},
        {"val x = A { b, c = d, };", "(local x (literal A b (c d)))"},
        {"A a = .{ b = .(1), c };", "(local A a (literal . (b (call . 1)) c))"},
        {"val a = new .(1) ?? new .{};", "(local a (?? (new . 1) (new (literal .))))"},
        {"val (a, _) = b;", "(apart a _ b)"},
        {"var (a, b) = c() catch (d) { return; }", "(apart var a b (catch (call c) d (block (return))))"},
        {"a(b, c = d, e = var f);", "(call a b (named c d) (named e (var f)))"},
        {"val x = [a: b, 1: [2]];", "(local x (pairs a b 1 (elements 2)))"},
        {"val x = a || b && c;", "(local x (|| a (&& b c)))"},
        {"val x = a ?? b ?? c;", "(local x (?? a (?? b c)))"},
        {"val x = a << 1 >> 2;", "(local x (>> (<< a 1) 2))"},
        {"x >>= 1;", "(>>= x 1)"},
        {"val x = -a.b;", "(local x (- (member a b)))"},
        {"val x = try f().g;", "(local x (try (member (call f) g)))"},
        {"val x = a * *b;", "(local x (* a (* b)))"},
        {"*Node p = x;", "(local (* Node) p x)"},
        {"*p = x;", "(= (* p) x)"},
        {"?*[]int32 v = x;", "(local (? (* ([] int32))) v x)"},
        {"??int32 v = x;", "(local (? (? int32)) v x)"},
        {"*Node(int32) f = g;", "(local (function (* Node) int32) f g)"},
        {"?(*Node(int32)) f = null;", "(local (? (function (* Node) int32)) f null)"},
        {"E!*T(U) f = g;", "(local (function (! E (* T)) U) f g)"},
        {"List<List<int32>> x = y;", "(local (type List (type List int32)) x y)"},
        {"f(a < b, c > (d));", "(call f (call (generic a b c) d))"},
        {"f(a < b, c > .d);", "(call f (member (generic a b c) d))"},
        {"f(a < b, c > d);", "(call f (< a b) (> c d))"},
        {"f(a < b, c > -d);", "(call f (< a b) (> c (- d)))"},
        {"f((a < b), c > (d));", "(call f (< a b) (> c d))"},
        {"val f = (var a, own string b, c) => { };",
            "(local f (lambda (parameters (parameter var a) (parameter own string b) (parameter c)) (block)))"},
        {"val f = own () => a ?? b;", "(local f (own lambda (parameters) (?? a b)))"},
        {"own *Node(own *Node, own string) f;", "(local (function (own * Node) (own * Node) own string) f)"},
        {"own void(var int32) f;", "(local (own function void var int32) f)"},
        {"?own (own *Node()) f;", "(local (? (own function (own * Node))) f)"},
        {"raw *var void p;", "(local (raw *var void) p)"},
        {"var own []own *T p;", "(local var (own [] (own * T)) p)"},
        {"rename(var ada.name, b);", "(call rename (var (member ada name)) b)"},
        {"val x = try new? Node(1) ?? fail .OutOfMemory;", "(local x (?? (try (new? Node 1)) (fail .OutOfMemory)))"},
        {"val x = new(pool) [0; 10];", "(local x (new (in pool) (fill 0 10)))"},
        {"val x = new List<int32>().size;", "(local x (member (new (type List int32)) size))"},
        {"base.draw(var this.area);", "(call (member base draw) (var (member this area)))"},
        {"val x = if (a) b else if (c) d else e;", "(local x (if a b (if c d e)))"},
        {"for (i, *var x in xs) { }", "(for i, *var x xs (block))"},
        {"for (i in a..=b + 1) { }", "(for i (..= a (+ b 1)) (block))"},
        {"a: while (b) { break a; }", "(while a: b (block (break a)))"},
        {"val x = f() catch (e) 0;", "(local x (catch (call f) e 0))"},
        {"try f() catch (e) { }", "(catch (try (call f)) e (block))"},
        {"val s = a[..n];", "(local s (slice a .. n))"},
        {"switch (x) { .A(r), 1..=2 => f(), else => { } }", "(switch x (case (.A r) (..= 1 2) => (call f)) (case else => (block)))"},
        {"val x = a ?? return;", "(local x (?? a (return)))"},
        {"val e = event.type;", "(local e (member event type))"},
    };
    for (const Case& test : cases)
    {
        const Result result = parseText(test.text, ParseMode::Statements);
        expect(result.ok && result.tree == test.tree + "\n",
            std::format("tree of: {}\n  wanted {}\n  got    {}{}", test.text, test.tree, result.tree, result.messages));
    }
}

void testMessages()
{
    struct Case
    {
        std::string text;
        ParseMode mode;
        /// Each must appear, and the number of errors must match.
        std::vector<std::string> parts;
        int count = 1;
    };

    constexpr auto statements = ParseMode::Statements;
    constexpr auto file = ParseMode::File;
    const Case cases[] = {
        {"i++;", statements, {"1:2", "no '++'", "Write 'i += 1'"}},
        {"x = i++;", statements, {"no '++'"}},
        {"f(;\ng() h();\nval x = ;", statements, {"1:3", "2:6", "3:9"}, 3},
        {"if (a = b) { f(); 5; }", statements, {"cannot be used as a condition", "1:19"}, 2},
        {"int32* p = q;", statements, {"comes before the type", "Write '*int32 p'"}},
        {"int32 x[4] = y;", statements, {"[4]int32"}},
        {"val x = await f();", statements, {"reserved"}},
        {"val x = -(a) => a;", statements, {"parentheses"}},
        {"own Node n = x;", statements, {"always owns"}},
        {"own *var Node n = x;", statements, {"'var' is not needed"}},
        {"val x = var y;", statements, {"whole argument"}},
        {"private void f() { }", file, {"no 'private'"}},
        {"static void f() { }", file, {"only for methods"}},
        {"void f() var { }", file, {"with 'this'"}},
        {"void f(own own string a) { }", file, {"written twice"}},
        {"int32 f() => return g();", file, {"Expected an expression after '=>'", "Remove 'return'"}},
        {"E!void f() => fail .A;", file, {"Expected an expression after '=>'", "Put the body in braces"}},
        {"void f() => { };", file, {"A body in braces has no '=>'"}},
        {"val x = find() else return;", statements, {"Write '?? return'"}},
        {"val .A(1) = a else return;", statements, {"compare it in a condition"}},
        {"if (x in [1, 2]) { }", statements, {"'in' checks whether a value is in a range"}},
        {"switch (x) { .A if (b) { } }", statements, {"=>"}},
        {"val x = S { ..a, b = 1 };", statements, {"with the other fields at the end"}},
        {"struct S<T = int32, U> { }", file, {"'U' needs a default"}},
        {"import std.math { };", file, {"Expected the name of a declaration"}},
        {"struct A { void f(); }", file, {"has no body"}},
        {"struct A { virtual void f() { } }", file, {"only for classes"}},
        {"struct A { this() : base() { } }", file, {"A struct has no base class"}},
        {"struct A { ~this(int32 a) { } }", file, {"cannot have parameters"}},
        {"struct A { bool operator!=(A b) { return false; } }", file, {"'!=' is its opposite"}},
        {"struct A { bool operator<(A b) { return false; } }", file, {"operator<=>"}},
        {"class A { public public int32 x; }", file, {"cannot be combined with"}},
        {"class A { static public void f() { } }", file, {"must come before", "Write 'public static'"}},
        {"unsafe import a.b;", file, {"import of a C or C++ header"}},
        {"import c \"a.h\" as a throws;", file, {"only for headers of C++"}},
        {"var x;", statements, {"'x' is declared without a value"}},
        {"val int32 x = 1;", statements, {"Remove 'val'"}},
        {"if (a = b) { }", statements, {"cannot be used as a condition", "'=='"}},
        {"if (a) b();", statements, {"Put the body in braces"}},
        {"val x = a ? b : c;", statements, {"no '? :'"}},
        {"val x = a < b < c;", statements, {"cannot be chained"}},
        {"val x = 1 + if (a) b else c;", statements, {"parentheses"}},
        {"a == b;", statements, {"has no effect"}},
        {"val x = 1", statements, {"1:10", "Expected ';'"}},
        {"val x = 012;", statements, {"cannot start with 0", "0o"}},
        {"val x = \"abc;\nval y = 1;", statements, {"never closed"}},
        {"val x = '';", statements, {"cannot be empty"}},
        {"val x = 'ab';", statements, {"holds exactly one character"}},
        {"val x = '\\u{D800}';", statements, {"not a Unicode code point"}},
        {"val x = \"\\q\";", statements, {"Unknown escape"}},
        {"val x = \xC3\x28;", statements, {"not valid UTF-8"}},
        {"/* a", statements, {"comment is never closed"}},
        {"val val = 1;", statements, {"'val' is a keyword"}},
        {"void type(int32 x) { }", file, {"'type' is a keyword and cannot be the name of a function"}},
        {"int32 new = 5;", file, {"'new' is a keyword and cannot be the name of a variable"}},
        // What other languages have.
        {"const int32 x = 5;", statements, {"no 'const'", "Remove it"}},
        {"++i;", statements, {"no '++'", "Write 'i += 1'"}},
        {"p->f();", statements, {"no '->'", "Write '.'"}},
        {"f(p->x);", statements, {"'->'", "Write '.'"}},
        {"val x = p->y;", statements, {"Write '.'"}},
        {"std::cout << 5;", statements, {"no '::'", "console.printLine"}},
        {"console::f();", statements, {"Write 'console.' instead"}},
        {"if x > 3 { }", statements, {"Expected '('", "in parentheses"}},
        {"if (a and b) { }", statements, {"Write '&&' instead of 'and'"}},
        {"if (not b) { }", statements, {"no 'not'", "Write '!b'"}},
        {"if (a) { } elif (b) { }", statements, {"no 'elif'", "Write 'else if'"}},
        {"foreach (a in b) { }", statements, {"no 'foreach'", "Write 'for (item in items)'"}},
        {"for (a : b) { }", statements, {"Expected 'in'"}},
        {"for (int32 a in b) { }", statements, {"without a type", "Write 'for (a in ...)'"}},
        {"do { f(); } while (b);", statements, {"no 'do' loop"}},
        {"throw 5;", statements, {"no exceptions", "Write 'fail'"}},
        {"try { f(); } catch { }", statements, {"no 'try' block"}},
        {"delete p;", statements, {"no 'delete'"}},
        {"goto a;", statements, {"no 'goto'"}},
        {"static int32 a = 5;", statements, {"cannot be 'static'"}},
        {"int32[4] a = b;", statements, {"Write '[4]int32 a'"}},
        {"val x: int32 = 5;", statements, {"not written after the name"}},
        {"val f = |x| x;", statements, {"'(x) => x * 2'"}},
        {"val d = (int32) y;", statements, {"Write 'cast<int32>(y)'"}},
        {"val p = Point { x: 1 }; f();", statements, {"separated by '='", "Write 'x = ...'"}},
        {"val p = Point { 1 };", statements, {"name of the field"}},
        {"val (int32 a, b) = c; f(;", statements, {"have no types", "'val (x, y) = point;'", "1:25"}, 2},
        {"val (a, b);", statements, {"Expected '=', found ';'", "value to take apart"}},
        {"f(a = 1, b);", statements, {"without a name cannot follow one with a name"}},
        {"val a = [\"b\": 1, \"c\"];", statements, {"Expected ':', found ']'", "after each key"}},
        {"val p = { x = 1 };", statements, {"name of the type"}},
        {"switch (x) { case 1: f(); }", statements, {"without 'case'"}},
        {"switch (x) { 1 => f(), default: g(); }", statements, {"no 'default'", "'else => ...'"}},
        {"#include <stdio.h>\nvoid f() { }", file, {"no preprocessor"}},
        {"using namespace std;", file, {"no 'using'", "Write 'import'"}},
        {"namespace a { }", file, {"no namespaces"}},
        {"typedef int32 a;", file, {"no 'typedef'"}},
        {"template <typename T> void f() { }", file, {"no 'template'"}},
        {"fn main() { }", file, {"no 'fn'", "type of the result"}},
        {"auto f() -> int32 { }", file, {"before the name"}},
        {"void f(int32[] a) { }", file, {"Write '[]int32 a'"}},
        {"void f(int32 &a) { }", file, {"without '&'", "Write 'var int32 a'"}},
        {"void f(const string& a) { }", file, {"without 'const'", "without '&'"}, 2},
        {"void f(int32 *a) { }", file, {"Write '*int32 a'"}},
        {"struct A { void f() const { } }", file, {"without 'const'"}},
        {"struct A { int32 x, y; }", file, {"each field in a statement of its own"}},
        {"class A : public B { }", file, {"without 'public'"}},
        {"enum A { B = 1; C = 2 }", file, {"Separate the values"}},
        // One mistake gives one error, and what follows is still checked.
        {"val x = ;\nval y = ;\nf();", statements, {"1:9", "2:9"}, 2},
        {"void f() { x y z }\nvoid g() { val = 1; }", file, {"1:", "2:"}, 2},
        {"void f() { g(; }\nvoid h() { }", file, {"1:14"}},
        {"struct A { int32 x int32 y; }\nvoid h() { 5; }", file, {"1:19", "2:12"}, 2},
        {"void f() {", file, {"1:10", "never closed"}},
        {"enum E { A, void f() { } B }", file, {"before its methods"}},
        {"union U { void f() { } }", file, {"A union can contain only fields"}},
        {"void f() { void g() { } }", file, {"inside another function"}},
        {"void f() { for (int32 i = 0; i < 9; i++) { } g(); 5; }", file, {"three parts", "1:51"}, 2},
        {"extern \"C\" { import a; }", file, {"not allowed inside an 'extern' block"}},
        {"public { int32 a = 1; public int32 b = 2; int32 c = ; }", file, {"already 'public'", "Remove 'public'", "1:53"}, 2},
        {"class A { public { int32 a; protected int32 b; } int32 c }", file, {"'protected' is not allowed inside a 'public' block", "1:57"},
            2},
        {"public { internal { int32 a = 1; } }", file, {"'internal' is not allowed inside a 'public' block"}},
        {"public { test \"a\" { } }", file, {"'test' is not allowed inside a 'public' block"}},
        {"class A { protected { int32 a; int32 b; } }", file, {"Only 'public' and 'internal' can have a block"}},
        {"struct A { private { int32 a; } }", file, {"There is no 'private'"}},
        {"interface I { public { void f(); void g(); } }", file, {"not used on methods of an interface"}},
        {"enum E { public { A } }", file, {"The values of an enum cannot be in a 'public' block"}},
        {"enum E { A public { void f() { } } }", file, {"Expected ',' before the first method"}},
        {"public extern \"C\" { int32 f(); }", file, {"inside the block, around what is public"}},
        {"public { int32 a = 1;", file, {"1:8", "never closed"}},
    };
    for (const Case& test : cases)
    {
        const Result result = parseText(test.text, test.mode);
        bool good = true;
        for (const std::string& part : test.parts)
        {
            good &= result.messages.contains(part);
        }
        int count = 0;
        for (size_t at = 0; (at = result.messages.find(": error: ", at)) != std::string::npos; ++at)
        {
            ++count;
        }
        expect(good && count == test.count, std::format("messages for: {}\n{}", test.text, result.messages));
    }
}

/// A block means the same as the word in front of each declaration in it.
void testSentences()
{
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"", ""},
        {"expected ';'", "Expected ';'."},
        {"'count' is immutable", "'count' is immutable."},
        {"300 does not fit", "300 does not fit."},
        {"did you mean 'x'?", "Did you mean 'x'?"},
        {"Already done.", "Already done."},
        {"project.tempra: no name", "project.tempra: no name."},
        {"linking failed\nld: no 'f'", "Linking failed:\nld: no 'f'"},
        {"all is done\n", "All is done.\n"},
    };
    for (const auto& [text, wanted] : cases)
    {
        const std::string made = sentence(text);
        expect(made == wanted, std::format("sentence: {}\n{}", text, made));
    }
    Diagnostics diagnostics;
    diagnostics.error({0, 1}, "no").help("do this").help("write '{}'", 'x');
    expect(diagnostics.all()[0].hint == "Do this. Write 'x'.", "help in two parts: " + diagnostics.all()[0].hint);
}

void testAccessBlocks()
{
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"public { int32 a = 1; @x void f() { } import b; } int32 c = 2;",
            "public int32 a = 1; @x public void f() { } public import b; int32 c = 2;"},
        {"internal { struct A { int32 a; public { int32 b; this() { } ~this() { } } int32 c; } }",
            "internal struct A { int32 a; public int32 b; public this() { } ~this() { } int32 c; }"},
        {"public { extern \"C\" { int32 f(); } }", "extern \"C\" { public int32 f(); }"},
        {"enum E { A, public { void f() { } } void g() { } }", "enum E { A, public void f() { } void g() { } }"},
        {"public { type T = comptime f(struct { int32 a; }); } void f() { val x = struct { public { int32 a; } }; }",
            "public type T = comptime f(struct { int32 a; }); void f() { val x = struct { public int32 a; }; }"},
    };
    for (const auto& [block, words] : cases)
    {
        const Result one = parseText(std::string(block), ParseMode::File);
        const Result other = parseText(std::string(words), ParseMode::File);
        expect(one.ok && other.ok && one.tree == other.tree,
            std::format("a block and words: {}\n{}{}{}\n{}", block, one.messages, other.messages, one.tree, other.tree));
    }
}

/// Input that would exhaust the stack or take forever in a careless parser.
void testExtremes()
{
    const auto repeat = [](std::string_view piece, int count)
    {
        std::string text;
        for (int i = 0; i < count; ++i)
        {
            text += piece;
        }
        return text;
    };
    constexpr int many = 20'000;
    for (const char* piece : {"(", "[", "{", "f(", "-", "*", "?", "!", "a<", "a.", "a+", "a ?? ", "[]", "if (a) { } else ", "if (a) ",
             "switch (a) { 1 => ", "struct { ", "() => ", "own ", "new ", "own void(", "new? [", "raw ", "f()", "x catch (e) ", "try ", ";",
             "}", ")", "a(b(", "@a ", "int32(", "a: ", ".a(", "\"", "'", "/*", "comptime ", "else ", "public {", "public { struct A { "})
    {
        for (const char* prefix : {"", "val x = ", "[a"})
        {
            for (const ParseMode mode : {ParseMode::File, ParseMode::Statements})
            {
                parseText(prefix + repeat(piece, many), mode);
                ++Checks;
            }
        }
    }
    // A tall tree inside a tall tree, although no single part is over a limit.
    std::string tall = "a";
    for (int i = 0; i < 100; ++i)
    {
        tall = "(" + tall + repeat(" + b", 500) + ")";
    }
    expect(!parseText("val x = " + tall + ";", ParseMode::Statements).ok, "a tall tree is refused");
    expect(parseText("val x = a" + repeat(" + b", 1500) + ";", ParseMode::Statements).ok, "a sum of 1500 parts parses");
    const std::string nested = "val x = " + repeat("(", 200) + "1" + repeat(")", 200) + ";";
    expect(parseText(nested, ParseMode::Statements).ok, "200 nested parentheses parse");
}

/// Damages good code at random. Any crash, hang or sanitizer report fails.
void testDamaged()
{
    const std::vector<Sample> samples = readSamples("tests/grammar/accept.txt");
    constexpr std::string_view pieces[] = {"(", ")", "[", "]", "{", "}", "<", ">", ",", ";", "=", "*", "?", "!", "&", ".", "..", ":", "\"",
        "'", "@", "/*", "\xFF", " var ", " if ", " else ", " switch ", " this ", " own ", " new ", " val ", " struct ", " public { ", " a ", " catch ",
        "0x", "\\", "\n", "=>"};
    std::mt19937 random(20261222);
    const auto below = [&](size_t limit) { return static_cast<size_t>(random()) % limit; };
    for (int round = 0; round < 300; ++round)
    {
        for (const Sample& sample : samples)
        {
            std::string text = sample.text;
            for (size_t edits = 1 + below(4); edits > 0 && !text.empty(); --edits)
            {
                const size_t at = below(text.size());
                switch (below(3))
                {
                case 0: text.erase(at, 1 + below(8)); break;
                case 1: text.insert(at, pieces[below(std::size(pieces))]); break;
                default: text.insert(at, text.substr(below(text.size()), below(24))); break;
                }
            }
            parseText(text, sample.mode);
            ++Checks;
        }
    }
}

int printVerdicts()
{
    for (std::string line; std::getline(std::cin, line);)
    {
        const size_t space = line.find(' ');
        std::cout << parseText(line.substr(space + 1), line.starts_with("start ") ? ParseMode::File : ParseMode::Statements).ok << '\n';
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--verdicts")
    {
        return printVerdicts();
    }
    testSamples();
    testTrees();
    testMessages();
    testSentences();
    testAccessBlocks();
    testExtremes();
    testDamaged();
    std::cout << Checks << " checks, " << Failures << " failures\n";
    return Failures == 0 ? 0 : 1;
}
