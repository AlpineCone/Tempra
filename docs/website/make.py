#!/usr/bin/env python3
"""Makes one web page of all documentation: make.py <output folder>.

It needs the Python package markdown-it-py. `page.html` has the look of the page, and what
finds the words that somebody searches."""

import base64
import datetime
import html
import json
import pathlib
import re
import sys

from markdown_it import MarkdownIt

HERE = pathlib.Path(__file__).resolve().parent
DOCS = HERE.parent
ROOT = DOCS.parent
ON_GITHUB = "https://github.com/AlpineCone/Tempra/blob/main/"
BOOKS_OF_FILES = ("tutorials", "library")  # Each file is one page there. In the others, each large heading is one.

SAMPLE = '''import std.console;

struct Player
{
    string name;
    int32 points = 0;

    void win(int32 amount) var
    {
        points += amount;
    }
}

void main()
{
    var players = List<Player>();
    players.add(Player { name = "Ada" });
    players.add(Player { name = "Linus" });
    players[0].win(3);

    for (player in players)
    {
        console.printLine("{player.name} has {player.points} points");
    }
}'''

# ------------------------------------------------------------------ colors

KEYWORDS = set(
    "abstract as asm async await base break catch class comptime continue defer discard else enum errdefer extern fail false for if import "
    "in interface internal new null operator override own private protected public raw ref return static struct switch this true try type "
    "union unsafe val var virtual while yield".split())
WORDS_OF_A_PLACE = re.compile(
    r'(?:open(?=\s+class)|packed(?=\s+struct)|test(?=\s+")|from(?=\s+")|by(?=\s+\w+(?:\s+reversed)?\s*\))|reversed(?=\s*\)))')
BUILT_IN = re.compile(r"(?:u?int\d+|b?float\d+|usize|isize|char(?:8|16|32)|bool|void|never|string|str|type)$")
MODULES = {path.stem.split(".")[1] for path in (DOCS / "library").glob("std.*.md")}
TOKEN = re.compile(
    r"""(?P<comment>//[^\n]*|/\*.*?\*/)|(?P<character>'(?:\\.[^']*|[^'\\])')|(?P<string>"+)|(?P<attribute>[@#]\w+)"""
    r"""|(?P<number>\d\w*(?:\.\d\w*)?(?:[eE][+-]?\d+)?)|(?P<word>[A-Za-z_]\w*)|(?P<other>.)""", re.S)
CPP = re.compile(
    r"""(?P<c>//[^\n]*)|(?P<s>"(?:\\.|[^"\\])*")|\b(?P<n>\d[\w.]*)\b|\b(?P<k>auto|const|int|void|return|for|if|else|class|struct|public"""
    r"""|virtual|override|std|new|delete|template|typename|char|bool|double)\b""")


def escape(text: str) -> str:
    return html.escape(text, False)


def colored(name: str, text: str) -> str:
    """The names are the CSS classes in `page.html`."""
    return f"<i class={name}>{escape(text)}</i>"


def color_string(text: str, begin: int) -> tuple[str, int]:
    """The string that begins there, with the values in its braces colored as code, and its end."""
    quote = '"""' if text.startswith('"""', begin) else '"'
    parts = []
    start = begin
    place = begin + len(quote)
    while place < len(text):
        if text.startswith(quote, place):
            place += len(quote)
            break
        if text[place] == "\\" and quote == '"' or text[place:place + 2] in ("{{", "}}"):
            place += 2
        elif text[place] == "{":
            end = place + 1
            depth = 1
            while end < len(text) and depth > 0:
                if text[end] == '"':
                    end = text.find('"', end + 1) if '"' in text[end + 1:] else len(text) - 1
                depth += {"{": 1, "}": -1}.get(text[end], 0)
                end += 1
            parts += [colored("s", text[start:place]), colored("k", "{"), color_tempra(text[place + 1:end - 1]), colored("k", "}")]
            start = place = end
        else:
            place += 1
    return "".join(parts) + colored("s", text[start:place]), place


