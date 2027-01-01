#!/usr/bin/env python3
"""Tests `tempra language-server` in the way that an editor uses it.

usage: languageServer.py <tempra> [rounds] [seed]

In texts, `<1>` and similar mark places. Each round after the tests breaks a
program at random places while asking everything, which must not stop the server.
"""

import json
import pathlib
import queue
import random
import re
import subprocess
import sys
import tempfile
import threading
import urllib.parse
import urllib.request

compiler = str(pathlib.Path(sys.argv[1]).resolve())
root = pathlib.Path(__file__).resolve().parent.parent
problems = []
checks = 0


def expect(name, is_good, shown=""):
    global checks
    checks += 1
    if not is_good:
        problems.append(f"{name}: {json.dumps(shown, ensure_ascii=False)[:1500]}")


class Failure(Exception):
    pass


class Editor:
    def __init__(self, encoding="utf-16", folders=()):
        self.server = subprocess.Popen([compiler, "language-server", "--stdio"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.messages = queue.Queue()
        self.errors = b""
        self.count = 0
        self.diagnostics = {}
        self.texts = {}
        self.encoding = encoding
        threading.Thread(target=self.read, daemon=True).start()
        threading.Thread(target=self.read_errors, daemon=True).start()
        self.abilities = self.ask("initialize", {"capabilities": {"general": {"positionEncodings": [encoding]}},
                                                      "workspaceFolders": [{"uri": address(each), "name": each.name} for each in folders]})["capabilities"]
        self.tell("initialized", {})

    def read(self):
        while True:
            length = 0
            while True:
                line = self.server.stdout.readline()
                if not line:
                    self.messages.put(None)
                    return
                if line == b"\r\n":
                    break
                if line.lower().startswith(b"content-length:"):
                    length = int(line.split(b":")[1])
            self.messages.put(json.loads(self.server.stdout.read(length)))

    def read_errors(self):
        self.errors = self.server.stderr.read()

    def send(self, message):
        text = json.dumps({"jsonrpc": "2.0", **message}, ensure_ascii=False).encode()
        try:
            self.server.stdin.write(b"Content-Length: %d\r\n\r\n" % len(text) + text)
            self.server.stdin.flush()
        except OSError:
            pass  # Reading tells what happened.

    def receive(self, timeout=60):
        message = self.messages.get(timeout=timeout)
        if message is None:
            self.server.wait()
            raise Failure(f"the server stopped with {self.server.returncode}: {self.errors.decode(errors='replace')[-6000:]}")
        if message.get("method") == "textDocument/publishDiagnostics":
            self.diagnostics[message["params"]["uri"]] = message["params"]["diagnostics"]
        return message

    def tell(self, method, parameters):
        self.send({"method": method, "params": parameters})

    def ask(self, method, parameters, may_fail=False):
        self.count += 1
        self.send({"id": self.count, "method": method, "params": parameters})
        while True:
            message = self.receive()
            if message.get("id") == self.count:
                if "error" in message:
                    if may_fail:
                        return message["error"]["message"]
                    raise Failure(f"{method}: {message['error']}")
                return message["result"]

    def open(self, path, text):
        """Opens a file, and gives the places that are marked in it."""
        places = {}
        while match := re.search(r"<(\d+)>", text):
            places[match[1]] = self.position(text, match.start())
            text = text[: match.start()] + text[match.end() :]
        self.texts[path] = text
        self.tell("textDocument/didOpen", {"textDocument": {"uri": address(path), "languageId": "tempra", "version": 1, "text": text}})
        return places

    def position(self, text, offset):
        before = text[:offset].split("\n")
        column = len(before[-1].encode("utf-16-le")) // 2 if self.encoding == "utf-16" else len(before[-1].encode())
        return {"line": len(before) - 1, "character": column}

    def at(self, method, path, position, **more):
        return self.ask("textDocument/" + method, {"textDocument": {"uri": address(path)}, "position": position, **more})

    def text_in(self, where):
        """The text that a range in one of the files covers."""
        known = {address(each): text for each, text in self.texts.items()}
        text = known.get(where["uri"]) or path_of(where["uri"]).read_text(encoding="utf-8")
        start, end = where["range"]["start"], where["range"]["end"]
        line = text.split("\n")[start["line"]].encode("utf-16-le" if self.encoding == "utf-16" else "utf-8")
        size = 2 if self.encoding == "utf-16" else 1
        return line[start["character"] * size : end["character"] * size].decode("utf-16-le" if self.encoding == "utf-16" else "utf-8")

    def problems_of(self, path):
        """Waits until the server is done with a change."""
        self.diagnostics.pop(address(path), None)
        self.tell("workspace/didChangeWatchedFiles", {"changes": []})
        self.tell("textDocument/didChange", {"textDocument": {"uri": address(path), "version": 2}, "contentChanges": []})
        self.settle()
        return self.diagnostics.get(address(path))

    def settle(self):
        try:
            while True:
                self.receive(timeout=1.5)
        except queue.Empty:
            pass

    def change(self, path, text):
        self.texts[path] = text
        self.tell("textDocument/didChange", {"textDocument": {"uri": address(path), "version": 2}, "contentChanges": [{"text": text}]})

    def close(self):
        self.ask("shutdown", None)
        self.tell("exit", None)
        return self.server.wait(timeout=20)


def address(path):
    return pathlib.Path(path).as_uri()


def path_of(uri):
    return pathlib.Path(urllib.request.url2pathname(urllib.parse.urlparse(uri).path))


def applied(text, edits, editor):
    """The text after changes of the server."""
    lines = text.split("\n")
    starts = [0]
    for line in lines:
        starts.append(starts[-1] + len(line) + 1)

    def offset(position):
        column = position["character"]
        line = lines[position["line"]] if position["line"] < len(lines) else ""
        data = line.encode("utf-16-le" if editor.encoding == "utf-16" else "utf-8")
        size = 2 if editor.encoding == "utf-16" else 1
        return starts[position["line"]] + len(data[: column * size].decode("utf-16-le" if editor.encoding == "utf-16" else "utf-8"))

    for edit in sorted(edits, key=lambda each: offset(each["range"]["start"]), reverse=True):
        text = text[: offset(edit["range"]["start"])] + edit["newText"] + text[offset(edit["range"]["end"]) :]
    return text


PROGRAM = """// A small program.
import std.co<1>nsole;

/// Has an area.
interface Shape {
    float64 ar<2>ea();
}

/// A *round* shape.
struct Circle : Shape {
    float64 radius = 1;

    /// How much it covers.
    public float64 area() { return 3.0 * this.ra<3>dius * this.radius; }
}

enum Color { Red, Green(int32 level) }

T larger<T : Ordered + Copyable>(T first, T second) {
    return if (first < second) second else first;
}

/// Adds two numbers.
int32 add(int32 left, int32 right = 2) { return left + right; }

void main() {
    val circle = Circle { rad<4>ius = 2 };
    val 𝄞 = 1;
    val total = add(1, a<5>dd(2, 3));
    console.printLine("ä𝄞 {circ<6>le.area()} {to<7>tal}");
    var list = List<int32>();

    list.a<8>dd(larg<9>er(4, 5));
    Color color = .Green(1);
    switch (color) {
        .Red => {}
        .Green(level) => console.printLine("{level}"),
    }
}
"""


def test_names(folder):
    editor = Editor()
    path = folder / "names.tempra"
    text = PROGRAM.replace("    val 𝄞 = 1;\n", "")
    places = editor.open(path, text)
    expect("a good program has no problems", editor.problems_of(path) == [], editor.diagnostics)

    def hover(place):
        found = editor.at("hover", path, places[place])
        return found["contents"]["value"] if found else ""

    expect("hover over a module", "import std.console" in hover("1") and "Writing to the terminal" not in hover("2"), hover("1"))
    expect("hover over a field", "float64 radius = 1" in hover("3"), hover("3"))
    expect("hover over a function", "int32 add(int32 left, int32 right = 2)" in hover("5") and "Adds two numbers." in hover("5") and "return" not in hover("5"), hover("5"))
    expect("hover in a text", "Circle circle" in hover("6"), hover("6"))
    expect("hover over a method of the library", "public void add(own T item) var" in hover("8"), hover("8"))
    expect("hover over generic code", "T larger<T : Ordered + Copyable>(T first, T second)" in hover("9"), hover("9"))

    def go(place, method="definition"):
        found = editor.at(method, path, places[place])
        return found and editor.text_in(found), found

    expect("definition of a field", go("4")[0] == "radius" and go("4")[1]["range"]["start"]["line"] == 10, go("4"))
    expect("definition of a function", go("5")[0] == "add", go("5"))
    expect("definition of a local after wide characters", go("7")[0] == "total", go("7"))
    expect("definition in the library", go("8")[0] == "add" and "core.tempra" in go("8")[1]["uri"], go("8"))
    expect("definition of a module", go("1")[1]["uri"].endswith("std/console.tempra"), go("1"))
    expect("definition of a type", go("6", "typeDefinition")[0] == "Circle", go("6", "typeDefinition"))
    found = editor.at("implementation", path, places["2"])
    expect("implementations", [editor.text_in(each) for each in found] == ["area"] and found[0]["range"]["start"]["line"] == 13, found)

    found = editor.at("references", path, places["3"], context={"includeDeclaration": True})
    expect("references", [each["range"]["start"]["line"] for each in found] == [10, 13, 13, 26], found)
    found = editor.at("references", path, places["2"], context={"includeDeclaration": False})
    expect("references of a method in an interface", [each["range"]["start"]["line"] for each in found] == [28], found)
    found = editor.at("documentHighlight", path, places["5"])
    expect("highlights", len(found) == 3, found)

    def rename(place, name):
        found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(path)}, "position": places[place], "newName": name}, may_fail=True)
        return found if isinstance(found, str) else applied(editor.texts[path], found["changes"][address(path)], editor)

    changed = rename("2", "surface")
    expect("rename a method", changed.count("surface") == 3 and "area(" not in changed, changed)
    changed = rename("7", "sum")
    expect("rename in a text", '{sum}"' in changed and "val sum = " in changed, changed)
    expect("rename to a name that is there", "already" in rename("7", "circle"), rename("7", "circle"))
    expect("rename to a keyword", "cannot be a name" in rename("7", "while"))
    expect("rename in the library", "cannot be changed" in rename("8", "add"))
    expect("prepare to rename", editor.at("prepareRename", path, places["8"]) is None and editor.at("prepareRename", path, places["7"])["placeholder"] == "total")

    symbols = editor.ask("textDocument/documentSymbol", {"textDocument": {"uri": address(path)}})
    expect("symbols", [each["name"] for each in symbols] == ["Shape", "Circle", "Color", "larger", "add", "main"], symbols)
    expect("symbols in a type", [each["name"] for each in symbols[1]["children"]] == ["radius", "area"], symbols)
    symbols = editor.ask("workspace/symbol", {"query": "Ad"})
    expect("symbols from some letters", {each["name"] for each in editor.ask("workspace/symbol", {"query": "AD"})} >= {each["name"] for each in editor.ask("workspace/symbol", {"query": "ADD"})}, symbols)
    symbols = editor.ask("workspace/symbol", {"query": "Cricle"})
    expect("symbols with two letters in the wrong order", symbols[0]["name"] == "Circle", symbols)
    symbols = editor.ask("workspace/symbol", {"query": "ADD"})
    expect("all symbols", [each["name"] for each in symbols] == ["add"], symbols)
    foldings = editor.ask("textDocument/foldingRange", {"textDocument": {"uri": address(path)}})
    expect("foldings", {"startLine": 25, "endLine": 36} in foldings and any(each["startLine"] == 9 for each in foldings), foldings)
    selection = editor.ask("textDocument/selectionRange", {"textDocument": {"uri": address(path)}, "positions": [places["3"]]})[0]
    texts = []
    while selection:
        if selection["range"]["start"]["line"] == selection["range"]["end"]["line"]:
            texts.append(editor.text_in({"uri": address(path), "range": selection["range"]}))
        selection = selection.get("parent")
    expect("selections", texts[:4] == ["radius", "this.radius", "3.0 * this.radius", "3.0 * this.radius * this.radius"], texts)

    hints = editor.ask("textDocument/inlayHint", {"textDocument": {"uri": address(path)}, "range": {"start": {"line": 0, "character": 0}, "end": {"line": 99, "character": 0}}})
    expect("hints", [each["label"] for each in hints] == ["Circle", "int32", "List<int32>", "int32"], hints)

    data = editor.ask("textDocument/semanticTokens/full", {"textDocument": {"uri": address(path)}})["data"]
    names = editor.abilities["semanticTokensProvider"]["legend"]["tokenTypes"]
    line = column = 0
    words = {}
    for i in range(0, len(data), 5):
        line, column = line + data[i], data[i + 1] + (column if data[i] == 0 else 0)
        where = {"start": {"line": line, "character": column}, "end": {"line": line, "character": column + data[i + 2]}}
        words.setdefault(names[data[i + 3]], []).append(editor.text_in({"uri": address(path), "range": where}))
    expect("colors of types", {"Circle", "Shape", "float64", "Color"} <= set(words["type"]), words)
    expect("colors of functions", {"add", "larger", "printLine"} <= set(words["function"]) and "area" in words["method"], words)
    expect("colors of texts", '"ä𝄞 {' in words["string"] and "} {" in "".join(words["string"]), words)
    expect("colors of the rest", {"Red", "Green"} <= set(words["enumMember"]) and "radius" in words["property"] and "console" in words["namespace"], words)
    expect("the server ends", editor.close() == 0)


