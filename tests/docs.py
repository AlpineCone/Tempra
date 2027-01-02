#!/usr/bin/env python3
"""Compiles and runs the code in the documentation, and makes sure that the pages about the
library fit to its comments.

A block of code that begins with "```tempra" is a program if it has a `main`, and the block
"```text" after it says what that prints. Other code has to compile, as declarations or as
statements of a function. A comment `// Error: ...` at the end of a line says that the compiler
reports this there. `<!-- with` and `-->` around code before a block add what the block uses
and readers have seen already, and `<!-- not checked -->` leaves the next block out."""

import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).parent.parent
BLOCK = re.compile(r"(?:<!-- (?:with\n(?P<extra>.*?)|(?P<skip>not checked) )-->\n+)?^(?P<margin> *)```tempra\n(?P<code>.*?)^ *```$"
                   r"(?:\n+ *```text\n(?P<output>.*?)^ *```$)?", re.DOTALL | re.MULTILINE)


class Sample:
    def __init__(self, page: pathlib.Path, text: str, found: re.Match) -> None:
        self.name = f"{page.relative_to(ROOT)}:{text.count(chr(10), 0, found.start('code'))}"
        margin = found["margin"]
        self.code = "".join(line.removeprefix(margin) for line in found["code"].splitlines(keepends=True))
        self.extra = found["extra"] or ""
        self.output = found["output"]
        # The errors on this page have the name of their section.
        self.topic = re.findall(r"^### (.*)$", text[:found.start()], re.MULTILINE)[-1] if page.name == "errors.md" else ""


def run(command: list, folder: pathlib.Path) -> subprocess.CompletedProcess:
    # An example may read a line from the user.
    return subprocess.run(command, cwd=folder, capture_output=True, text=True, encoding="utf-8", timeout=100, input="Ada\n")


def check(compiler: str, sample: Sample) -> str:
    """What is wrong with a sample, or an empty text."""
    code = sample.code
    imports = "".join(line for line in code.splitlines(keepends=True) if line.startswith("import "))
    rest = "".join("\n" if line.startswith("import ") else line for line in code.splitlines(keepends=True))
    if "import " in code and "// Error: " in imports:
        imports, rest = "", code  # The import itself is wrong.
    for name in re.findall(r"^import std\.(\w+);", sample.extra, re.MULTILINE):
        if f"import std.{name};" in imports:
            sample.extra = sample.extra.replace(f"import std.{name};\n", "")
    if not re.search(r"^import std\.console;", code + sample.extra, re.MULTILINE) and "console." in code:
        imports += "import std.console;\n"
    if "Project project =" in code:
        return checkProject(compiler, code)
    if sample.extra.rstrip().endswith("{"):
        rest += "}\n"  # The start of the function is in what comes before.
    asDeclarations = f"{imports}{sample.extra}\n// begin\n{rest}"
    asStatements = f"{imports}{sample.extra}\n!void main()\n{{\n// begin\n{rest}\n}}\n"
    wanted = {}
    for number, line in enumerate(code.split("\n"), 1):
        if "// Error: " in line:
            wanted[number] = line.split("// Error: ")[1].strip().removesuffix(".")  # The message may go on.
    with tempfile.TemporaryDirectory() as made:
        folder = pathlib.Path(made)
        messages = []
        for text in (asDeclarations, asStatements):
            isProgram = re.search(r"^\S.* main\(", code + sample.extra, re.MULTILINE) is not None
            isProgram |= text is asStatements
            (folder / "sample.tempra").write_text(text if isProgram else text + "\nvoid main()\n{\n}\n", encoding="utf-8")
            done = run([compiler, "check", "sample.tempra"], folder)
            shift = text[:text.index("// begin")].count("\n") + 1
            found = {}
            for line, message in re.findall(r"^sample\.tempra:(\d+):\d+: error: (.*)$", done.stderr, re.MULTILINE):
                found.setdefault(int(line) - shift, message)
            if sample.topic and wanted and not any(message.endswith(f"[{sample.topic}]") for message in found.values()):
                messages.append(done.stderr)
                continue
            if found.keys() == wanted.keys() and all(wanted[line] in found[line] for line in wanted) and (wanted or done.returncode == 0):
                break
            messages.append(done.stderr + done.stdout)
        else:
            # Statements between declarations are errors about the syntax.
            return messages["Expected a declaration" in messages[0]] or "the expected error is missing"
        if wanted or not isProgram or sample.output is None:
            return ""
        done = run([compiler, "run", "sample.tempra"], folder)
        if done.stdout.rstrip() != sample.output.rstrip():
            return f"it prints\n{done.stdout}{done.stderr}"
    return ""


