# 5. Make a website from text files

Many websites are a folder of text files and a program that turns them into pages. The texts are written in *Markdown*, as this tutorial is: a line with `#` in front is a heading, and `**two stars**` make words bold. In this tutorial you write such a program, and at the end you have a website that you can upload.

**You learn:** describing data with enums, taking text apart, recursion, writing to anything with an interface, files inside of the program, and documentation.

**You need:** [the third tutorial](03-expenses.md) for projects and tests, and [the fourth](04-read-a-server-log.md) for `string` and `str`.

## First the shape, then the code

```console
$ tempra new sitemaker
Made 'sitemaker'. Go there and use 'tempra run'.
$ cd sitemaker
```

Before you write a function, think about what it works with. Here, a text goes in, and HTML comes out, the language of web pages. In between, there is a page. What is a page? Headings, paragraphs, lists, and pieces of code, one below the other. An enum says exactly that. Make `source/markdown.tempra`:

<!-- file sitemaker/source/markdown.tempra -->
```tempra
// Turns text in Markdown into HTML.

/// A part of a page.
public enum Block
{
    Heading(usize level, string text),
    Paragraph(string text),
    Items(List<string> items),
    Code(string text),
}
```

A block is one of these four, and each has just what it needs. A paragraph has no level, and nobody can ask it for one. When the types are right, the code nearly writes itself: one function makes a `List<Block>` out of the text, and another one writes HTML for each kind.

## Read the blocks

Markdown goes line by line. An empty line ends a paragraph or a list, and everything else says with its first letters what it is:

<!-- add sitemaker/source/markdown.tempra -->
```tempra
/// Takes a text apart into blocks.
public List<Block> parse(str text)
{
    var blocks = List<Block>();
    var lines = text.lines();
    var isOpen = false; // Whether the next line can belong to the last block.
    while (true)
    {
        val line = lines.next() ?? break;
        val content = line.trim();
        if (content.length == 0)
        {
            isOpen = false;
        }
        else if (line.startsWith("```"))
        {
            blocks.add(.Code(readCode(var lines)));
            isOpen = false;
        }
        else if (line.startsWith("#"))
        {
            val level = line.findWhere((letter) => letter != '#') ?? line.length;
            blocks.add(.Heading(level, string(line[level..].trim())));
            isOpen = false;
        }
        else if (!isOpen || !addLine(&var blocks[blocks.length - 1], content))
        {
            blocks.add(if (content.startsWith("- ")) .Items([string(content[2..])]) else .Paragraph(string(content)));
            isOpen = true;
        }
    }
    return blocks;
}

/// Adds a line to a block. Returns false if it does not belong there.
bool addLine(*var Block block, str line)
{
    switch (*block)
    {
        .Paragraph(var text) =>
        {
            text.append(" ");
            text.append(line);
            return true;
        }
        .Items(var items) =>
        {
            if (!line.startsWith("- "))
            {
                return false;
            }
            items.add(string(line[2..]));
            return true;
        }
        else => return false,
    }
}

/// Reads everything up to the next line with three backticks.
string readCode(var TextLines lines)
{
    var code = string("");
    while (true)
    {
        val line = lines.next() ?? break;
        if (line.startsWith("```"))
        {
            break;
        }
        code.append(line);
        code.append("\n");
    }
    return code;
}
```

There are three things here that you have not seen before.

**Two functions share the lines.** `text.lines()` gives a value that remembers how far it has come. `parse` takes lines from it with `next()`. When a piece of code begins, `readCode(var lines)` takes over and goes on from there, and when it is done, `parse` continues behind it. The `var` shows that the function moves on in *our* lines. A `for` loop over `lines` would not do here, because it goes over a copy and leaves `lines` where it was.

**A pointer to the last block.** `&var blocks[blocks.length - 1]` says where the last block is, so that `addLine` can change it in place. Its type is `*var Block`: a pointer through which one can change a block. `*block` is the block that it leads to.

**`var` in a case.** `.Paragraph(var text)` does not take the text out of the block. It gives you the text that is in there, to change it.

Test it at once, before the next part builds on it:

<!-- add sitemaker/source/markdown.tempra -->
```tempra
test "blocks"
{
    val blocks = parse("# Tea\n\nBlack\nor green.\n- one\n- two\n");
    expect(blocks.length == 3);
    expect(blocks[0] == .Heading(1, "Tea"));
    expect(blocks[1] == .Paragraph("Black or green. - one - two"));
}
```

<!-- file sitemaker/source/main.tempra -->
```tempra
import markdown;
import std.console;