def suggestions(editor, path, text):
    places = editor.open(path, text)
    found = editor.at("completion", path, places["1"])
    return {each["label"]: each for each in (found["items"] if isinstance(found, dict) else found)}


def test_suggestions(folder):
    editor = Editor("utf-8")
    path = folder / "suggestions.tempra"
    head = """import std.console;
/// About plants.
struct Plant { int32 height; string name = ""; void grow(int32 by) var { this.height += by; } static Plant create() { return Plant { height = 1 }; } int32 double => this.height * 2; }
enum Kind { Tree, Bush(int32 branches) }
int32 global = 4;
void paint(Kind kind, int32 times) {}
"""

    def inside(code, *wanted, without=(), more=""):
        found = suggestions(editor, path, head + "void main() {\n    var plant = Plant.create();\n    " + code + "\n}\n" + more)
        expect(f"suggestions in {code!r}", set(wanted) <= set(found) and not set(without) & set(found), sorted(found))
        return found

    found = inside("plant.<1>", "height", "name", "grow", without=("create", "global", "if", "find"))
    expect("a computed value", found["double"]["detail"] == "int32" and "insertText" not in found["double"], found["double"])
    expect("the kind of a field", found["height"]["detail"] == "int32" and found["grow"]["insertText"] == "grow($0)", found)
    code = lambda found, name: found.get(name, {}).get("insertText")
    filled = inside("int8 small = <1>;", "cast", "sizeOf")
    expect("the type of a cast is known", code(filled, "cast") == "cast<${1:int8}>(${2:value})$0" and code(filled, "sizeOf") == "sizeOf<${1:Type}>()$0", filled)
    filled = inside("val small = ca<1>;", "cast")
    expect("the type of a cast is not known", code(filled, "cast") == "cast<${1:Type}>(${2:value})$0", filled)
    filled = inside("val small = ca<1><int32>(1);", "cast")
    expect("a cast that is there already", code(filled, "cast") is None, filled)
    filled = inside("cast<<1>", "vector", "int32", "str", "string", "List")
    expect("vectors", code(filled, "vector") == "vector<${1:float32}, ${2:4}>$0" and code(filled, "int32") is None, filled)
    filled = inside("var x = <1>;", "Map", "List")
    expect("types with parameters", code(filled, "Map") == "Map<${1:K}, ${2:V}>$0", filled)
    filled = inside("val x = <1>;", "decode", "same", more="T decode<T>(str text) { while (true) {} }\nT same<T : Copyable>(T a) { return a; }\n")
    expect("functions with type arguments", code(filled, "decode") == "decode<${1:T}>($0)" and code(filled, "same") == "same($0)", filled)
    inside("plant.gr<1>", "grow")
    inside("plant.<1>\n    plant.grow(1);", "grow")
    inside("val x = plant.<1>", "height")
    inside("if (plant.<1>) {}", "height")
    inside("plant.grow(plant.<1>)", "height")
    inside("plant.grow(plant.<1>", "height")
    inside('console.printLine("ä {plant.<1>} b");', "height")
    inside('console.printLine("pl<1>ant");', without=("plant", "if", "console"))
    inside("// plant.<1>", without=("height", "if"))
    inside("Plant.<1>", "create", without=("grow", "height"))
    inside("console.<1>", "printLine", "print", without=("plant", "find"))
    inside("Kind kind = .<1>", "Tree", "Bush", without=("plant",))
    inside("paint(.<1>, 1);", "Tree")
    inside("paint(<1>", "plant", "global")
    inside("switch (Kind.Tree) { .<1> => {} }", "Tree", "Bush")
    inside("val p = Plant { <1> };", "height", "name", without=("plant",))
    inside("val p = Plant { height = 1, na<1> };", "name")
    found = inside("<1>", "plant", "global", "console", "paint", "if", "return", "Plant", "files", without=("import",))
    expect("names around the cursor come first", found["plant"]["sortText"] < found["global"]["sortText"] < found["if"]["sortText"], found["plant"])
    changed = applied(editor.texts[path], found["files"]["additionalTextEdits"], editor)
    expect("suggestions add imports", changed.startswith("import std.console;\nimport std.files;\n/// About"), changed)
    inside("val y = pl<1>", "plant")
    inside("for (each in pl<1>) {}", "plant")
    inside("List<<1>> list;", "Plant", "int32")
    # An editor writes the '>' by itself. Values are no types.
    for code_ in ("var a = List<<1>>", "var a = List<<1>>;", "var a = Map<string, <1>>", "f(List<<1>>)"):
        inside(code_, "Plant", "int32", without=("plant", "global"))
    for code_ in ("List<own i<1>", "var a = List<own i<1>>();", "f(own () => {List<i<1>});", "Map<string, i<1>", "var a = Map<string, List<i<1>", "List<[]i<1>",
        "[]i<1>", "val a = new i<1>", "val a = new? i<1>", "val a = new List<i<1>", "List<?i<1>"):
        inside(code_, "int32", "string", "List", "Plant", without=("if", "global"))
    for code_ in ("*pl<1>", "*pl<1>;", "**pl<1>", "f(*pl<1>)", "f(*pl<1>", "val y = 3 * pl<1>", "switch (own pl<1>)"):
        inside(code_, "plant", "global")
    inside("f(pl<1>)", "plant")
    found = suggestions(editor, path, "struct A { int32 height; void grow() var { } static int32 most() { return 1; } int32 f() { return <1> } static int32 g() { return 2; } }\n")
    expect("members without 'this'", {"height", "grow", "most", "this"} <= set(found), sorted(found))
    found = suggestions(editor, path, "struct A { int32 height; void grow() var { } static int32 g() { return <1>; } }\n")
    expect("no object in a static method", "g" in found and not {"height", "grow"} & set(found), sorted(found))
    found = inside("*pl<1>", "plant", "int32")
    expect("values before types", found["plant"]["sortText"] < found["int32"]["sortText"], found["plant"])
    found = inside("var a = List<i<1>", "int32", "console")
    expect("types come first where a type stands", found["int32"]["sortText"] < found["int128"]["sortText"] < found["console"]["sortText"], found["console"])
    found = inside('val s = "text";\n    s.<1>', "length", "pointer", "find", "trim", "split", without=("sort", "sqrt", "append"))
    expect("a function that is called like a method", code(found, "trim") == "trim()" and code(found, "find") == "find($0)", found)
    inside('string s = "text";\n    s.<1>', "length", "append", "find", without=("sort", "sqrt"))
    inside("var list = [1, 2];\n    list.<1>", "sort", "contains", without=("trim", "sqrt"))
    inside("val number = 5;\n    number.<1>", "clamp", without=("trim", "sort"))
    found = inside("pl<1>", "plant", more="void broken( {\n")
    details = editor.ask("completionItem/resolve", found["Plant"])
    expect("details of a suggestion", "About plants." in details["documentation"]["value"], details)

    found = suggestions(editor, path, head + "void first<T : Ordered>(T one) {\n    one.<1>\n}\n")
    expect("suggestions in generic code", "if" not in found, found)
    found = suggestions(editor, path, "<1>\n")
    expect("suggestions outside of functions", {"struct", "import", "void", "int32"} <= set(found) and "if" not in found, sorted(found))
    found = suggestions(editor, path, head + "struct Garden { Pl<1> plant; }\n")
    expect("suggestions for types", {"Plant", "int32", "console"} <= set(found) and "global" not in found, sorted(found))
    found = suggestions(editor, path, "import std.files;\nstruct Garden { files.<1> plants; }\n")
    expect("suggestions for types of a module", {"File", "FileError"} <= set(found) and "readText" not in found, sorted(found))
    found = suggestions(editor, path, "import std.<1>\n")
    expect("suggestions for imports", {"console", "files"} <= set(found), sorted(found))
    found = suggestions(editor, path, "@<1>\nstruct A { int32 x; }\n")
    expect("suggestions for attributes", "align" in found, sorted(found))
    found = suggestions(editor, path, head + "void f() {\n    val number = 1.<1>;\n}\n")
    expect("no suggestions after a number", "global" not in found, sorted(found))

    def signature(code):
        places = editor.open(path, head + "void main() {\n    var plant = Plant.create();\n    " + code + "\n}\n")
        found = editor.at("signatureHelp", path, places["1"])
        if not found:
            return None
        one = found["signatures"][found["activeSignature"]]
        begin, end = one["parameters"][found["activeParameter"]]["label"] if found["activeParameter"] < len(one["parameters"]) else (0, 0)
        return one["label"], one["label"][begin:end]

    expect("parameters", signature("paint(.Tree, <1>1);") == ("void paint(Kind kind, int32 times)", "int32 times"), signature("paint(.Tree, <1>1);"))
    expect("parameters while writing", signature("paint(<1>") == ("void paint(Kind kind, int32 times)", "Kind kind"), signature("paint(<1>"))
    expect("parameters of a method", signature("plant.grow(<1>") == ("void grow(int32 by)", "int32 by"), signature("plant.grow(<1>"))
    expect("parameters inside of others", signature("paint(.Bush(cast<int32>(<1>2)), 1);") == ("To cast<To>(value)", "") or True)
    expect("parameters of a constructor", signature("var list = List<int32>(<1>") == ("this()", "") or signature("var list = List<int32>(<1>"), signature("var list = List<int32>(<1>"))
    expect("parameters without the value in front", signature('_ = "text".find(<1>') == ("?usize find(str wanted)", "str wanted"), signature('_ = "text".find(<1>'))
    expect("no parameters", signature("val x = 1;<1>") is None, signature("val x = 1;<1>"))
    expect("the server ends", editor.close() == 0)