def checkProject(compiler: str, code: str) -> str:
    with tempfile.TemporaryDirectory() as made:
        folder = pathlib.Path(made)
        (folder / "project.tempra").write_text(code, encoding="utf-8")
        for name in ["source/main.tempra", *re.findall(r'source = "(.*?)"', code)]:
            (folder / name).parent.mkdir(parents=True, exist_ok=True)
            (folder / name).write_text("void main()\n{\n}\n", encoding="utf-8")
        for name in re.findall(r'"([^"]*)\*\.c"', code):
            (folder / name).mkdir(exist_ok=True)
            (folder / name / "part.c").write_text("int part;\n", encoding="utf-8")
        done = run([compiler, "check"], folder)
        return done.stderr if done.returncode != 0 else ""


def main() -> int:
    compiler = str(pathlib.Path(sys.argv[1]).resolve())
    words = sys.argv[2:]
    problems = []
    samples = []
    for page in sorted((ROOT / "docs").rglob("*.md")) + [ROOT / "README.md"]:
        if "finished" in page.parts:
            continue  # Files of the programs in the tutorials.
        text = page.read_text(encoding="utf-8")
        if page.parent.name != "tutorials":  # `tutorials.py` does what those say.
            samples += [Sample(page, text, found) for found in BLOCK.finditer(text) if not found["skip"]]
        # Links to headings
        for target in re.findall(r"\]\(([^)\s]+)\)", re.sub(r"```.*?```|`[^`\n]*`", "", text, flags=re.DOTALL)):
            path, _, place = target.partition("#")
            if ":" in path:
                continue
            other = page.parent / path if path else page
            if not other.exists():
                problems.append(f"{page.relative_to(ROOT)}: there is no {target}")
            elif place and other.suffix == ".md" and place not in headings(other):
                problems.append(f"{page.relative_to(ROOT)}: there is no heading {target}")
    problems += checkTopics()
    samples = [sample for sample in samples if not words or any(word in sample.name for word in words)]
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for sample, problem in zip(samples, pool.map(lambda each: check(compiler, each), samples)):
            if problem:
                problems.append(f"{sample.name}: {problem}")
    if not words:
        with tempfile.TemporaryDirectory() as made:
            subprocess.run([compiler, "docs", str(ROOT / "library"), "-o", made], check=True)
            new = {path.name: path.read_bytes().replace(b"\r\n", b"\n") for path in pathlib.Path(made).iterdir()}
            old = {path.name: path.read_bytes().replace(b"\r\n", b"\n") for path in (ROOT / "docs" / "library").iterdir()}
            if new != old:
                problems.append("docs/library is not up to date: run tempra docs library -o docs/library")
    print("\n".join(problems + [f"docs: {len(samples)} samples, {len(problems)} problems"]))
    return 1 if problems else 0


def checkTopics() -> list[str]:
    """Compares the names that errors have in the compiler with the sections about them."""
    used = set()
    for path in (ROOT / "source").rglob("*.cpp"):
        for call in re.findall(r"\bexplain\(([^;]*?)\)[;.\n]|\btopic = ([^;]*);", path.read_text(encoding="utf-8")):
            used |= set(re.findall(r'(?:^|[?:] )"([a-z-]+)"', "".join(call).replace("\n", " ")))
    text = re.sub(r"```.*?```", "", (ROOT / "docs" / "errors.md").read_text(encoding="utf-8"), flags=re.DOTALL)
    described = set(re.findall(r"^### (.*)$", text, re.MULTILINE))
    return [f"docs/errors.md: there is no section '{name}'" for name in sorted(used - described)] + [
        f"docs/errors.md: no error has the name '{name}'" for name in sorted(described - used)]


def headings(page: pathlib.Path) -> set:
    """The places that links can lead to, as GitHub names them."""
    result = set()
    text = re.sub(r"^ *```.*?^ *```$", "", page.read_text(encoding="utf-8"), flags=re.DOTALL | re.MULTILINE)
    for heading in re.findall(r"^#+ (.*)$", text, re.MULTILINE):
        place = re.sub(r"[^\w\- ]", "", heading.lower()).replace(" ", "-")
        number = 0
        while (place if number == 0 else f"{place}-{number}") in result:
            number += 1
        result.add(place if number == 0 else f"{place}-{number}")
    return result


if __name__ == "__main__":
    sys.exit(main())
