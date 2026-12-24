#!/usr/bin/env python3
"""Tries to trick the checks of memory with random functions.

Every function that the compiler accepts runs twice: while compiling, where the interpreter
notices each use of memory that is gone, and as machine code, which must give the same result.

    python3 tests/memory.py <compiler> [rounds] [seed]
"""

import pathlib
import random
import re
import subprocess
import sys
import tempfile

FUNCTIONS = 60

# What the random functions use. 'zero' is there for pointers that need to point somewhere.
START = """import std.console;

int32 zero = 0;

struct Node
{
    int32 number;
    ?own *Node next = null;
    List<int32> items = [];
}

ref struct View
{
    *int32 first;
    []int32 rest;
}

ref struct Editor
{
    *var int32 place;
}

enum Choice
{
    None,
    One(own *int32 number),
    Many(List<int32> items),
}

enum Seen
{
    Nothing,
    Number(*int32 number),
    Items([]int32 items),
}

*int32 pick(*int32 a, *int32 b, bool isFirst) from a, b
{
    return if (isFirst) a else b;
}

*var int32 pickVar(*var int32 a, *var int32 b, bool isFirst) from a, b
{
    return if (isFirst) a else b;
}

*int32 itemOf([]int32 items, *int32 other) from items, other
{
    return if (items.length != 0) &items[0] else other;
}

*var int32 placeIn(*var List<int32> list) from list
{
    if (list.length == 0)
    {
        list.add(5);
    }
    return &var (*list)[0];
}

*var int32 numberOf(*var Node node) from node
{
    return &var node.number;
}

?*int32 lastOf(List<int32> list) from list
{
    return list.last();
}

[]int32 tail([]int32 items) from items
{
    return if (items.length > 1) items[1..] else items;
}

int32 sumOf([]int32 items)
{
    var int32 sum = 7;
    for (item in items)
    {
        sum = sum *% 3 +% item;
    }
    return sum;
}

int32 take(own *int32 number)
{
    return *number;
}

int32 takeList(own List<int32> list)
{
    return sumOf(list);
}

own *int32 same(own *int32 number)
{
    return number;
}

void change(var int32 number, int32 by)
{
    number = number *% 5 +% by;
}

void grow(var List<int32> list, int32 item)
{
    for (i in 0..5)
    {
        list.add(item +% i);
    }
}

Choice sameChoice(own Choice choice)
{
    return choice;
}

int32 call(int32() work)
{
    return work();
}

int32 look(Seen seen)
{
    return switch (seen)
    {
        .Nothing => 1,
        .Number(number) => *number,
        .Items(items) => sumOf(items),
    };
}
"""

OWNERS = ["int32", "own *int32", "List<int32>", "Node", "Choice", "?own *int32", "List<own *int32>"]
BORROWERS = ["*int32", "*var int32", "[]int32", "[]var int32", "?*int32", "View", "Editor", "*List<int32>", "*var List<int32>", "*Node",
    "*var Node", "**int32", "*var *int32", "Seen", "int32()", "*own *int32", "List<*int32>"]


# How to read through a pointer.
USES = {"*int32": "*@", "*var int32": "*@", "[]int32": "sumOf(@)", "[]var int32": "sumOf(@)", "?*int32": "*(@ ?? &zero)", "View": "*@.first +% sumOf(@.rest)",
    "Editor": "*@.place", "*List<int32>": "sumOf(@.view())", "*var List<int32>": "sumOf(@.view())", "*Node": "@.number", "*var Node": "@.number",
    "**int32": "**@", "*var *int32": "**@", "Seen": "look(@)", "int32()": "@()", "*own *int32": "**@", "List<*int32>": "*(if (@.length != 0) @[0] else &zero)"}


class Variable:
    def __init__(self, name: str, kind: str, isVar: bool) -> None:
        self.name = name
        self.kind = kind
        self.isVar = isVar