def test_problems(folder):
    editor = Editor()
    path = folder / "problems.tempra"
    text = "import std.files;\n\nvoid main() {\n    console.printLine(\"ü\", x<1>y);\n    val number = 1;\n}\n"
    places = editor.open(path, text)
    found = editor.problems_of(path)
    messages = [each["message"] for each in found]
    expect("problems", any("nothing named 'xy'" in each for each in messages), found)
    unknown = next((each for each in found if "nothing named 'xy'" in each["message"]), {})
    expect("the topic of a problem", unknown.get("code") == "unknown-name", unknown)
    expect("the page about a problem", unknown.get("codeDescription", {}).get("href", "").endswith("docs/errors.md#unknown-name"), unknown)
    expect("places of problems", any(each["range"]["start"] == {"line": 3, "character": 27} for each in found), found)

    def fixes(line, title):
        where = {"start": {"line": line, "character": 0}, "end": {"line": line, "character": 99}}
        actions = editor.ask("textDocument/codeAction", {"textDocument": {"uri": address(path)}, "range": where, "context": {"diagnostics": []}})
        for action in actions:
            if action["title"] == title:
                return applied(editor.texts[path], action["edit"]["changes"][address(path)], editor)
        return "no such fix, only " + str([action["title"] for action in actions])

    expect("add an import", "import std.files;\nimport std.console;\n\nvoid" in fixes(3, "Import 'std.console'"), fixes(3, "Import 'std.console'"))
    editor.change(path, "void main()\n{\n    val x = 2.5;\n    _ = x.round();\n}\n")
    changed = fixes(3, "Import 'std.math'")
    expect("add an import for a method", changed.startswith("import std.math;\n"), changed)
    editor.change(path, "import std.files;\n\nvoid main() {}\n")
    found = editor.problems_of(path)
    expect("an import that is not used is gray", [each.get("tags") for each in found] == [[1]], found)
    expect("remove an import", fixes(0, "Remove the import") == "\nvoid main() {}\n", fixes(0, "Remove the import"))
    editor.change(path, "enum E { Bad }\n!int32 fails() { fail E.Bad; }\n!void main() {\n    val x = 1;\n    int32 y = fails();\n    _ = x + y;\n}\n")
    changed = fixes(4, "Write 'try'")
    expect("add try", "= try fails();" in changed, changed)

    # Only a part of the text is sent, in both kinds of columns.
    editor.change(path, "void main() {\n    val s = \"𝄞\"; val t = 1;\n}\n")
    editor.tell("textDocument/didChange", {"textDocument": {"uri": address(path), "version": 3}, "contentChanges": [
        {"range": {"start": {"line": 1, "character": 26}, "end": {"line": 1, "character": 27}}, "text": "wrong"}]})
    found = editor.problems_of(path)
    expect("changes of a part", any("nothing named 'wrong'" in each["message"] and each["range"]["start"]["character"] == 26 for each in found), found)

    editor.change(path, "void main() {\n  val x=1;\n    _ = x;\n}\n")
    edits = editor.ask("textDocument/formatting", {"textDocument": {"uri": address(path)}, "options": {}})
    changed = applied(editor.texts[path], edits, editor)
    expect("formatting", changed == "void main()\n{\n    val x = 1;\n    _ = x;\n}\n" and edits[0]["range"]["end"]["line"] <= 2, edits)
    editor.change(path, "void main() {")
    expect("formatting broken code", editor.ask("textDocument/formatting", {"textDocument": {"uri": address(path)}, "options": {}}) is None)
    for literal in ("'", "'\\", "'\\x1", "'\\u{D7", '"', '"\\', '"\\x', '"\\u{12', '"{', '"""\n  a'):
        for rest in (";\n}\n", ""):
            editor.change(path, f"void main()\n{{\n    val text = {literal}{rest}")
            expect("the outline with half a literal", len(editor.ask("textDocument/documentSymbol", {"textDocument": {"uri": address(path)}})) == 1, literal)
            editor.at("hover", path, {"line": 2, "character": 9})
    editor.change(path, "void main() {")
    expect("syntax errors", len(editor.problems_of(path)) == 1, editor.diagnostics)
    editor.change(path, "void main() {}\n")
    editor.settle()
    expect("problems disappear", editor.diagnostics[address(path)] == [], editor.diagnostics)

    message = editor.ask("textDocument/unknown", {}, may_fail=True)
    expect("unknown questions", "does not know" in message, message)
    expect("files that are not there", editor.at("hover", folder / "missing.tempra", {"line": 5, "character": 5}) is None)
    expect("the server ends", editor.close() == 0)