def color_word(text: str, begin: int, word: str) -> str:
    before = text[:begin].rstrip()
    rest = text[begin + len(word):]
    line = text[text.rfind("\n", 0, begin) + 1:begin]
    is_member = before.endswith(".") and not before.endswith("..")
    if not is_member and (word in KEYWORDS and not (word == "type" and before.endswith("<")) or WORDS_OF_A_PLACE.match(text, begin)):
        return colored("k", word)
    if BUILT_IN.match(word):
        return colored("t", word)
    if re.match(r"\s*import\b", line):
        return colored("m", word)
    if word[0].isupper():
        return colored("t", word)
    if re.match(r"(<[^;(){}=]*>)?\(", rest):
        return colored("f", word)
    if is_member:
        return colored("p", word)
    return colored("m", word) if word in MODULES and rest.startswith(".") else escape(word)


def color_tempra(text: str) -> str:
    parts = []
    place = 0
    names = {"comment": "c", "character": "s", "attribute": "m", "number": "n"}
    while place < len(text):
        token = TOKEN.match(text, place)
        if token.lastgroup == "string":
            part, place = color_string(text, place)
        else:
            part = color_word(text, place, token[0]) if token.lastgroup == "word" \
                else colored(names[token.lastgroup], token[0]) if token.lastgroup in names else escape(token[0])
            place = token.end()
        parts.append(part)
    return "".join(parts)


def color_cpp(text: str) -> str:
    return CPP.sub(lambda found: colored(found.lastgroup, html.unescape(found[0])), escape(text))


# ------------------------------------------------------------------- pages

markdown = MarkdownIt("commonmark", {"html": True}).enable("table")
known_ids = set()
links = []


def address_of(path: pathlib.Path) -> str:
    """The start of all addresses in the page that lead into a file."""
    name = path.resolve().relative_to(DOCS)
    if name.stem == "README":
        return name.parent.name
    if name.parent.name == "tutorials":
        return "tutorial-" + name.stem.partition("-")[2]
    return name.stem.replace(".", "-")


def slug_of(title: str, taken: set[str]) -> str:
    """The name that GitHub gives a heading, so that links work in both places."""
    plain = re.sub(r"[^\w\- ]", "", title.lower()).replace(" ", "-")
    slug = plain
    count = 0
    while slug in taken:
        count += 1
        slug = f"{plain}-{count}"
    taken.add(slug)
    return slug


def new_target(path: pathlib.Path, target: str) -> str:
    """Where a link leads on the page."""
    target = target.replace(ON_GITHUB, "../" * len(path.parent.relative_to(ROOT).parts))
    if target.startswith("http"):
        return target
    name, _, heading = target.partition("#")
    file = (path.parent / name).resolve() if name else path
    if file.suffix != ".md" or DOCS not in file.parents:
        return ON_GITHUB + file.relative_to(ROOT).as_posix() + ("#" + heading if heading else "")
    inside = address_of(file) + ("-" + heading if heading else "")
    links.append((path.name, inside))
    return "#" + inside


def picture(path: pathlib.Path, source: str) -> str:
    """The picture itself, because the page is a single file."""
    return "data:image/png;base64," + base64.b64encode((path.parent / source).read_bytes()).decode()


def color_console(text: str) -> str:
    """What somebody types in a terminal, and what comes back."""
    lines = []
    for line in text.split("\n"):
        lines.append(f"<i class=c>$</i> <b>{escape(line[2:])}</b>" if line.startswith("$ ") else escape(line))
    return "\n".join(lines)