class Writer:
    """Writes one function. Its types are right, and its pointers are up to chance."""

    def __init__(self, chance: random.Random, name: str) -> None:
        self.chance = chance
        self.variables = [Variable("result", "int32", True)]
        self.lines = [f"int32 {name}(int32 seed)", "{", "    var int32 result = seed;"]
        self.count = 0
        self.loops = 0
        for kinds in (OWNERS, OWNERS, OWNERS, BORROWERS, BORROWERS, BORROWERS):
            self.declare(1, chance.choice(kinds))
        self.block(1, chance.randint(4, 10))
        self.lines += ["    return result;", "}"]

    def find(self, kind: str, needsVar: bool = False) -> "Variable | None":
        fitting = [each for each in self.variables if each.kind == kind and (each.isVar or not needsVar) and each.name != "result"]
        # The newest ones are the most interesting.
        return fitting[-1] if fitting and self.chance.random() < 0.5 else self.chance.choice(fitting) if fitting else None

    def choose(self, *makers) -> "str | None":
        """The text of one of several ways that works."""
        makers = list(makers)
        self.chance.shuffle(makers)
        for make in makers:
            text = make()
            if text is not None:
                return text
        return None

    def using(self, kind: str, pattern: str, needsVar: bool = False):
        def make():
            if kind in OWNERS[1:] and pattern in ("@", "same(@)", "@.items") and self.chance.random() < 0.8:
                return None  # Most functions that give everything away are wrong.
            found = self.find(kind, needsVar)
            return pattern.replace("@", found.name) if found else None
        return make

    def isTrue(self) -> str:
        return f"(result & {self.chance.choice([1, 2, 4])} == 0)"

    def number(self) -> str:
        if self.chance.random() < 0.3:
            return str(self.chance.randint(0, 99))
        return self.choose(self.using("int32", "@"), self.using("*int32", "*@"), self.using("*var int32", "*@"),
            self.using("own *int32", "*@"), self.using("Node", "@.number"), self.using("*Node", "@.number"),
            self.using("[]int32", "sumOf(@)"), self.using("List<int32>", "sumOf(@)"), self.using("View", "*@.first"),
            self.using("Editor", "*@.place"), self.using("**int32", "**@"), self.using("int32()", "@()"),
            self.using("Seen", "look(@)"), self.using("*List<int32>", "sumOf(@.view())"), self.using("[]var int32", "sumOf(@)")) or "11"

    def value(self, kind: str) -> "str | None":
        """An expression of a type, or null if nothing in scope helps."""
        chance = self.chance
        other = lambda kind: lambda: self.value(kind) if chance.random() < 0.7 else None
        condition = self.isTrue()

        def both(kind: str, pattern: str):
            def make():
                first, second = self.value(kind), self.value(kind)
                return pattern.format(first, second, condition) if first and second else None
            return make

        def fresh(text: str):
            return lambda: text

        match kind:
            case "int32":
                return self.number()
            case "own *int32":
                return self.choose(fresh(f"new int32({self.number()})"), fresh(f"new int32({self.number()})"), self.using(kind, "@"),
                    self.using(kind, "same(@)"), self.using("List<own *int32>", f"(@.removeLast() ?? new int32({self.number()}))", True))
            case "?own *int32":
                return self.choose(fresh("null"), other("own *int32"), self.using(kind, "@"))
            case "List<own *int32>":
                return self.choose(fresh("List<own *int32>()"), fresh(f"[new int32({self.number()})]"), self.using(kind, "@"))
            case "List<int32>":
                return self.choose(fresh(f"[{self.number()}, {self.number()}]"), fresh("[]"), self.using(kind, "@"),
                    self.using("Node", "@.items"))
            case "Node":
                next = f", next = new Node {{ number = {self.number()} }}" if chance.random() < 0.4 else ""
                return self.choose(fresh(f"Node {{ number = {self.number()}{next} }}"),
                    fresh(f"Node {{ number = {self.number()}, items = [{self.number()}] }}"), self.using(kind, "@"))
            case "Choice":
                return self.choose(fresh("Choice.None"), fresh(f"Choice.One(new int32({self.number()}))"),
                    fresh(f"Choice.Many([{self.number()}])"), self.using(kind, "@"))
            case "*int32":
                return self.choose(self.using("int32", "&@"), self.using("int32", "&@"), self.using("own *int32", "&*@"),
                    self.using("Node", "&@.number"), self.using("*Node", "&@.number"), self.using("*int32", "@"),
                    self.using("*var int32", "&*@"), self.using("**int32", "*@"), self.using("*var *int32", "*@"),
                    self.using("View", "@.first"), self.using("Editor", "&*@.place"), self.using("[]int32", "itemOf(@, &zero)"),
                    self.using("List<int32>", "itemOf(@, &zero)"), self.using("[]var int32", "itemOf(@, &zero)"),
                    self.using("?*int32", "(@ ?? &zero)"), self.using("List<int32>", "(lastOf(@) ?? &zero)"),
                    self.using("*own *int32", "&**@"), self.using("List<*int32>", "(if (@.length != 0) @[0] else &zero)"),
                    both(kind, "pick({0}, {1}, {2})") if chance.random() < 0.3 else fresh("&zero"))
            case "?*int32":
                return self.choose(fresh("null"), other("*int32"), other("*int32"), self.using("List<int32>", "@.first()"),
                    self.using("List<int32>", "lastOf(@)"))
            case "*var int32":
                return self.choose(self.using("int32", "&var @", True), self.using("own *int32", "&var *@", True),
                    self.using("Node", "&var @.number", True), self.using("Node", "numberOf(&var @)", True),
                    self.using("*var Node", "&var @.number"), self.using("*var Node", "numberOf(@)"), self.using("*var int32", "@"),
                    self.using("*var int32", "&var *@"), self.using("Editor", "@.place"),
                    self.using("List<int32>", "placeIn(&var @)", True), self.using("*var List<int32>", "placeIn(@)"),
                    both(kind, "pickVar({0}, {1}, {2})") if chance.random() < 0.3 else fresh(None))
            case "[]int32":
                return self.choose(self.using("List<int32>", "@.view()"), self.using("List<int32>", "@"), self.using("Node", "@.items"),
                    self.using("[]int32", "tail(@)"), self.using("[]int32", "@"), self.using("View", "@.rest"),
                    self.using("List<int32>", "tail(@)"), self.using("*List<int32>", "@.view()"), self.using("[]var int32", "@"))
            case "[]var int32":
                return self.choose(self.using("List<int32>", "@.varView()", True), self.using("Node", "@.items.varView()", True),
                    self.using("*var List<int32>", "@.varView()"), self.using("[]var int32", "@"), self.using("[]var int32", "&var @[..]"))
            case "View":
                first, rest = self.value("*int32"), self.value("[]int32")
                return self.choose(fresh(f"View {{ first = {first}, rest = {rest} }}" if first and rest else None), self.using(kind, "@"))
            case "Editor":
                place = self.value("*var int32")
                return self.choose(fresh(f"Editor {{ place = {place} }}" if place else None), self.using(kind, "@"))
            case "Seen":
                number, items = self.value("*int32"), self.value("[]int32")
                return self.choose(fresh(f"Seen.Number({number})" if number else None), fresh(f"Seen.Items({items})" if items else None),
                    self.using(kind, "@"), fresh("Seen.Nothing"))
            case "List<*int32>":
                number = self.value("*int32")
                return self.choose(fresh("List<*int32>()"), fresh(f"[{number}]" if number else None), self.using(kind, "@"))
            case "int32()":
                return self.choose(fresh(f"() => seed +% {self.number()}"), self.using(kind, "@"))
        # Pointers to other things.
        target = kind.removeprefix("*").removeprefix("var ")
        isVar = kind.startswith("*var ")
        return self.choose(self.using(target, "&var @" if isVar else "&@", isVar), self.using(kind, "@"),
            self.using("*var " + target, "&var *@" if isVar else "&*@"))

    def add(self, depth: int, text: str) -> None:
        self.lines.append("    " * depth + text)

    def declare(self, depth: int, kind: "str | None" = None) -> None:
        kind = kind or self.chance.choice(OWNERS if self.chance.random() < 0.45 else BORROWERS)
        value = self.value(kind)
        if value is None:
            return
        isVar = self.chance.random() < 0.75
        name = f"v{self.count}"
        self.count += 1
        self.add(depth, f"{'var ' if isVar else ''}{kind} {name} = {value};" if isVar or kind != "int32()" else f"{kind} {name} = {value};")
        self.variables.append(Variable(name, kind, isVar))

    def assign(self, depth: int) -> None:
        found = [each for each in self.variables if each.isVar and each.name != "result"]
        if found:
            each = self.chance.choice(found)
            value = self.value(each.kind)
            if value is not None:
                self.add(depth, f"{each.name} = {value};")

    def work(self, depth: int) -> None:
        """A call or an assignment through a pointer."""
        pointer = self.value("*int32") or "&zero"
        statement = self.choose(self.using("*var int32", f"*@ = {self.number()};"), self.using("int32", f"change(var @, {self.number()});", True),
            self.using("List<int32>", f"@.add({self.number()});", True), self.using("List<int32>", f"grow(var @, {self.number()});", True),
            self.using("*var List<int32>", f"@.add({self.number()});"), self.using("*var List<int32>", f"grow(var *@, {self.number()});"),
            self.using("List<int32>", "@.clear();", True), self.using("List<int32>", "result = result +% takeList(@);"),
            self.using("own *int32", "result = result +% take(@);"), self.using("*var *int32", f"*@ = {pointer};"),
            self.using("Editor", f"*@.place = {self.number()};"), self.using("Node", f"@.next = new Node {{ number = {self.number()} }};", True),
            self.using("Node", "@.next = null;", True), self.using("*var Node", f"@.items = [{self.number()}];"),
            self.using("*var Node", f"*@ = Node {{ number = {self.number()} }};"), self.using("View", f"@.first = {pointer};", True),
            self.using("Node", f"@.items.add({self.number()});", True), self.using("int32()", "result = result +% call(@);"),
            self.using("List<*int32>", f"@.add({pointer});", True), self.using("List<own *int32>", f"@.add(new int32({self.number()}));", True),
            self.using("own *int32", f"*@ = {self.number()};", True), self.using("List<own *int32>", "@.clear();", True))
        if statement is not None:
            self.add(depth, statement)

    def disturb(self, depth: int) -> None:
        """Lets a pointer lead to something, changes something, and uses the pointer."""
        found = [each for each in self.variables if each.isVar and each.kind in BORROWERS]
        if not found:
            return
        each = self.chance.choice(found)
        isInside = self.chance.random() < 0.5
        before = list(self.variables)
        if isInside:
            self.add(depth, "{")
            for _ in range(self.chance.randint(1, 3)):
                self.declare(depth + 1)
        value = self.value(each.kind)
        if value is not None:
            self.add(depth + isInside, f"{each.name} = {value};")
        if isInside:
            self.work(depth + 1)
            self.add(depth, "}")
        self.variables = before
        if self.chance.random() < 0.6:
            self.chance.choice([self.work, self.assign, self.declare])(depth)
        use = USES.get(each.kind)
        if use is not None:
            self.add(depth, f"result = result *% 31 +% {use.replace('@', each.name)};")

    def read(self, depth: int) -> None:
        self.add(depth, f"result = result *% 31 +% {self.number()};")

    def readOptional(self, depth: int) -> None:
        kind = self.chance.choice(["?*int32", "?own *int32"])
        found = self.find(kind)
        if found:
            self.add(depth, f"if ({found.name} != null)")
            self.inside(depth, [Variable(found.name, kind[1:], False)])

    def inside(self, depth: int, more: "list[Variable]") -> None:
        before = list(self.variables)
        self.variables += more
        self.add(depth, "{")
        self.block(depth + 1, self.chance.randint(1, 4))
        self.add(depth, "}")
        self.variables = before

    def branch(self, depth: int) -> None:
        self.add(depth, f"if {self.isTrue()}")
        self.inside(depth, [])
        if self.chance.random() < 0.4:
            self.add(depth, "else")
            self.inside(depth, [])

    def loop(self, depth: int) -> None:
        self.loops += 1
        item = f"i{self.loops}"
        items = self.find("List<int32>") or self.find("[]int32")
        owner = self.find("List<int32>", True)
        choice = self.chance.random()
        if choice < 0.4 or (items is None and owner is None):
            self.add(depth, f"for ({item} in 0..3)")
            self.inside(depth, [Variable(item, "int32", False)])
        elif owner is not None and choice < 0.7:
            self.add(depth, f"for (var {item} in {owner.name})")
            self.inside(depth, [Variable(item, "int32", True)])
        elif items is not None:
            self.add(depth, f"for ({item} in {items.name})")
            self.inside(depth, [Variable(item, "int32", False)])

    def select(self, depth: int) -> None:
        found = self.find("Choice")
        way = self.chance.choice(["", "", "own ", "value"])  # Looks at the value, takes it, or uses a new one.
        if found is None and way != "value":
            return
        self.loops += 1
        name = f"c{self.loops}"
        isVar = (way != "" or found.isVar) and self.chance.random() < 0.5
        self.add(depth, f"switch ({f'sameChoice({self.value("Choice")})' if way == 'value' else way + found.name})")
        self.add(depth, "{")
        for variant, kind in [("One", "own *int32"), ("Many", "List<int32>")]:
            if self.chance.random() < 0.2:
                continue
            self.add(depth + 1, f".{variant}({'var ' if isVar else ''}{name}) =>")
            self.inside(depth + 1, [Variable(name, kind, isVar)])
        self.add(depth + 1, "else =>")
        self.add(depth + 1, "{")
        self.add(depth + 1, "}")
        self.add(depth, "}")

    def leave(self, depth: int) -> None:
        if depth > 1:
            self.add(depth, f"if {self.isTrue()}")
            self.add(depth, "{")
            self.add(depth + 1, "return result;")
            self.add(depth, "}")

    def later(self, depth: int) -> None:
        self.add(depth, f"defer result = result +% {self.number()};")

    def block(self, depth: int, length: int) -> None:
        for _ in range(length):
            kinds = [(self.declare, 9), (self.assign, 4), (self.work, 5), (self.disturb, 8), (self.read, 1.5), (self.readOptional, 1), (self.leave, 1), (self.later, 0.3)]
            if depth < 4:
                kinds += [(self.branch, 1.5), (self.loop, 1), (self.select, 1), (lambda depth: self.inside(depth, []), 1)]
            self.chance.choices([kind for kind, _ in kinds], [weight for _, weight in kinds])[0](depth)
        self.read(depth)