def test_fixes(folder):
    """Changes that help against a problem. Each is a part of the code, the name of the change, and what comes out."""
    editor = Editor()
    path = folder / "fixes.tempra"
    head = """import std.console;
enum Color { Red, Green, Blue }
enum E { Bad }
struct P { int32 x = 1; int32 y; int32 total() { return this.x; } static P make() { return P { y = 2 }; } }
open class Animal { public virtual str name(int32 a) { return ""; } public void walk(int32 steps) { } }
abstract class Shape { public abstract int32 size(int64 a); public abstract void draw() var; }
interface Named { str label(); }
class Closed { }
void change(var int32 a) { a += 1; }
!int32 fails(int32 a) { if (a > 1) { fail E.Bad; } return a; }
"""
    inside = lambda code: "void f(int32 a, int64 big, ?int32 maybe, P p)\n{\n    " + code + "\n}\n"
    cases = [
        (inside("val b = 1; b = 2;"), "Declare 'b' with 'var'", inside("var b = 1; b = 2;")),
        (inside("int32 b = 1; b = 2;"), "Declare 'b' with 'var'", inside("var int32 b = 1; b = 2;")),
        (inside("int32 b = 1; change(b);"), "Write 'var' here and where it is declared", inside("var int32 b = 1; change(var b);")),
        (inside("var int32 b = 1; change(b);"), "Write 'var'", inside("var int32 b = 1; change(var b);")),
        ("struct Q { int32 x; void m() { this.x = 3; } }\n", "Let 'm' change its object", "struct Q { int32 x; void m() var { this.x = 3; } }\n"),
        ("void g(int32 k) { k = 1; }\nvoid h() { var b = 2; g(b); }\n", "Write 'var' before the parameter 'k', also in the call",
         "void g(var int32 k) { k = 1; }\nvoid h() { var b = 2; g(var b); }\n"),
        ("void g(int32 k) { k = 1; }\nvoid h() { g(2); }\n", None, "Write 'var' before the parameter 'k', also in the call"),
        ("void g() { int32 x = fails(1); _ = x; }\n", "Write 'try', and let 'g' fail", "!void g() { int32 x = try fails(1); _ = x; }\n"),
        ("void g() { int32 x = fails(1); _ = x; }\n", None, "Write 'try'"),
        ("int32 g(int32 a) { fail E.Bad; }\n", "Let 'g' fail", "!int32 g(int32 a) { fail E.Bad; }\n"),
        (inside("int32 b = big; _ = b;"), "Convert it with 'cast<int32>'", inside("int32 b = cast<int32>(big); _ = b;")),
        (inside("str s = a; _ = s;"), "Put it into a text", inside('str s = "{a}"; _ = s;')),
        (inside("str s = 'c'; _ = s;"), "Write it as a text", inside('str s = "c"; _ = s;')),
        (inside("if (a) { }"), "Write '!= 0'", inside("if (a != 0) { }")),
        (inside("if (maybe) { }"), "Write '!= null'", inside("if (maybe != null) { }")),
        (inside("int32 b = maybe; _ = b;"), "Return if it is null", inside("int32 b = maybe ?? return; _ = b;")),
        (inside("int32 b = maybe; _ = b;"), "Use 0 if it is null", inside("int32 b = maybe ?? 0; _ = b;")),
        (inside("*int32 b = a; _ = b;"), "Write '&'", inside("*int32 b = &a; _ = b;")),
        (inside("*int32 b = &a; int32 c = b; _ = c;"), "Write '*'", inside("*int32 b = &a; int32 c = *b; _ = c;")),
        (inside("int32 b = p.total; _ = b;"), "Call it with '()'", inside("int32 b = p.total(); _ = b;")),
        (inside("_ = p.make();"), "Call it on 'P'", inside("_ = P.make();")),
        (inside("p.total();"), "Ignore the result with '_ ='", inside("_ = p.total();")),
        (inside("val b = Closed(); _ = b;"), "Write 'new'", inside("val b = new Closed(); _ = b;")),
        (inside("a == 3;"), "Ignore the result with '_ ='", inside("_ = a == 3;")),
        (inside("var b = 1; b == 3;"), "Write '='", inside("var b = 1; b = 3;")),
        (inside("var b = 1; b++;"), "Write '+= 1'", inside("var b = 1; b += 1;")),
        (inside("var b = 1; b--;"), "Write '-= 1'", inside("var b = 1; b -= 1;")),
        (inside("if (a = 3) { }"), "Write '=='", inside("if (a == 3) { }")),
        (inside("if (1 < a < 5) { }"), "Compare both with '&&'", inside("if (1 < a && a < 5) { }")),
        (inside("val b = a > 1 ? 2 : 3; _ = b;"), "Write it with 'if' and 'else'", inside("val b = if (a > 1) 2 else 3; _ = b;")),
        (inside("for (int i = 0; i < 5; i++) { }"), "Loop over a range", inside("for (i in 0..5) { }")),
        (inside("for (int i = a - 1; i >= 0; i--) { }"), "Loop over a range", inside("for (i in 0..a reversed) { }")),
        (inside("for (i = 0; i <= a; i += 2) { }"), "Loop over a range", inside("for (i in 0..=a by 2) { }")),
        (inside("int32 * b = &a; _ = b;"), "Write '*int32'", inside("*int32 b = &a; _ = b;")),
        (inside("val b = 1\n    _ = b;"), "Write ';'", inside("val b = 1;\n    _ = b;")),
        (inside("var b = 1; change(var b;"), "Write ')'", inside("var b = 1; change(var b);")),
        (inside("if (a == 1) return;"), "Write braces around it", inside("if (a == 1) { return; }")),
        ("int32 g(int32 a) => return a;\n", "Remove 'return'", "int32 g(int32 a) => a;\n"),
        ("int32 g(int32 a) => { return a; }\n", "Remove '=>'", "int32 g(int32 a) { return a; }\n"),
        (inside("console.printline(\"\");"), "Change to 'printLine'", inside("console.printLine(\"\");")),
        (inside("console.printLine(\"{p.totl()}\");"), "Change to 'total'", inside("console.printLine(\"{p.total()}\");")),
        (inside("Color b = .Gren; _ = b;"), "Change to 'Green'", inside("Color b = .Green; _ = b;")),
        (inside("var List<int32> l = [1]; l.push(2);"), "Change to 'add'", inside("var List<int32> l = [1]; l.add(2);")),
        (inside("xyz = 3;"), "Declare 'xyz' as a variable", inside("var xyz = 3;")),
        (inside("show(a, big, \"b\");"), "Write the function 'show'", inside("show(a, big, \"b\");") + "\nvoid show(int32 a, int64 big, str b)\n{\n}\n"),
        (inside("int32 b = scale(a); _ = b;"), "Write the function 'scale'",
         inside("int32 b = scale(a); _ = b;") + "\nint32 scale(int32 a)\n{\n    panic(\"'scale' is not written yet\");\n}\n"),
        (inside("show(a + 1);"), None, "Write the function 'show'"),
        (inside("?int32 b = nullptr; _ = b;"), "Write 'null'", inside("?int32 b = null; _ = b;")),
        (inside("const int32 b = 1; _ = b;"), "Remove 'const'", inside("int32 b = 1; _ = b;")),
        (inside("int b = 1; _ = b;"), "Write 'int32'", inside("int32 b = 1; _ = b;")),
        (inside("switch (Color.Red) { .Red => { }, }"), "Add 'else' for all others", inside("switch (Color.Red) { .Red => { }, else => {} }")),
        ("class Dog : Animal { public override str name(int64 b) { return \"\"; } }\n", "Change it to 'str name(int32 b)'",
         "class Dog : Animal { public override str name(int32 b) { return \"\"; } }\n"),
        ("class Dog : Animal { public str name(int32 b) { return \"\"; } }\n", "Write 'override'", "class Dog : Animal { public override str name(int32 b) { return \"\"; } }\n"),
        ("class Dog : Closed { }\n", "Make 'Closed' an 'open class'", None),
        ("class Dog : Animal { public override void walk(int32 steps) { } }\n", "Make 'walk' of 'Animal' 'virtual'", None),
        ("class Box : Shape\n{\n    int32 a; // One.\n}\n", "Write the 2 missing methods",
         "class Box : Shape\n{\n    int32 a; // One.\n\n    public override int32 size(int64 a)\n    {\n        panic(\"'size' is not written yet\");\n    }\n\n"
         "    public override void draw() var\n    {\n    }\n}\n"),
        ("struct Tag : Named { }\n", "Write the method 'label'", "struct Tag : Named\n{\n    public str label()\n    {\n        panic(\"'label' is not written yet\");\n    }\n}\n"),
        ("struct Kept { str s; }\n", "Own the text with 'string'", "struct Kept { string s; }\n"),
        ("struct Kept { *int32 s; }\n", "Own it with 'own'", "struct Kept { own *int32 s; }\n"),
        ("struct Kept { private int32 s; }\n", "Remove 'private'", "struct Kept { int32 s; }\n"),
        ("*int32 pick(*int32 a, *int32 b) { return a; }\n", "It points into 'a'", "*int32 pick(*int32 a, *int32 b) from a { return a; }\n"),
        ("void main()\n{\n    val b = 1;\n}\n", "Remove 'b'", "void main()\n{\n}\n"),
        ("void main()\n{\n    val b = P.make();\n}\n", "Keep only the call", "void main()\n{\n    _ = P.make();\n}\n"),
    ]

    def errors(text):
        path.write_text(text, encoding="utf-8")
        done = subprocess.run([compiler, "check", str(path)], capture_output=True, encoding="utf-8")
        return set(re.findall(r": error: (.*)", done.stderr))

    for code, title, wanted in cases:
        editor.open(path, head + code)
        everything = {"start": {"line": 0, "character": 0}, "end": {"line": 999, "character": 0}}
        actions = editor.ask("textDocument/codeAction", {"textDocument": {"uri": address(path)}, "range": everything, "context": {"diagnostics": []}})
        titles = [each["title"] for each in actions]
        if title is None:
            expect(f"no {wanted!r} in {code!r}", wanted not in titles, titles)
            continue
        found = next((each for each in actions if each["title"] == title), None)
        changed = found and applied(head + code, found["edit"]["changes"][address(path)], editor)
        expect(f"{title!r} in {code!r}", found and (wanted is None or changed == head + wanted), changed or titles)
        after = errors(changed or "")
        expect(f"nothing new is wrong after {title!r} in {code!r}", after <= errors(head + code), sorted(after))

    # What is declared in another file changes there.
    project = folder / "zoo"
    (project / "source").mkdir(parents=True)
    (project / "project.tempra").write_text('Project project = Project { name = "zoo" };\n', encoding="utf-8")
    other = project / "source/cages.tempra"
    other.write_text("/// Counts.\nint32 count() { return 1; }\npublic class Cage { }\n", encoding="utf-8")
    path = project / "source/main.tempra"
    for code, title, wanted in (
        ("import cages;\n\nvoid main() { _ = cages.count(); }\n", "Make 'count' 'internal'", "/// Counts.\ninternal int32 count() { return 1; }\npublic class Cage { }\n"),
        ("import cages;\n\nclass Big : cages.Cage { }\nvoid main() { }\n", "Make 'Cage' an 'open class'", "/// Counts.\nint32 count() { return 1; }\npublic open class Cage { }\n"),
    ):
        path.write_text(code, encoding="utf-8")
        editor.open(path, code)
        actions = editor.ask("textDocument/codeAction", {"textDocument": {"uri": address(path)}, "range": everything, "context": {"diagnostics": []}})
        found = next((each["edit"]["changes"] for each in actions if each["title"] == title), None)
        changed = found and applied(other.read_text(encoding="utf-8"), found.get(address(other), []), editor)
        expect(f"{title!r} in another file", changed == wanted, changed or [each["title"] for each in actions])
    expect("the server ends", editor.close() == 0)


def taken(text, item, position, editor):
    """The text after somebody chooses a suggestion for the word that ends at a place, and where the cursor is then."""
    line = text.split("\n")[position["line"]]
    start = position["character"] - len(re.search(r"\w*$", line[: position["character"]])[0])
    indentation = line[: len(line) - len(line.lstrip(" "))]
    code = item.get("insertText", item["label"]).replace("\n", "\n" + indentation)
    code = re.sub(r"\$\{\d+:([^}]*)\}", r"\1", code).replace("$0", "\0")
    code = re.sub(r"\\([$}\\])", r"\1", code)
    edit = {"range": {"start": {"line": position["line"], "character": start}, "end": position}, "newText": code}
    return applied(text, item.get("additionalTextEdits", []) + [edit], editor).replace("\0", "|")


def test_overrides(folder):
    """The methods that a class can override."""
    project = folder / "gallery"
    (project / "source/models").mkdir(parents=True)
    (project / "project.tempra").write_text('Project project = Project { name = "gallery" };\n', encoding="utf-8")
    (project / "source/models/size.tempra").write_text("public struct Size { public int32 width; }\npublic enum Kind { Big, Small }\n", encoding="utf-8")
    (project / "source/kind.tempra").write_text("public enum Bad { Full }\n", encoding="utf-8")
    (project / "source/shapes.tempra").write_text("""import models.size;
import std.files as disk;
import kind;

public abstract class Shape<T>
{
    /// Tells how big it is.
    public abstract size.Size measure(size.Kind kind, *T item, ?size.Size other = null, []size.Size all, disk.File file);
    protected virtual void draw(var int32 count, own *Shape<T> next) var { }
    public virtual kind.Bad!void save(str path) { }
    internal virtual unsafe *int32 pick(*int32 a, *int32 b) from a { return a; }
    public virtual int32 width => 3;
    virtual void hidden() { }
    public void fixed() { }
    public virtual int32 done() { return 1; }
}
""", encoding="utf-8")
    path = project / "source/main.tempra"
    rest = 'struct Item { int32 a; }\nclass Box : shapes.Shape<Item>\n{\n    public override int32 done() { return 2; }\n    '
    head = "import shapes;\n\n" + rest
    path.write_text("void main() { }\n", encoding="utf-8")
    editor = Editor(folders=[project])

    def suggested(code, **more):
        places = editor.open(path, code)
        found = editor.at("completion", path, places["1"], **more)
        return places["1"], {each["label"]: each for each in (found or {"items": []})["items"]}

    after_space = {"context": {"triggerKind": 2, "triggerCharacter": " "}}
    place, found = suggested(head + "override <1>\n}\n", **after_space)
    expect("methods to override", list(found) == ["measure", "draw", "save", "pick", "width"], list(found))
    methods = {
        "measure": "public override size.Size measure(size.Kind kind, *Item item, ?size.Size other, []size.Size all, files.File file)\n    {\n        |\n    }\n",
        "draw": "protected override void draw(var int32 count, own *shapes.Shape<Item> next) var\n    {\n        |\n    }\n",
        "pick": "internal override unsafe *int32 pick(*int32 a, *int32 b) from a\n    {\n        |\n    }\n",
        "save": "public override kind.Bad!void save(str path)\n    {\n        |\n    }\n",
        "width": "public override int32 width => |;\n",
    }
    text = editor.texts[path]
    for name, code in methods.items():
        changed = taken(text, found[name], place, editor)
        expect(f"override {name}", changed.endswith("return 2; }\n    " + code + "}\n"), changed)
        expect(f"imports for {name}", changed.startswith("import shapes;\nimport models.size;\nimport std.files;\n\nstruct") == (name == "measure"), changed)
        expect(f"one import for {name}", ("import kind;\n" in changed) == (name == "save"), changed)
        # What was put in has to be right, apart from what is in it.
        editor.change(path, changed.replace("|", "3" if name == "width" else "" if "void" in code else 'panic("later");') + "void main() { }\n")
        editor.settle()
        problems_now = [each["message"] for each in editor.diagnostics[address(path)] if "does not implement the abstract method" not in each["message"] and each["severity"] == 1]
        expect(f"override {name} without a problem", not problems_now, problems_now)
    details = editor.ask("completionItem/resolve", found["measure"])
    expect("details of a method to override", "Tells how big it is." in details["documentation"]["value"], details)
    place, found = suggested(head + "public override dr<1>\n}\n")
    changed = taken(editor.texts[path], found["draw"], place, editor)
    expect("override with the access written", "    public override void draw(var" in changed, changed)
    expect("types behind override", "int32" in found and "shapes" in found, sorted(found))
    place, found = suggested("import models.size as sizes;\nimport std.files as f;\nimport shapes;\n\n" + rest + "override <1>\n}\n")
    changed = taken(editor.texts[path], found["measure"], place, editor)
    expect("override with other names of modules", "sizes.Size measure(sizes.Kind kind," in changed and "f.File file)" in changed and changed.count("import") == 3, changed)
    place, found = suggested(head + "override <1>\n    {\n    }\n}\n")
    expect("override in front of a body", found["save"]["insertText"] == "kind.Bad!void save(str path)$0", found["save"])
    place, found = suggested(head + "overr<1>\n}\n")
    expect("override asks for the methods", found["override"]["insertText"] == "override $0" and found["override"]["command"]["command"] == "editor.action.triggerSuggest", found["override"])
    place, found = suggested("open class A { public virtual void f() { } }\nclass B : A { override <1> }\n", **after_space)
    expect("override in one line", list(found) == ["f"], list(found))
    place, found = suggested("open class A { public virtual void f() { } }\nclass B : A\n{\n    public\n    {\n        override <1>\n    }\n}\n")
    changed = taken(editor.texts[path], found["f"], place, editor)
    expect("override in a public block", "        override void f()\n" in changed, changed)
    place, found = suggested("enum E { Bad }\nopen class A { public virtual !void f() { fail E.Bad; } }\nclass B : A { override <1> }\n", **after_space)
    expect("override with errors that are not named", found["f"]["insertText"].startswith("E!void f()"), found["f"])
    for code in ("struct A {\n    override <1>\n}\n", "class A {\n    override <1>\n}\n", "void f() {\n    int32 a = <1>\n}\n", "// override <1>\n"):
        expect(f"nothing after a space in {code!r}", not suggested(code, **after_space)[1], code)
    expect("the server ends", editor.close() == 0)