void main()
{
    console.printLine("{markdown.parse("# Hello").length}");
}
```
```console
$ tempra test
/home/ada/sitemaker/source/markdown.tempra:90:5: Expected blocks.length == 3
    left:  2
    right: 3
Failed: blocks

1 test, 1 failed
```

The test found something. In our text, there is no empty line between the paragraph and the list, and so the list became a part of the paragraph. Is the test wrong, or the code? Most programs for Markdown begin a list there, and that is also what a person sees. So the code changes. A paragraph does not take a line that begins an item:

<!-- replace sitemaker/source/markdown.tempra: .Paragraph(var text) => -->
```tempra
        .Paragraph(var text) =>
        {
            if (line.startsWith("- "))
            {
                return false;
            }
            text.append(" ");
            text.append(line);
            return true;
        }
```

<!-- replace sitemaker/source/markdown.tempra: test "blocks" -->
```tempra
test "blocks"
{
    val blocks = parse("# Tea\n\nBlack\nor green.\n- one\n- two\n\n```\na # b\n```\n");
    expect(blocks.length == 4);
    expect(blocks[0] == .Heading(1, "Tea"));
    expect(blocks[1] == .Paragraph("Black or green."));
    expect(blocks[2] == .Items(["one", "two"]));
    expect(blocks[3] == .Code("a # b\n"));
}
```
```console
$ tempra test
1 test, 0 failed
```

Blocks can be compared with `==`, because everything in them can be.

## Write HTML

Each kind of block has a tag in HTML. A `<p>` begins a paragraph, and `</p>` ends it:

<!-- add sitemaker/source/markdown.tempra after: string readCode( -->
```tempra
/// Writes blocks as HTML.
public void writeHtml([]Block blocks, *var TextWriter writer)
{
    for (block in blocks)
    {
        switch (block)
        {
            .Heading(level, text) =>
            {
                writer.write("<h{level}>");
                writeInline(text, writer);
                writer.write("</h{level}>\n");
            }
            .Paragraph(text) =>
            {
                writer.writeText("<p>");
                writeInline(text, writer);
                writer.writeText("</p>\n");
            }
            .Items(items) =>
            {
                writer.writeText("<ul>\n");
                for (item in items)
                {
                    writer.writeText("<li>");
                    writeInline(item, writer);
                    writer.writeText("</li>\n");
                }
                writer.writeText("</ul>\n");
            }
            .Code(text) => writer.write("<pre>{escaped(text)}</pre>\n"),
        }
    }
}

/// The text with the letters replaced that mean something in HTML.
string escaped(str text)
{
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;");
}
```

Where does the HTML go? Into a file, or into a text for a test, or maybe into the terminal. The function does not have to know. `TextWriter` is an interface of the library for everything that takes text, and `*var TextWriter` is a pointer to any of them. A `string` is one, and so is a `files.FileWriter`.

`escaped` is important. A text about programming has a `<` in it, and a browser would take it for the start of a tag. The `&` has to be replaced first. Do you see what would go wrong otherwise?

### Words in bold

Now `writeInline`, for what is inside of a line: `**bold**`, `*slanted*`, `` `code` `` and `[links](page.md)`. These can be inside of each other, as in `**very *very* good**`. That looks hard, and it is easy with a function that calls itself. It looks for the first special sign. What is in front of it is ordinary text. What is between the signs is a shorter text of the same kind, and what is behind them is, too:

<!-- add sitemaker/source/markdown.tempra after: string escaped( -->
```tempra
/// Two signs with a text between them.
struct Mark
{
    string sign;
    string tag;
}

val marks = [Mark { sign = "**", tag = "strong" }, Mark { sign = "*", tag = "em" }, Mark { sign = "`", tag = "code" }];

/// Writes what can be inside of a line: bold and slanted words, code, and links.
void writeInline(str text, *var TextWriter writer)
{
    val start = text.findWhere((letter) => letter == '*' || letter == '`' || letter == '[') ?? text.length;
    writer.writeText(escaped(text[..start]));
    if (start == text.length)
    {
        return;
    }
    val rest = text[start..];
    for (mark in marks)
    {
        if (rest.startsWith(mark.sign))
        {
            val parts = rest[mark.sign.length..].cut(mark.sign) ?? continue;
            writer.write("<{mark.tag}>");
            writeInline(parts.before, writer);
            writer.write("</{mark.tag}>");
            writeInline(parts.after, writer);
            return;
        }
    }
    val link = readLink(rest);
    if (link != null)
    {
        writer.write("<a href=\"{escaped(link.target)}\">");
        writeInline(link.title, writer);
        writer.writeText("</a>");
        writeInline(link.after, writer);
        return;
    }
    // The sign stands alone, and means itself.
    writer.writeText(rest[..1]);
    writeInline(rest[1..], writer);
}

ref struct Link
{
    str title;
    str target;
    str after;
}

/// Reads a link such as "[title](target)" at the start of a text. Null if there is none.
?Link readLink(str text)
{
    if (!text.startsWith("["))
    {
        return null;
    }
    val title = text[1..].cut("](") ?? return null;
    val target = title.after.cut(")") ?? return null;
    return Link { title = title.before, target = target.before, after = target.after };
}
```

A function that calls itself is *recursive*. It comes to an end because the text gets shorter with each call.

A page needs all of it together:

<!-- add sitemaker/source/markdown.tempra after: public void writeHtml( -->
```tempra
/// Turns Markdown into HTML.
///
///     toHtml("Some *good* tea") == "<p>Some <em>good</em> tea</p>\n"
public string toHtml(str text)
{
    var html = string("");
    writeHtml(parse(text), &var html);
    return html;
}
```

<!-- add sitemaker/source/markdown.tempra -->
```tempra
test "inside of a line"
{
    expect(toHtml("**very *very* good**") == "<p><strong>very <em>very</em> good</strong></p>\n");
    expect(toHtml("`a < b`") == "<p><code>a &lt; b</code></p>\n");
    expect(toHtml("[Tea](tea.html)!") == "<p><a href=\"tea.html\">Tea</a>!</p>\n");
    expect(toHtml("2 * 3 [x]") == "<p>2 * 3 [x]</p>\n");
}
```
```console
$ tempra test
2 tests, 0 failed
```

You have seen comments with `///` in front all the time. They are the documentation of what follows them. An editor shows them when you point at the name, and `tempra docs` makes a page for each module out of them. They are written in Markdown, and an example in them, with four spaces in front, often says more than a sentence:

```console
$ tempra docs
```

Now there is a folder `docs`, with a file `markdown.md` in it. When your program is done, you can turn that into a web page as well.

## The site

What is missing is the program around it. It goes through the folder `pages`, and writes a page into `site` for each file. A page needs more than its content: a title, a menu, and some style. All of that is the same for every page, so it goes into a file with places to fill in, `source/page.html`:

<!-- file sitemaker/source/page.html -->
```html
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width">
<title>@title@</title>
<style>
body { font: 18px/1.6 sans-serif; max-width: 40em; margin: 2em auto; padding: 0 1em; }
nav a { margin-right: 1em; }
pre { background: #eee; padding: 1em; overflow-x: auto; }
</style>
</head>
<body>
<nav>@menu@</nav>
@content@</body>
</html>
```

<!-- file sitemaker/source/main.tempra -->
```tempra
import markdown;
import std.console;
import std.files;
import std.paths;

/// The file is a part of the program, so nobody has to install it.
val frame = embed("page.html");

struct Page
{
    string name; // Of the file, such as "tea.html".
    string title;
    List<markdown.Block> blocks;
}

!Page readPage(str path)
{
    val blocks = markdown.parse(try files.readText(path));
    val name = paths.withoutExtension(paths.fileName(path));
    return Page { name = "{name}.html", title = string(titleOf(blocks) ?? name), blocks = blocks };
}

/// The text of the first heading.
?str titleOf([]markdown.Block blocks)
{
    for (block in blocks)
    {
        switch (block)
        {
            .Heading(_, text) => return text,
            else => {}
        }
    }
    return null;
}

!void main([]string arguments)
{
    val source = if (arguments.length > 0) arguments[0].view() else "pages";
    val target = if (arguments.length > 1) arguments[1].view() else "site";

    var pages = List<Page>();
    for (entry in try files.entries(source))
    {
        if (entry.kind == .File && paths.extension(entry.name) == "md")
        {
            pages.add(try readPage(paths.join(source, entry.name)));
        }
    }

    var menu = string("");
    for (page in pages)
    {
        menu.write("<a href=\"{page.name}\">{markdown.escaped(page.title)}</a>");
    }

    try files.createFolders(target);
    for (page in pages)
    {
        var content = string("");
        markdown.writeHtml(page.blocks, &var content);
        val html = frame[..].asText()
            .replace("@title@", markdown.escaped(page.title))
            .replace("@menu@", menu)
            .replace("@content@", content);
        val path = paths.join(target, page.name);
        try files.writeText(path, html);
        console.printLine("{path}: {page.title}");
    }
}
```

`embed("page.html")` reads the file while the program is compiled, and puts its bytes into the program. What you give to others is still a single file.

`main` works in two rounds. The menu has a link to every page, so all titles have to be known before the first page is written.

`escaped` has to be `public` now, because another module uses it:

<!-- replace sitemaker/source/markdown.tempra: string escaped( -->
```tempra
/// The text with the letters replaced that mean something in HTML.
public string escaped(str text)
{
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;");
}
```

Now write two pages, `pages/index.md` and `pages/tea.md`:

<!-- file sitemaker/pages/index.md -->
```markdown
# Welcome

This is my **first** website. It is made by a program
that I wrote myself, and it is about [tea](tea.html).
```

<!-- file sitemaker/pages/tea.md -->
```markdown
# Tea & more

Good tea needs three things:

- good leaves
- fresh water
- *time*

## In numbers

    3 minutes for black tea
```

```console
$ tempra run
site/index.html: Welcome
site/tea.html: Tea & more
```

Open `site/index.html` in your browser. This is a website, and you can put the folder on any server.

## What is not right yet

The last line of `tea.md` begins with four spaces, which means code in Markdown, and we make a paragraph of it. The first exercise is to repair that. Begin with a test that fails, as we did above. It shows you when you are done.

Our Markdown is not complete, and does not have to be. You know every line of it, and can add what your pages need.

## What you know now

- **Types first.** An `enum` with data describes what is possible, and `switch` makes sure that no case is forgotten.
- **Recursion** is the natural way for things that contain things of their own kind.
- **`*var TextWriter`** is a pointer to anything that takes text. The function does not care what it is.
- **A test that fails** tells you something. Think about which side is wrong.
- **`embed`** puts files into the program.

The whole project is in [`finished/05-make-a-website`](finished/05-make-a-website/sitemaker). [The ninth tutorial](09-preview-in-the-browser.md) takes `markdown.tempra` as it is, and lets it run inside of a web page.

## Go on by yourself

1. Lines with four spaces in front are code. Add them to `parse`.
2. Links in Markdown lead to other Markdown files, as in `[tea](tea.md)`, so that they work on GitHub too. Let the program turn `.md` into `.html`.
3. `sitemaker` writes every page each time. Compare `changedAt` of [`files.information`](../library/std.files.md#fileinformation) for both files, and skip the pages that are up to date. What if `page.html` has changed?
4. Pictures look like links with a `!` in front: `![A cup](cup.jpg)`. Write them as `<img src="cup.jpg" alt="A cup">`, and copy the files.

**Next:** [6. Calculate a spreadsheet](06-spreadsheet.md), where text becomes a tree.