def render(tokens: list) -> str:
    parts = []
    waiting = []
    before = ""  # The language of the code that ends right here.

    def flush() -> None:
        parts.append(markdown.renderer.render(waiting, markdown.options, {}))
        waiting.clear()

    for token in tokens:
        if token.type == "html_block" and token.content.startswith("<!--"):
            continue
        if token.type not in ("code_block", "fence"):
            waiting.append(token)
            before = ""
            continue
        flush()
        text = token.content.rstrip()
        kind = token.info.strip() if token.type == "fence" else "indented"
        if kind == "text" and before.startswith("tempra"):
            parts.append(f"<div class=out><b>Prints</b><pre>{escape(text)}</pre></div>")
        elif kind == "tempra declaration":
            parts.append(f"<pre class=decl>{color_tempra(text)}</pre>")
        elif kind == "tempra":
            parts.append(f"<div class=code><button class=copy>Copy</button><pre>{color_tempra(text)}</pre></div>")
        elif kind == "console":
            parts.append(f'<div class="code term"><pre>{color_console(text)}</pre></div>')
        elif kind == "cpp":
            parts.append(f'<div class="code cpp"><b>C++</b><pre>{color_cpp(text)}</pre></div>')
        else:
            parts.append(f"<div class=code><pre>{color_tempra(text) if kind == 'indented' else escape(text)}</pre></div>")
        before = kind
    flush()
    text = "".join(parts).replace("<table>", "<div class=scroll><table>").replace("</table>", "</table></div>")
    return re.sub(r"<blockquote>\s*<p><strong>C\+\+:?</strong>:?", "<blockquote class=cmp><b>Coming from C++</b><p>", text)


def sections_of(path: pathlib.Path, book: str) -> list[dict]:
    """A file as one page, or as one for each of its large headings if it is a book of its own."""
    start = address_of(path)
    taken = set()
    sections = []
    tokens = markdown.parse(path.read_text(encoding="utf-8"))
    for i, token in enumerate(tokens):
        if not sections and token.type != "heading_open":
            continue  # The logo above the title is only for GitHub, because the page has its own.
        if token.type == "heading_open":
            level = int(token.tag[1])
            title = "".join(part.content for part in tokens[i + 1].children)
            slug = slug_of(tokens[i + 1].content, taken)
            id = start if level == 1 else re.sub(r"[^A-Za-z0-9-]", "-", f"{start}-{slug}")
            token.attrSet("id", id)
            known_ids.add(id)
            if level == 1 or (level == 2 and book not in BOOKS_OF_FILES):
                sections.append({"id": id, "book": book, "title": title, "tokens": [], "headings": [], "isTop": level == 1})
            else:
                sections[-1]["headings"].append([id, title.strip("`"), level])
        for part in token.children or []:
            if part.type == "link_open":
                part.attrSet("href", new_target(path, part.attrGet("href")))
            elif part.type == "image":
                part.attrSet("src", picture(path, part.attrGet("src")))
        sections[-1]["tokens"].append(token)
    return sections


def main() -> int:
    sections = []
    for path in [DOCS / "tutorials" / "README.md", *sorted((DOCS / "tutorials").glob("[0-9]*.md"))]:
        sections += sections_of(path, "tutorials")
    sections += sections_of(DOCS / "guide.md", "guide") + sections_of(DOCS / "reference.md", "reference")
    for path in [DOCS / "library" / "README.md", *sorted((DOCS / "library").glob("[a-z]*.md"))]:
        sections += sections_of(path, "library")
    sections += sections_of(DOCS / "errors.md", "errors")
    broken = [f"{file}: nothing has the address '{address}'" for file, address in links if address not in known_ids]
    print("\n".join(broken + [f"{len(sections)} pages, {len(broken)} broken links"]))
    names = [{"id": each["id"], "b": each["book"], "t": each["title"], "h": each["headings"], "top": each["isTop"]} for each in sections]
    today = datetime.date.today()
    page = (HERE / "page.html").read_text(encoding="utf-8")
    for place, text in {
        "@@ICON@@": "data:image/svg+xml;base64," + base64.b64encode((DOCS / "logo" / "icon.svg").read_bytes()).decode(),
        "@@HERO@@": color_tempra(SAMPLE),
        "@@DATE@@": f"{today.day} {today:%B %Y}",
        "@@CHAPTERS@@": str(sum(each["book"] == "guide" and not each["isTop"] for each in sections)),
        "@@BODY@@": "".join(f'<article id="v-{each["id"]}" hidden>{render(each["tokens"])}</article>\n' for each in sections),
        "@@NAV@@": json.dumps(names, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/"),
    }.items():
        page = page.replace(place, text)
    folder = pathlib.Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "index.html").write_text(page, encoding="utf-8")
    return 1 if broken else 0


if __name__ == "__main__":
    sys.exit(main())