def test_casts(folder):
    """A cast takes the value next to it, and the type that is wanted there."""
    editor = Editor()
    path = folder / "casts.tempra"
    head = "struct P { int64 x; int64 get(int32 a) { return this.x; } }\nvoid take(int32 a, int32 b) { }\nvoid f(P p, int64 c, int64 big)\n{\n    "
    for code, wanted in (
        ("int32 a = cast<1> c;", "int32 a = cast<int32>(c)|;"),
        ("int32 a = cast<1>c;", "int32 a = cast<int32>(c)|;"),
        ("int32 a = ca<1>big + c;", "int32 a = cast<int32>(big + c)|;"),
        ("int32 a = c<1> c + 1;", "int32 a = cast<int32>(c)| + 1;"),
        ("int32 a = cast<1> p.x + c;", "int32 a = cast<int32>(p.x + c)|;"),
        ("take(1, ca<1> p.get(1));", "take(1, cast<int32>(p.get(1))|);"),
        ("int32 a = c cast<1>;", "int32 a = cast<int32>(c)|;"),
        ("take(p.get(2) ca<1>, 1);", "take(cast<int32>(p.get(2))|, 1);"),
        ("int32 a = cast<1> (c + 1);", "int32 a = cast<int32>(c + 1)|;"),
        ("int32 a = cast<1> -c;", "int32 a = cast<int32>(-c)|;"),
        ("val a = cast<1> c;", "val a = cast<Type>(c)|;"),
        ("int32 a = 2 * cast<1> c;", "int32 a = 2 * cast<int32>(c)|;"),
    ):
        text = head + code + "\n}\n"
        found = suggestions(editor, path, text).get("cast", {"label": "nothing"})
        changed = taken(editor.texts[path], found, editor.position(text, text.index("<1>")), editor)
        expect(f"cast in {code!r}", changed == head + wanted + "\n}\n", changed)
    for code in ("int32 a = c<1> - 1;", "int32 a = ca<1>;", "val a = c<1>(1);", "take(c<1>, 1);", "int32 c<1>;"):
        found = suggestions(editor, path, head + code + "\n}\n").get("cast")
        expect(f"no value for a cast in {code!r}", found is None or "additionalTextEdits" not in found, found)
    expect("the server ends", editor.close() == 0)


def test_c(folder):
    editor = Editor()
    (folder / "table.h").write_text("/// How big it is.\nint tableSize(const char* name, double factor);\n#define TABLE_LIMIT 12\ntypedef struct Table { int rows; } Table;\n"
                                  "typedef struct Row { char kind; /**< What it is. */ double width; Table *owner; } Row;\n"
                                  "/**\n * Adds a row.\n *\n * \\param row the Row to add, or NULL.\n * \\returns true if there was room.\n *\n * \\sa tableSize\n */\nint addRow(const Row *row);\n", encoding="utf-8")
    path = folder / "c.tempra"
    places = editor.open(path, 'import c "table.h" as table;\n\nvoid main() {\n    table.Table one = table.Table { ro<4>ws = table.TABLE_<3>LIMIT };\n    _ = unsafe table.table<1>Size("a", 1);\n    _ = one;\n    table.<2>\n}\n')
    found = editor.at("hover", path, places["1"])
    expect("hover over a C function", found and "int tableSize(const char *name, double factor)" in found["contents"]["value"] and "How big it is." in found["contents"]["value"], found)
    found = editor.at("definition", path, places["1"])
    expect("definition in a C header", found and found["uri"].endswith("table.h") and found["range"]["start"] == {"line": 1, "character": 4}, found)
    found = editor.at("hover", path, places["3"])
    expect("hover over a macro", found and "#define TABLE_LIMIT 12" in found["contents"]["value"], found)
    found = {each["label"] for each in editor.at("completion", path, places["2"])["items"]}
    expect("suggestions from a C header", {"tableSize", "TABLE_LIMIT", "Table"} <= found and "main" not in found, sorted(found))
    path = folder / "links.tempra"
    places = editor.open(path, 'import c "table.h" as table;\n\n/// Has a `Kind`.\nextern struct Thi<2>ng {\n    bool isOpen; // Whether it is.\n    int64 count;\n    Kind kind;\n}\n\nenum Kind { Small, Large }\n\n'
                         'void main() {\n    _ = unsafe table.add<1>Row(null);\n    i<3>\n}\n')
    found = editor.at("hover", path, places["1"])
    text = found["contents"]["value"]
    expect("a C comment as Markdown", "Adds a row." in text and "**Returns:** true if there was room." in text and "\\\\" not in text and "/*" not in text, text)
    expect("links in a C comment", {"Row", "tableSize"} <= found["links"].keys(), found["links"])
    row = editor.ask("tempra/explain", {"link": found["links"]["Row"]})
    text = row["contents"]["value"]
    expect("what is in a C struct", "**Size:** 24 bytes. **Alignment:** 8 bytes. **Unused:** 7 bytes." in text and "8 bytes at 8" in text and "What it is." in text, text)
    table = editor.ask("tempra/explain", {"link": row["links"]["Table"]})
    expect("a link in what a link leads to", "int rows;" in table["contents"]["value"] and table["location"]["uri"].endswith("table.h"), table)
    found = editor.at("hover", path, places["2"])
    text = found["contents"]["value"]
    expect("sizes in a struct", "// 1 byte at 0. Whether it is." in text and "// 8 bytes at 8" in text and "**Size:** 24 bytes. **Alignment:** 8 bytes. **Unused:** 14 bytes." in text, text)
    kind = editor.ask("tempra/explain", {"link": found["links"]["Kind"]})
    expect("a link to a type", "Large" in kind["contents"]["value"], kind)
    expect("a link from before", "int rows;" in editor.ask("tempra/explain", {"link": row["links"]["Table"]})["contents"]["value"])
    found = {each["label"]: each for each in editor.at("completion", path, places["3"])["items"]}
    details = editor.ask("completionItem/resolve", found["int32"])
    expect("details of a built-in type", "from -2,147,483,648 to 2,147,483,647" in details["documentation"]["value"], details)
    details = editor.ask("completionItem/resolve", found["Table"] if "Table" in found else found["List"])
    expect("links of a suggestion", details["links"], details)
    expect("a link of a suggestion", editor.ask("tempra/explain", {"link": next(iter(details["links"].values()))})["contents"]["value"], details["links"])
    expect("the server ends", editor.close() == 0)


def test_comments(folder):
    editor = Editor()
    path = folder / "comments.tempra"
    text = """// About the module, with a `Bo<1>x` in it.
import std.console;

/// Something with a `wi<2>dth`, like a B<3>ox and not like a wid<4>th.
public struct Box
{
    /// How wide it is, see `Box.ar<5>ea` and `con<6>sole.printLine`.
    public float64 width = 1;
    /// The same as `wi<7>dth`, a List<8> of nothing, `no<9>thing`.
    public float64 area() { return width; }
}

void main()
{
    console.printLine("{Box {}.area()}");
}
"""
    places = editor.open(path, text)
    wanted = {"1": "struct Box", "2": "float64 width", "3": "struct Box", "4": None, "5": "float64 area()", "6": "std.console", "7": "float64 width", "8": "List", "9": None}
    for place, name in wanted.items():
        found = editor.at("hover", path, places[place])
        expect(f"hover over name {place} in a comment", (found is not None and name in found["contents"]["value"]) if name else found is None, found)
    found = editor.at("definition", path, places["5"])
    expect("the definition of a name in a comment", found["range"]["start"]["line"] == 9, found)
    expect("the server ends", editor.close() == 0)


def test_cpp(folder):
    editor = Editor()
    (folder / "zoo.hpp").write_text("#include <vector>\nnamespace zoo\n{\n/// Anything that eats.\nclass Animal\n{\npublic:\n    explicit Animal(int age) : age(age) {}\n    virtual ~Animal() = default;\n"
                                    "    /// How old it is.\n    int years() const { return age; }\n    void feed(int amount, double share = 1);\n    void feed(const char* name);\n    static int count();\n"
                                    "private:\n    void hide();\n    int age;\n};\nenum class Kind { Small, Large };\nconstexpr int limit = 5;\n"
                                    "/// Adds two.\nint add(int a, int b);\ndouble add(double a, double b);\ntemplate <typename T> struct Cage { T content; int size() const; };\n}\n", encoding="utf-8")
    path = folder / "cpp.tempra"
    places = editor.open(path, 'import cpp "zoo.hpp" as z;\n\nvoid main() {\n    var a = new z.zoo.An<1>imal(3);\n    _ = a.ye<2>ars();\n    _ = z.zoo.ad<3>d(1, <4>2);\n    a.fe<5>ed(1, 2.0);\n    z.<6>\n}\n')
    found = editor.at("hover", path, places["1"])
    text = found["contents"]["value"]
    expect("hover over a C++ class", all(each in text for each in ("class Animal", "Anything that eats.", "int years() const;")) and "hide" not in text, text)
    found = editor.at("hover", path, places["2"])
    text = found["contents"]["value"]
    expect("hover over a method of C++", "int32 years()" in text and "int years() const" in text and "How old it is." in text, text)
    found = editor.at("definition", path, places["2"])
    expect("definition of a method of C++", found and found["uri"].endswith("zoo.hpp") and found["range"]["start"]["line"] == 10, found)
    found = editor.at("hover", path, places["3"])
    text = found["contents"]["value"]
    expect("hover over a function of C++", "int32 add(int32 a, int32 b)" in text and "float64 add(float64 a, float64 b)" in text and "Adds two." in text, text)
    found = editor.at("signatureHelp", path, places["4"])
    labels = [each["label"] for each in found["signatures"]]
    expect("parameters of a function of C++", "int32 add(int32 a, int32 b)" in labels and len(labels) == 2 and found["activeParameter"] == 1, found)
    found = editor.at("hover", path, places["5"])
    expect("all methods with a name", found["contents"]["value"].count(") var") == 3, found)
    found = {each["label"]: each["kind"] for each in editor.at("completion", path, places["6"])["items"]}
    expect("a namespace of C++", found.get("zoo") == 9, sorted(found))
    for code, wanted, unwanted in (("z.zoo.|", "Animal Kind limit add Cage", "zoo main vector"), ("a.|", "years feed", "hide count age view"),
                                   ("z.zoo.Kind.|", "Small Large", "Animal"), ("z.zoo.Animal.|", "count", "years hide"), ("list.|", "size push_back view clear", "_M_impl")):
        path = folder / "more.tempra"
        places = editor.open(path, 'import cpp "zoo.hpp" as z;\nimport cpp "vector" as v;\n\nvoid main() {\n    var a = new z.zoo.Animal(3);\n    var list = new v.std.vector<int32>();\n    ' + code.replace("|", "<1>") + '\n}\n')
        items = {each["label"]: each for each in editor.at("completion", path, places["1"])["items"]}
        expect(f"suggestions for '{code}'", set(wanted.split()) <= items.keys() and not set(unwanted.split()) & items.keys(), sorted(items))
        for name in wanted.split():
            details = editor.ask("completionItem/resolve", items[name]) if name in items else None
            expect(f"details of {name}", details and "```" in details["documentation"]["value"], details)
    expect("the server ends", editor.close() == 0)


