"""Parses every sample with tempra.lark. A sample in accept.txt must have exactly one reading, and one in reject.txt none.

check.py --combinations tries every combination of types and operators as well.
check.py --compare PROGRAM also compares the results with those of the compiler. PROGRAM is the built parserTests.
It needs the Python package lark.
"""
import multiprocessing, pathlib, re, subprocess, sys
from lark import Lark, exceptions

here = pathlib.Path(__file__).resolve().parent
grammar = (here / "tempra.lark").read_text()
parser = Lark(grammar, parser="earley", lexer="dynamic", ambiguity="explicit", start=["start", "statements"])


def samples(name):
    for part in re.split(r"(?m)^=== ", (here / name).read_text())[1:]:
        title, code = part.split("\n", 1)
        kind, title = title.split(" ", 1)
        yield {"file": "start", "body": "statements"}[kind], title.strip(), code


def has_generic(tree):
    return any(True for _ in tree.find_pred(lambda t: t.data in ("name_generic", "member_generic")))


def undecided(tree):
    """The rule for `f(a<b, c>(d))`: a reading with generic arguments wins over one with comparisons."""
    return [t for t in tree.find_data("_ambig") if sum(has_generic(c) for c in t.children) != 1]


def combinations():
    """Every type in every place, and every two operators next to each other."""
    prefixes = ["", "*", "*var ", "own *", "raw *", "raw *var ", "[]", "[]var ", "own []", "[4]", "?", "!", "E!"]
    cores = ["T", "a.T", "T<U, 3>", "T(U)", "(T(U))", "T(var U, own U)"]
    types = {p + q + c for p in prefixes for q in prefixes for c in cores if not p or c in ("T", "T(U)")} | {"own T(U)", "raw T(U)", "?raw T(U)", "raw (*T(U))", "?own T(U)", "own (*T(U))", "?own (own *T(U))"}
    places = {"start": ["{} f() {{}}", "void f({} x) {{}}", "void f(var {} x) {{}}", "struct S {{ {} x; }}", "struct S {{ {} m() var {{}} }}", "struct S<T = {}> {{}}", "{} f() => x;"],
              "statements": ["{} x = y;", "{} x;", "var {} x = y;", "val x = g<{}>(1);", "val x = ({} a) => a;"]}
    for start, forms in places.items():
        for form in forms:
            for text in sorted(types):
                yield start, form.format(text)
    before = ["-", "!", "~", "*", "&", "&var ", "try ", "comptime ", "unsafe ", "new T", "(a) => ", "own () => ", "if (a) b else "]
    between = "+ - * / % +% << >> & ^ | == != < > <= >= && || ??".split()
    values = ["a", "a.b", "a[0]", "a[1..]", "a(b)", "a<b>(c)", "(a)", ".A", ".A(1)", "[1, 2]", "T { x = 1 }", "T { x = 1, ..a }"]
    for b in before:
        for v in values:
            yield "statements", f"val x = {b}{v};"
            yield "statements", f"val .A(n) = {b}{v} else return;"
            yield "statements", f"if (val n = {b}{v}) {{}}"
            yield "statements", f"if ({b}{v} in {v}..={b}{v}) {{}}"
            for o in between[:-1]:
                yield "statements", f"while (val n = {b}{v} {o} {v} && a) {{}}"
            for o in between:
                yield "statements", f"val x = {b}{v} {o} {v};"
                yield "statements", f"f({v} {o} {b}{v});"
    for one in between:
        for two in between:
            yield "statements", f"val x = a {one} b {two} c;"


def reading_of(sample):
    start, code = sample
    try:
        return "two readings" if undecided(parser.parse(code, start=start)) else "one"
    except exceptions.LarkError:
        return "refused"


if __name__ == "__main__" and len(sys.argv) > 1:
    cases = list(combinations())
    with multiprocessing.Pool() as pool:
        results = pool.map(reading_of, cases, 50)
    print(", ".join(f"{results.count(kind)} {kind}" for kind in ("one", "refused", "two readings")))
    wrong = [case for case, result in zip(cases, results) if result == "two readings"]
    if sys.argv[1] == "--compare":
        lines = "".join(f"{start} {code}\n" for start, code in cases)
        verdicts = subprocess.run([sys.argv[2], "--verdicts"], input=lines, capture_output=True, text=True, check=True).stdout.split()
        different = [case for case, result, verdict in zip(cases, results, verdicts, strict=True) if (result == "one") != (verdict == "1")]
        print(f"{len(different)} differ from the compiler")
        wrong += different
    print("\n".join(f"{start}: {code}" for start, code in wrong[:60]))
    sys.exit(len(wrong) > 0)

failures = count = 0
for name in ("accept.txt", "reject.txt"):
    for start, title, code in samples(name):
        count += 1
        try:
            tree = parser.parse(code, start=start)
            readings = undecided(tree)
            problem = None if name == "accept.txt" and not readings else "parses, but must not" if name == "reject.txt" else "has two readings"
        except exceptions.LarkError as error:
            readings, problem = [], None if name == "reject.txt" else str(error).split("Expected")[0]
        if problem:
            failures += 1
            print(f"FAILED {name}: {title}: {problem}")
            for tree in readings[:1]:
                for child in tree.children[:2]:
                    print("   ", str(child)[:400])
print(f"{count} samples, {failures} failed")
sys.exit(failures > 0)