def main() -> int:
    compiler = str(pathlib.Path(sys.argv[1]).resolve())
    rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 3
    seed = int(sys.argv[3]) if len(sys.argv) > 3 else random.randrange(2**31)
    problems = accepted = 0
    with tempfile.TemporaryDirectory() as temporary:
        folder = pathlib.Path(temporary)
        path = folder / "memory.tempra"

        def run(command: str, *arguments: str) -> "tuple[int, str]":
            done = subprocess.run([compiler, command, *arguments, str(path)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
            return done.returncode, done.stdout.decode(errors="replace")

        def report(title: str, functions: "dict[str, str]", names: "list[str]", output: str) -> None:
            nonlocal problems
            problems += 1
            print(f"{title} (seed {seed}, round {round})\n" + "\n".join(functions[name] for name in dict.fromkeys(names)) + output[:2000])

        for round in range(rounds):
            chance = random.Random(seed * 1000 + round)
            functions = {f"f{i}": "\n".join(Writer(chance, f"f{i}").lines) + "\n" for i in range(FUNCTIONS)}
            good = list(functions)
            output = ""
            # First, find out which ones the compiler takes. A mistake with types hides those with memory.
            while True:
                path.write_text(START + "".join(functions[name] for name in good) + "\nvoid main() {}\n", encoding="utf-8")
                code, output = run("check")
                errors = re.findall(r"memory\.tempra:(\d+):\d+: error: (.*)", output)
                if "-v" in sys.argv:
                    print("\n".join(message for _, message in errors))
                wrong = set()
                first = START.count("\n") + 1
                for name in good:
                    end = first + functions[name].count("\n")
                    if any(first <= int(line) < end for line, _ in errors):
                        wrong.add(name)
                    first = end
                if not wrong:
                    break
                good = [name for name in good if name not in wrong]
            if code != 0:
                report("the compiler fails", functions, [], output)
                continue
            accepted += len(good)
            # Then run those.
            constants = "".join(f"    comptime [2]int32 known{name} = [{name}(1), {name}(6)];\n" for name in good)
            calls = "".join(f'    console.printLine("{name} {{known{name}[0]}} {{known{name}[1]}} {{{name}(seed)}} {{{name}(seed + 5)}}");\n' for name in good)
            text = START + "".join(functions[name] for name in good)
            path.write_text(text + f"\nvoid main()\n{{\n    var seed = 1;\n    change(var seed, 0);\n    seed -= 4;\n{constants}{calls}}}\n", encoding="utf-8")
            for level in ("-O0", "-O2"):
                code, output = run("run", level)
                lines = [line.split() for line in output.splitlines()]
                bad = [line[0] for line in lines if len(line) == 5 and line[0] in functions and line[1:3] != line[3:5]]
                if bad:
                    report(f"another result with {level}", functions, bad, output)
                elif code != 0 or "error" in output:
                    named = [name for name in re.findall(r"\bf\d+\b", output) if name in functions]
                    report(f"a bad program was accepted, found with {level}", functions, named, output)
                    break
    print(f"seed {seed}: {accepted} of {rounds * FUNCTIONS} functions accepted, {problems} problems")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