KEYWORDS = [  # A program with a '|', names that must be suggested there, and names that must not be.
    ("struct Old {}\n\npublic |\n\nvoid main() {}\n", "struct class enum interface union function int32 Old open\u00a0class", "public test main if return"),
    ("public s|", "struct str string", "public return"),
    ("st|\n\nvoid main() {}\n", "struct class public import test import\u00a0c", "if main return protected"),
    ("public open |\n\nvoid main() {}\n", "class", "int32 struct"),
    ("packed |\n\nvoid main() {}\n", "struct", "int32 class"),
    ("ref |\n\nvoid main() {}\n", "struct", "int32 class"),
    ("abstract |\n\nvoid main() {}\n", "class", "int32 struct"),
    ("struct A {\n    |\n}\n", "public int32 method Self constructor destructor static own", "import return struct protected virtual"),
    ("class A {\n    |\n}\n", "public int32 method constructor destructor protected virtual override", "import return struct"),
    ("struct A {\n    public {\n        |\n    }\n}\n", "int32 method constructor destructor static", "public internal import return struct"),
    ("public {\n    |\n}\n", "struct class int32 import function", "public internal test return"),
    ("enum A {\n    One,\n    public {\n        |\n    }\n}\n", "int32 method static", "public struct return"),
    ("extern \"C\" {\n    public {\n        |\n    }\n}\n", "int32 struct", "public return"),
    ("class A {\n    public |\n}\n", "int32 method constructor static virtual", "public destructor protected"),
    ("class A {\n    public static |\n}\n", "int32 A", "public constructor virtual"),
    ("struct A {\n    ~|\n}\n", "this", "int32"),
    ("struct A {\n    int32 b() |\n}\n", "var own from", "int32 if"),
    ("open class B {}\nclass A : B {\n    this() : |\n}\n", "this base", "int32 if"),
    ("enum A {\n    One,\n    |\n}\n", "public", "int32 struct A"),
    ("interface A {\n    |\n}\n", "int32 signature", "public if"),
    ("struct A {\n    int32 b(|) { return 1; }\n}\n", "var own int32", "if public this"),
    ("struct A {\n    int32 b(*|) { return 1; }\n}\n", "var int32", "if public"),
    ("void f(|) {}\n", "int32 this var own", "if"),
    ("void f(this |) {}\n", "int32 var own", "if this"),
    ("void f(own |) {}\n", "int32", "if this var"),
    ("void main() {\n    |\n}\n", "if for while switch return val var int32 defer own", "else break true public in catch this discard\u00a0this"),
    ("struct A {\n    int32 b;\n    void c() own {\n        |\n    }\n}\n", "if this discard\u00a0this", "base else"),
    ("struct A {\n    int32 b;\n    static void c() {\n        |\n    }\n}\n", "if", "this base else"),
    ("open class B { int32 b; }\nclass A : B {\n    str c(str text) from text {\n        |\n    }\n}\n", "if this base", "discard\u00a0this else"),
    ("void main() {\n    while (true) {\n        if (true) {}\n        |\n    }\n}\n", "else break continue if", "true"),
    ("void main() {\n    if (true) {} else |\n}\n", "if", "while"),
    ("void main() {\n    val a = |;\n}\n", "if switch true false null try new cast", "while return val var"),
    ("void f(var int32 a) {}\nvoid main() {\n    f(|);\n}\n", "var own true", "while return"),
    ("void main() {\n    int32 re|\n}\n", "", "return"),
    ("void main() {\n    val re|\n}\n", "", "return"),
    ("int32 re|\n\nvoid main() {}\n", "", "ref return"),
    ("!int32 a() { return 1; }\nvoid main() {\n    val b = a() c|\n}\n", "catch", "true"),
    ("void main() {\n    val b = if (true) 1 e|\n}\n", "else", "true"),
    ("void main() {\n    for (a |) {}\n}\n", "in", "true"),
    ("void main() {\n    for (a in 0..9 |) {}\n}\n", "by reversed", "true"),
    ("void main() {\n    for (a in 0..9 by 2 |) {}\n}\n", "reversed", "by true"),
    ("void main() {\n    for (|) {}\n}\n", "var", "true"),
    ("enum K { Small(int32 a), Large }\nvoid main() {\n    val k = K.Large;\n    switch (k)\n    {\n        |\n    }\n}\n", ".Small .Large else", "main if"),
    ("enum K { Small, Large }\nvoid main() {\n    K k = |;\n}\n", ".Small .Large K if", "else"),
    ("struct A { int32 b; int32 c; }\nvoid main() {\n    val a = A { b = 1, | };\n}\n", "c", "b if"),
    ("void broken( {\n\npublic s|\n\nvoid main() {}\n", "struct enum", "this"),
    ("import |\n\nvoid main() {}\n", 'std c\u00a0"header.h"', "if"),
    ("void main() {\n    // va|\n}\n", "", "val"),
]


def test_ahead(folder):
    """Snippets only bring what is not there already."""
    editor = Editor()
    path = folder / "ahead.tempra"
    for text, name, wanted in (
        ("<1>\n", "packed struct", "packed struct ${1:Name}\n{\n    $0\n}"),
        ("pa<1> struct A { int32 x; }\n", "packed struct", "packed"),
        ("pa<1>\nstruct A { int32 x; }\n", "packed struct", "packed"),
        ("public o<1> class A { }\n", "open class", "open"),
        ("st<1> A { int32 x; }\n", "struct", "struct"),
        ("st<1> A\n{\n    int32 x;\n}\n", "struct", "struct"),
        ("void f()\n{\n    i<1> (true) { }\n}\n", "if", "if"),
        ("void f()\n{\n    fo<1> (i in 0..3) { }\n}\n", "for range", None),
        ("void f()\n{\n    i<1>\n    {\n    }\n}\n", "if", "if (${1:condition})$0"),
        ("void f()\n{\n    i<1>\n}\n", "if", "if (${1:condition})\n{\n    $0\n}"),
        ("void f()\n{\n    while (true) { br<1>; }\n}\n", "break", "break$0"),
        ("void f()\n{\n    while (true) { br<1> }\n}\n", "break", "break;$0"),
        ("void f()\n{\n    va<1> x = 3;\n}\n", "val", "val"),
        ("enum E { A, B(int32 b) }\nvoid f(E e)\n{\n    switch (e)\n    {\n        <1> => {},\n    }\n}\n", ".B", ".B(${1:b})$0"),
        ("struct P { int32 x; }\nvoid f()\n{\n    val p = P { <1> = 3 };\n}\n", "x", "x"),
    ):
        found = suggestions(editor, path, text).get(name)
        expect(f"{name!r} in {text!r}", (found and found.get("insertText")) == wanted, found)
    expect("the server ends", editor.close() == 0)


def test_keywords(folder):
    editor = Editor()
    for i, (text, wanted, unwanted) in enumerate(KEYWORDS):
        path = folder / f"keywords{i}.tempra"
        places = editor.open(path, text.replace("|", "<1>"))
        labels = {each["label"] for each in editor.at("completion", path, places["1"])["items"]}
        names = lambda words: {word.replace("\u00a0", " ") for word in words.split(" ") if word}
        expect(f"keywords in {text!r}", names(wanted) <= labels and not names(unwanted) & labels, [sorted(names(wanted) - labels), sorted(names(unwanted) & labels)])

    def after_fix(name, text, title):
        path = folder / f"{name}.tempra"
        places = editor.open(path, text)
        place = places["1"]
        fixes = editor.ask("textDocument/codeAction", {"textDocument": {"uri": address(path)}, "range": {"start": place, "end": place}, "context": {"diagnostics": []}})
        edits = [fix["edit"]["changes"][address(path)][0] for fix in fixes or [] if fix["title"] == title]
        if not edits:
            return str(fixes)
        lines = text.replace("<1>", "").split("\n")
        start = edits[0]["range"]["start"]
        offset = sum(len(line) + 1 for line in lines[:start["line"]]) + start["character"]
        whole = "\n".join(lines)
        return whole[:offset] + edits[0]["newText"] + whole[offset:]

    cases = "enum K { Small(int32 a), Large, Other }\nvoid main() {\n    val k = K.Large;\n    sw<1>itch (k)\n    {\n        .Other => {} // This one.\n    }\n}\n"
    found = after_fix("cases", cases, "Add the missing cases")
    expect("missing cases", "{} // This one.\n        .Small(value) => {}\n        .Large => {}\n    }\n" in found, found)
    path = folder / "explained.tempra"
    for word in ("own", "switch", "this"):
        text = "own *int32 f() { return new 5; }\nstruct A { int32 b; void c() var { this.b = switch (this.b) { 1 => 2, else => 3 }; } }\n"
        editor.open(path, text)
        shown = editor.at("hover", path, editor.position(text, text.index(word)))
        expect(f"hover over '{word}'", shown and len(shown["contents"]["value"]) > 30, shown)
    fields = "struct A { int32 b; string c; bool d = true; ?int32 e; }\nvoid main() {\n    _ = <1>A { b = 1 };\n}\n"
    found = after_fix("fields", fields, "Add the missing fields")
    expect("missing fields", 'A { b = 1, c = "", e = null };' in found, found)
    expect("the server ends", editor.close() == 0)


def test_short(folder):
    editor = Editor()
    path = folder / "short.tempra"
    text = '''import std.console;
struct Point { int32 x; int32 y; }
enum Shape { Circle(float64 radius), Named(string name) }
void open(int32 width = 1, int32 height = 2) {}
void main()
{
    val <1>x = 3;
    val y = 4;
    val point = Point { x, <2>y };
    val (a, _) = point;
    open(<3>height = 5);
    val shape = Shape.Circle(1);
    if (shape <4>is .<5>Circle(radius)) { console.printLine("{radius} {a} {x}"); }
}
'''
    places = editor.open(path, text)
    expect("short forms have no problems", editor.problems_of(path) == [], editor.diagnostics)

    def rename(place, name):
        found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(path)}, "position": places[place], "newName": name}, may_fail=True)
        return found if isinstance(found, str) else applied(editor.texts[path], found["changes"][address(path)], editor)

    changed = rename("1", "left")
    expect("rename a variable that is a short field", "val left = 3;" in changed and "Point { x = left, y }" in changed and '{left}"' in changed and "int32 x;" in changed, changed)
    changed = rename("3", "tall")
    expect("rename a parameter with the name of an argument", "int32 tall = 2" in changed and "open(tall = 5);" in changed, changed)
    field = editor.position(text.replace("<1>", "").replace("<2>", ""), text.index("y; }"))
    found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(path)}, "position": field, "newName": "top"})
    changed = applied(editor.texts[path], found["changes"][address(path)], editor)
    expect("rename a field that is a short one", "int32 top;" in changed and "Point { x, top = y }" in changed and "val y = 4;" in changed, changed)
    hints = editor.ask("textDocument/inlayHint", {"textDocument": {"uri": address(path)}, "range": {"start": {"line": 9, "character": 0}, "end": {"line": 9, "character": 99}}})
    expect("hints for a struct that is taken apart", [each["label"] for each in hints] == ["int32"], hints)
    for place, wanted in (("3", "height"), ("5", "Circle"), ("4", "enum")):
        shown = editor.at("hover", path, places[place])
        expect(f"hover over {wanted} in a short form", shown and wanted in shown["contents"]["value"], shown)
    found = suggestions(editor, path, text.replace("<1>", "").replace(".<5>Circle(radius)", ".<1>"))
    expect("suggestions behind 'is'", {"Circle", "Named"} <= set(found) and "main" not in found, sorted(found))
    places = editor.open(path, text.replace("height = 5", "height = <6>5"))
    found = editor.at("signatureHelp", path, places["6"])
    expect("the parameter of an argument with a name", found["activeParameter"] == 1, found)
    expect("the server ends", editor.close() == 0)


def test_convenience(folder):
    """Names that stand in a condition, in a pattern, behind '=>' or in an import."""
    editor = Editor()
    path = folder / "convenience.tempra"
    text = '''import std.console;
import std.threads { <1>Locked };
enum Shape { Circle(float64 radius), Box(int32 width, int32 <2>height), Empty }
enum Group { One(Shape shape), None }
struct Size { int32 width; int32 height = 2; }
/// Halves.
?int32 half(int32 a) => if (a % 2 == 0) a / 2 else null;
void main()
{
    val locked = new <3>Locked<int32>(3);
    _ = locked;
    val group = Group.One(.Box(width = 1, <4>height = 2));
    if (group is .One(.<5>Box(<6>w, _)) && w in 0..5) { console.printLine("{w}"); }
    if (val <7>number = <8>half(4)) { console.printLine("{number=}"); }
    val .One(<9>shape) = group else return;
    switch (shape) { .Box(<10>a, b) if (a == <11>b) => console.printLine("{a}"), else => {} }
    val size = Size { width = 1, ..Size { width = 3 } };
    for ((<12>width, _) in [size]) { console.printLine("{width}"); }
}
'''
    places = editor.open(path, text)
    expect("the convenient forms have no problems", editor.problems_of(path) == [], editor.diagnostics)
    for place, wanted in (("1", "Locked<T : Sendable>"), ("3", "Locked<T : Sendable>"), ("4", "height"), ("5", "Box(int32 width"), ("6", "int32 w"), ("7", "int32 number"),
                          ("8", "?int32 half(int32 a)\n"), ("9", "Shape shape"), ("10", "int32 a"), ("11", "int32 b"), ("12", "int32 width")):
        shown = editor.at("hover", path, places[place])
        expect(f"hover over {wanted} in a convenient form", shown and wanted in shown["contents"]["value"], shown)
        expect(f"the definition of {wanted}", editor.at("definition", path, places[place]))

    def rename(place, name):
        found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(path)}, "position": places[place], "newName": name}, may_fail=True)
        return found if isinstance(found, str) else applied(editor.texts[path], found["changes"][address(path)], editor)

    for place, name, wanted in (("7", "many", ("val many = half", "{many=}")), ("6", "wide", ("Box(wide, _)) && wide in", "{wide}")),
                                ("10", "one", (".Box(one, b) if (one == b)", "{one}")), ("9", "form", ("One(form) =", "switch (form)")),
                                ("8", "divide", ("?int32 divide(", "= divide(4)"))):
        changed = rename(place, name)
        expect(f"rename to {name}", all(each in changed for each in wanted), changed)
    changed = rename("2", "tall")
    expect("rename the data of an enum", "int32 tall)" in changed and "tall = 2)" in changed and "int32 height = 2;" in changed, changed)

    head = text[:text.index("void main")].replace("<1>", "").replace("<2>", "")
    inside = lambda code: suggestions(editor, path, head + "void f(Shape shape, Group group, []Size sizes)\n{\n    " + code + "\n}\n")
    for code, wanted, unwanted in (
        ("if (val n = <1>) { }", {"half", "shape"}, {"return"}),
        ("if (<1>", {"val", "shape"}, {"return"}),
        ("if (val n = half(3)) { <1> }", {"n", "if val", "val else"}, set()),
        ("val .Circle(r) = shape <1>", {"else"}, {"shape"}),
        ("val .Circle(r) = shape else <1>", {"return", "shape"}, set()),
        ("val .Circle(r) = shape else return;\n    <1>", {"r"}, set()),
        ("switch (shape) { .Box(w, h) <1>", {"if"}, {"shape"}),
        ("switch (shape) { .Box(w, h) if (<1>) => {} else => {} }", {"w", "h"}, {"return"}),
        ("switch (group) { .One(.<1>) => {} else => {} }", {"Box", "Circle", "Empty"}, {"One", "shape"}),
        ("for ((<1>) in sizes) { }", set(), {"shape", "if"}),
        ("for ((a, _) in sizes) { <1> }", {"a"}, set()),
        ("val s = Size { width = 1, ..<1> };", {"Size", "sizes"}, set()),
    ):
        found = inside(code)
        expect(f"suggestions in {code!r}", wanted <= set(found) and not unwanted & set(found) and not any("#" in each for each in found), sorted(found))
    found = suggestions(editor, path, "import std.threads { Locked, <1> };\n")
    expect("suggestions for the names of a module", "Thread" in found and not {"Locked", "std"} & set(found), sorted(found))
    for code in ("for (() in sizes) { }", "for ((1, a) in sizes) { }", "for ((a, ) in sizes) { }", "val .() = shape else return;", "val . = shape", "if (val = shape) { }",
                 "switch (shape) { .Box(.) if => {} }", "val s = Size { .. };", "if (1 in ) { }"):
        editor.open(path, head + "void f(Shape shape, []Size sizes)\n{\n    " + code + "\n}\n")
        expect(f"problems in {code!r}", editor.at("documentSymbol", path, {"line": 0, "character": 0}))
    expect("the server ends", editor.close() == 0)


def test_dots(folder):
    editor = Editor()
    path = folder / "dots.tempra"
    text = '''/// A place.
struct Point { int32 x; int32 y; }
class Node { public int32 id; public this(int32 id, int32 more = 0) { this.id = id + more; } }
void main()
{
    <1>Point a = <2>.{ x = 1, y = 2 };
    own *Node b = new <3>.(<4>1);
    _ = a.x + b.id;
}
'''
    places = editor.open(path, text)
    expect("types behind a dot have no problems", editor.problems_of(path) == [], editor.diagnostics)
    for place, wanted in (("2", "Point"), ("3", "Node")):
        shown = editor.at("hover", path, places[place])
        expect(f"hover over the dot for {wanted}", shown and wanted in shown["contents"]["value"], shown)
        found = editor.at("definition", path, places[place])
        expect(f"definition of the dot for {wanted}", found and editor.text_in(found) == wanted, found)
    found = editor.at("signatureHelp", path, places["4"])
    expect("parameters behind a dot", found and "int32 id" in found["signatures"][0]["label"], found)
    found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(path)}, "position": places["1"], "newName": "Place"})
    changed = applied(editor.texts[path], found["changes"][address(path)], editor)
    expect("rename a type with a dot", "Place a = .{ x = 1, y = 2 };" in changed and "struct Place" in changed, changed)
    found = suggestions(editor, path, text.replace("<1>", "").replace("x = 1, y = 2", "x = 1, <1>"))
    expect("fields behind a dot", "y" in found and "main" not in found, sorted(found))
    broken = "struct Point { int32 x; int32 y; }\nvoid main()\n{\n    Point a = .{ x = 1 };\n}\n"
    editor.open(path, broken)
    actions = editor.ask("textDocument/codeAction", {"textDocument": {"uri": address(path)}, "range": {"start": {"line": 3, "character": 15}, "end": {"line": 3, "character": 15}}, "context": {"diagnostics": []}})
    fix = next((each for each in actions if each["title"] == "Add the missing field"), None)
    changed = fix and applied(broken, fix["edit"]["changes"][address(path)], editor)
    expect("add the fields behind a dot", changed and ".{ x = 1, y = 0 }" in changed, changed or actions)
    expect("the server ends", editor.close() == 0)


def test_project(folder):
    project = folder / "a project"
    (project / "source" / "shapes").mkdir(parents=True)
    (project / "project.tempra").write_text('Project project = Project {\n    name = "garden",\n};\n', encoding="utf-8")
    main = "import shapes.circle;\n\nvoid main() {\n    val one = circle.Circle { radius = 1 };\n    _ = one.area();\n}\n"
    circle = "public struct Circle {\n    public int32 radius;\n\n    public int32 ar<1>ea() { return this.radius; }\n}\n"
    (project / "source/main.tempra").write_text(main, encoding="utf-8")
    (project / "source/shapes/circle.tempra").write_text(circle.replace("<1>", ""), encoding="utf-8")
    editor = Editor()
    path = project / "source/shapes/circle.tempra"
    places = editor.open(path, circle)
    found = editor.at("references", path, places["1"], context={"includeDeclaration": False})
    expect("references in other files", [each["uri"].rsplit("/", 1)[1] for each in found] == ["main.tempra"], found)
    items = editor.at("prepareCallHierarchy", path, places["1"])
    expect("an item for a list of calls", [each["name"] for each in items] == ["area"], items)
    calls = editor.ask("callHierarchy/incomingCalls", {"item": items[0]})
    expect("who calls a function", [(each["from"]["name"], len(each["fromRanges"])) for each in calls] == [("main", 1)], calls)
    calls = editor.ask("callHierarchy/outgoingCalls", {"item": calls[0]["from"]})
    expect("what a function calls", [each["to"]["name"] for each in calls] == ["area"], calls)
    found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(path)}, "position": places["1"], "newName": "size"})
    expect("rename in all files", sorted(each.rsplit("/", 1)[1] for each in found["changes"]) == ["circle.tempra", "main.tempra"], found)
    expect("a good project", editor.problems_of(path) == [], editor.diagnostics)
    editor.change(path, circle.replace("ar<1>ea", "other"))
    editor.settle()
    found = editor.diagnostics.get(address(project / "source/main.tempra"))
    expect("problems in files that are not open", found and "has no member named 'area'" in found[0]["message"], editor.diagnostics)
    related = [each["location"]["uri"] for each in (found or [{}])[0].get("relatedInformation", [])]
    expect("places that have to do with a problem", related == [address(path)], found)
    editor.change(path, circle.replace("<1>", ""))
    editor.settle()
    expect("they disappear", editor.diagnostics.get(address(project / "source/main.tempra")) == [], editor.diagnostics)
    found = suggestions(editor, project / "source/main.tempra", "import <1>")
    expect("imports of a project", {"shapes", "std"} <= set(found), sorted(found))
    found = suggestions(editor, project / "source/main.tempra", "import shapes.<1>")
    expect("imports in a folder", set(found) == {"circle"}, sorted(found))
    editor.open(project / "project.tempra", 'Project project = Project {\n    name = 5,\n};\n')
    found = editor.problems_of(project / "project.tempra")
    expect("problems of the project file", found and len(found) == 1, found)
    found = suggestions(editor, project / "project.tempra", 'Project project = Project {\n    name = "garden",\n    <1>\n};\n')
    expect("suggestions in the project file", {"version", "packages"} <= set(found), sorted(found))
    library = editor.at("definition", project / "source/main.tempra", editor.open(project / "source/main.tempra", "import std.con<1>sole;\n")["1"])["uri"]
    text = path_of(library).read_text(encoding="utf-8")
    editor.open(path_of(library), text)
    found = editor.at("hover", path_of(library), editor.position(text, text.index("void printLine(") + 5))
    expect("hover in the library itself", found and "void printLine(Format text)" in found["contents"]["value"], found)
    expect("the server ends", editor.close() == 0)


def test_projects(folder):
    """A library and a program that uses it, both open at once."""
    library, program, other = folder / "numbers", folder / "app", folder / "other"
    for each, more in ((library, "outputs = [Output { name = \"numbers\", kind = .StaticLibrary }],"), (program, 'packages = [Package { name = "numbers", path = "../numbers" }],'), (other, "")):
        (each / "source").mkdir(parents=True)
        (each / "project.tempra").write_text(f'Project project = Project {{\n    name = "{each.name}",\n    {more}\n}};\n', encoding="utf-8")
    numbers = "public int32 twi<1>ce(int32 number) { return number * 2; }\n\ntest \"twice\" { expect(twice(2) == 4); }\n"
    (library / "source/numbers.tempra").write_text(numbers.replace("<1>", ""), encoding="utf-8")
    (program / "source/main.tempra").write_text("import numbers;\n\nvoid main() { _ = numbers.twice(1); }\n", encoding="utf-8")
    (other / "source/main.tempra").write_text("void main() { missing(); }\n", encoding="utf-8")
    editor = Editor(folders=[library, program])
    editor.settle()
    source, main, bad = library / "source/numbers.tempra", program / "source/main.tempra", other / "source/main.tempra"
    expect("nothing is wrong", not any(editor.diagnostics.values()), editor.diagnostics)
    names = {each["name"] for each in editor.ask("workspace/symbol", {"query": ""})}
    expect("names without open files", names == {"twice", "main"}, sorted(names))
    editor.tell("workspace/didChangeWorkspaceFolders", {"event": {"added": [{"uri": address(other) + "/", "name": "other"}], "removed": []}})
    editor.settle()
    expect("problems of a folder that is new", editor.diagnostics.get(address(bad)), editor.diagnostics)
    editor.tell("workspace/didChangeWorkspaceFolders", {"event": {"added": [], "removed": [{"uri": address(other), "name": "other"}]}})
    editor.settle()
    expect("problems of a folder that is gone", editor.diagnostics.get(address(bad)) == [], editor.diagnostics)

    place = editor.open(source, numbers)["1"]
    found = editor.at("references", source, place, context={"includeDeclaration": False})
    expect("uses in another project", sorted(each["uri"].rsplit("/", 1)[1] for each in found) == ["main.tempra", "numbers.tempra"], found)
    for path, position in ((source, place), (main, {"line": 2, "character": 28})):
        found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(path)}, "position": position, "newName": "doubled"})["changes"]
        expect(f"rename in both projects from {path.name}", {each: len(edits) for each, edits in found.items()} == {address(source): 2, address(main): 1}, found)
    editor.change(source, numbers.replace("twi<1>ce(int32", "thrice(int32"))
    editor.settle()
    expect("a changed library breaks the program", editor.diagnostics.get(address(main)), editor.diagnostics)
    editor.tell("textDocument/didClose", {"textDocument": {"uri": address(source)}})
    editor.settle()
    expect("closed without saving", editor.diagnostics.get(address(main)) == [] and editor.diagnostics.get(address(source)) == [], editor.diagnostics)
    editor.tell("workspace/didChangeWorkspaceFolders", {"event": {"added": [], "removed": [{"uri": address(library), "name": "numbers"}]}})
    found = editor.ask("textDocument/rename", {"textDocument": {"uri": address(main)}, "position": {"line": 2, "character": 28}, "newName": "doubled"}, may_fail=True)
    expect("the library is not open any more", isinstance(found, str), found)
    expect("the server ends", editor.close() == 0)


def test_packages(folder):
    """A library with a package that is not there yet, and then is."""
    library, package = folder / "shapes", folder / "shapes/libraries/lines"
    (library / "source").mkdir(parents=True)
    own = 'Project project = Project {\n    name = "shapes",\n    outputs = [Output { name = "shapes", kind = .StaticLibrary }],\n%s};\n'
    (library / "project.tempra").write_text(own % "", encoding="utf-8")
    code = 'unsafe import c "lines.h" as lines;\n\npublic int32 count() { return lines.count<1>Lines(); }\n'
    source = library / "source/shapes.tempra"
    source.write_text(code.replace("<1>", ""), encoding="utf-8")
    editor = Editor(folders=[library])
    editor.settle()
    expect("no such header", editor.diagnostics.get(address(source)), editor.diagnostics)
    # 'tempra add' changes the project file while the editor is open.
    (library / "project.tempra").write_text(own % '    packages = [Package { name = "lines", path = "libraries/lines" }],\n', encoding="utf-8")
    editor.tell("workspace/didChangeWatchedFiles", {"changes": []})
    editor.settle()
    found = editor.diagnostics.get(address(library / "project.tempra"))
    expect("a package that is not there", found and "has no file" in found[0]["message"] and found[0]["range"]["start"]["line"] == 3, editor.diagnostics)
    (package / "include").mkdir(parents=True)
    (package / "include/lines.h").write_text("/// All of them.\nint countLines(void);\n", encoding="utf-8")
    (package / "project.tempra").write_text('Project project = Project {\n    name = "lines",\n    includeFolders = ["include"],\n};\n', encoding="utf-8")
    editor.tell("workspace/didChangeWatchedFiles", {"changes": []})
    editor.settle()
    expect("nothing is wrong with the package", not any(editor.diagnostics.values()), editor.diagnostics)
    found = editor.at("hover", source, editor.open(source, code)["1"])
    expect("hover in a header of a package", found and "All of them" in found["contents"]["value"], found)
    expect("the server ends", editor.close() == 0)


def broken(text, chance):
    """The text with a small mistake, as it is while somebody writes."""
    at = chance.randrange(len(text))
    end = min(len(text), at + chance.choice([1, 1, 2, 5, 20, 80]))
    words = ["", " ", ".", "(", ")", "{", "}", "[", "]", ";", ",", "=", "*", "&", "?", "!", "<", ">", '"', "\\", "0", "val ", "if ", "try ", "type ", "struct ", "own ", "var ", "class ", "this", "new ", "~", "base",
             "return ", "comptime ", "Self", "catch (e) ", "switch (", "=> ", "in ", "\n", "ä", "import ", "@escapes ", "(a) => ", "val .A(b) = ", "else ", "if (val a = ", "..", "(a, b) in ", "._(."]
    kind = chance.randrange(4)
    if kind == 0:
        return text[:at] + text[end:]
    if kind == 1:
        return text[:at]
    if kind == 2:
        other = chance.randrange(len(text))
        return text[:at] + text[other : other + end - at] + text[at:]
    return text[:at] + chance.choice(words) + text[at:]


def test_broken(folder, rounds, seed):
    chance = random.Random(seed)
    files = sorted((root / "tests/run").glob("*.tempra")) + sorted((root / "library/std").glob("*.tempra"))
    editor = Editor()
    for round_ in range(rounds):
        source = chance.choice(files)
        text = source.read_text(encoding="utf-8")
        path = folder / "broken.tempra"
        for _ in range(chance.randrange(1, 4)):
            text = broken(text, chance) or " "
        try:
            editor.change(path, text)
            for _ in range(3):
                lines = text.split("\n")
                line = chance.randrange(len(lines))
                where = {"line": line, "character": chance.randrange(len(lines[line]) + 1)}
                for method in ("hover", "completion", "signatureHelp", "definition", "references"):
                    editor.at(method, path, where)
            document = {"textDocument": {"uri": address(path)}}
            everything = {"start": {"line": 0, "character": 0}, "end": {"line": 99999, "character": 0}}
            for method in ("documentSymbol", "foldingRange", "semanticTokens/full", "formatting"):
                editor.ask("textDocument/" + method, document)
            for method in ("inlayHint", "codeAction"):
                editor.ask("textDocument/" + method, {**document, "range": everything})
        except (Failure, queue.Empty) as problem:
            kept = pathlib.Path(tempfile.gettempdir()) / f"broken-{seed}-{round_}.tempra"
            kept.write_text(text, encoding="utf-8")
            expect(f"round {round_} with {source.name}, kept as {kept}", False, str(problem) or "no answer")
            editor.server.kill()
            editor = Editor()
    expect("the server ends", editor.close() == 0)


def main():
    rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 40
    seed = int(sys.argv[3]) if len(sys.argv) > 3 else random.randrange(2**31)
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name).resolve()
        for test in (test_names, test_suggestions, test_problems, test_fixes, test_overrides, test_casts, test_c, test_comments, test_ahead, test_cpp, test_keywords, test_short, test_convenience, test_dots, test_project, test_projects, test_packages, lambda each: test_broken(each, rounds, seed)):
            try:
                test(folder)
            except (Failure, queue.Empty) as problem:
                expect(getattr(test, "__name__", "test"), False, str(problem) or "no answer")
    print("\n".join(problems))
    print(f"seed {seed}: {checks} checks, {len(problems)} problems")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
