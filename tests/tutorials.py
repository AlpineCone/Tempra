#!/usr/bin/env python3
"""Follows the tutorials as a reader does, and makes sure that everything works on the way:

    tutorials.py <compiler> [--write] [--large] [<word in the name of a tutorial>...]

Each tutorial starts in an empty folder. A comment in front of a block of code says what the
reader does with it:

    <!-- file bill.tempra -->                       Makes this file, or replaces all of it
    <!-- add bill.tempra -->                        Puts it at the end of the file
    <!-- add bill.tempra after: void show( -->      Puts it behind what begins with this
    <!-- replace bill.tempra: void show( -->        Puts it in place of what begins with this
    <!-- not checked -->                            Leaves the block out
    <!-- large -->                                  Commands that need packages from the network and
                                                    a lot of time. Only `--large` runs them
    <!-- copy 05-.../a.tempra to b/a.tempra -->     Copies a file that another tutorial ends with. This
                                                    one and the next stand alone
    <!-- delete b/a.tempra -->                      Deletes a file

Lines with `import` go to those at the start of the file. What begins with a text is that line
with the comments in front of it, and everything up to its closing brace. `once` in front, as in
`<!-- once replace ... -->`, takes the change back after the next commands.

A block "```console" has commands after a `$`, and below them what they print. `…` stands for
anything in a line, or for any lines if it is alone. `<!-- typed: 84.50 | 3 -->` in front of it says what of that the reader types.
Commands that this computer lacks, such as `node`, are left out. Other blocks of Tempra are
checked by `docs.py`.

What the reader has at the end is in `docs/tutorials/finished`, and `--write` puts it there."""

import concurrent.futures
import dataclasses
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
TUTORIALS = ROOT / "docs" / "tutorials"
FINISHED = TUTORIALS / "finished"
BLOCK = re.compile(r"^<!-- copy (?P<source>\S+) to (?P<target>\S+) -->$|^<!-- delete (?P<gone>\S+) -->$|(?:^<!-- (?P<order>[^\n]*?) -->\n+)?^(?P<fence>`{3,})(?P<kind>\w*)\n(?P<text>.*?)^(?P=fence)$", re.DOTALL | re.MULTILINE)
CHANGE = re.compile(r"(?P<once>once )?(?P<what>file|add|replace) (?P<file>[^\s:]+?)(?:(?: after)?: (?P<start>.*))?$")


@dataclasses.dataclass
class Problem(Exception):
    text: str


def place_of(text: str, start: str) -> tuple[int, int]:
    """Where a declaration begins and ends, with the comments in front of it."""
    lines = text.splitlines(keepends=True)
    found = [i for i, line in enumerate(lines) if line.strip().startswith(start)]
    if len(found) != 1:
        raise Problem(f"{len(found)} lines begin with '{start}'")
    first = last = found[0]
    margin = lines[first][:len(lines[first]) - len(lines[first].lstrip())]
    while first > 0 and lines[first - 1].strip().startswith("//"):
        first -= 1
    if not re.search(r"[;,}]\s*(//.*)?$", lines[last]):
        while not re.match(re.escape(margin) + r"[}\])]", lines[last]):
            last += 1
            if last == len(lines):
                raise Problem(f"'{start}' has no end")
    return sum(map(len, lines[:first])), sum(map(len, lines[:last + 1]))


def with_imports(text: str, imports: list[str]) -> str:
    new = [line for line in imports if line not in text]
    if not new:
        return text
    old = re.findall(r"^(?:unsafe |public )?import .*\n", text, re.MULTILINE)
    rest = text
    for line in old:
        rest = rest.replace(line, "", 1)
    return "".join(sorted(old + new, key=import_order)) + "\n" + rest.lstrip("\n")


def import_order(line: str) -> str:
    return re.sub(r"^(unsafe |public )", "", line)


def change(folder: pathlib.Path, order: re.Match, block: str) -> None:
    path = folder / order["file"]
    if order["what"] == "file":
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(block, encoding="utf-8", newline="\n")
        return
    if not path.exists():
        raise Problem(f"there is no {order['file']} yet")
    text = path.read_text(encoding="utf-8")
    imports = re.findall(r"^(?:unsafe )?import .*\n", block, re.MULTILINE)
    block = re.sub(r"^(?:unsafe )?import .*\n", "", block, flags=re.MULTILINE).strip("\n") + "\n"
    if order["what"] == "replace":
        begin, end = place_of(text, order["start"])
        text = text[:begin] + fitted(block, text[begin:end]) + text[end:]
    elif order["start"]:
        begin, end = place_of(text, order["start"])
        # Fields and cases follow each other without an empty line.
        gap = "" if "\n" not in block.strip() and "\n" not in text[begin:end].strip() else "\n"
        text = text[:end] + gap + fitted(block, text[begin:end]) + text[end:]
    else:
        text = text.rstrip("\n") + "\n\n" + block
    path.write_text(with_imports(text, imports), encoding="utf-8", newline="\n")


def fitted(block: str, old: str) -> str:
    """The block with the margin of what it replaces."""
    margin = re.match(r" *", old)[0]
    own = re.match(r" *", block)[0]
    return "".join(margin + line.removeprefix(own) if line.strip() else line for line in block.splitlines(keepends=True))


def run(compiler: str, folder: pathlib.Path, here: pathlib.Path, command: str, typed: list[str]) -> tuple[pathlib.Path, str | None]:
    """The folder afterwards, and what the command printed, or None if this computer does not have it."""
    words = shlex.split(command)
    if words[0] == "cd":
        return (here / words[1]).resolve(), ""
    if words[0] == "tempra":
        words[0] = compiler
    elif words[0].startswith("./"):
        words[0] = str(here / words[0]) + (".exe" if os.name == "nt" else "")
    elif shutil.which(words[0]) is None:
        return here, None
    environment = {**os.environ, "NO_COLOR": "1", "TZ": "UTC"}
    done = subprocess.run(words, cwd=here, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                          errors="replace", input="".join(line + "\n" for line in typed), timeout=300, env=environment)
    printed = done.stdout.replace("\r\n", "\n").replace(str(folder), "/home/ada")
    if os.name == "nt":
        printed = re.sub(r"\\(?=\w)", "/", printed.replace(folder.as_posix(), "/home/ada")).replace(".exe\n", "\n")
    # What the compiler prepares once for all programs depends on what this computer has built before.
    return here, re.sub(r"^(compiling |\[\d+/\d+\] ).*\n", "", printed, flags=re.MULTILINE)


def follow(compiler: str, page: pathlib.Path) -> tuple[list[str], dict[str, str]]:
    """What goes wrong on the way, and the files at the end."""
    text = page.read_text(encoding="utf-8")
    problems = []
    with tempfile.TemporaryDirectory() as made:
        folder = pathlib.Path(made).resolve()
        here = folder
        kept = {}  # What the files were before something that is only there once.
        written = set()
        for block in BLOCK.finditer(text):
            if block["gone"]:
                (folder / block["gone"]).unlink()
                continue
            if block["source"]:
                path = folder / block["target"]
                shutil.copy(FINISHED / block["source"], path)
                written.add(path)
                continue
            line = text.count("\n", 0, block.start("text")) + 1
            order = block["order"] or ""
            if order == "not checked" or order == "large" and "--large" not in sys.argv or not order and block["kind"] != "console":
                continue
            try:
                if block["kind"] == "console":
                    here = follow_commands(compiler, folder, here, block["text"], order)
                    for path, old in kept.items():
                        path.write_text(old, encoding="utf-8", newline="\n")
                    kept.clear()
                    continue
                wanted = CHANGE.match(order)
                if wanted is None:
                    raise Problem(f"nobody knows what '{order}' means")
                path = folder / wanted["file"]
                if wanted["once"]:
                    kept.setdefault(path, path.read_text(encoding="utf-8"))
                change(folder, wanted, block["text"])
                written.add(path)
                if path.suffix == ".tempra":
                    done = subprocess.run([compiler, "format", "--check", path], cwd=folder, capture_output=True, text=True)
                    if done.returncode != 0 and not wanted["once"]:
                        raise Problem(f"'tempra format' would change this: {done.stdout}{done.stderr}")
            except Problem as problem:
                problems.append(f"{page.relative_to(ROOT)}:{line}: {problem.text}")
                break
        written |= {path for path in folder.rglob("project.tempra") if "libraries" not in path.parts}
        files = {path.relative_to(folder).as_posix(): path.read_text(encoding="utf-8") for path in sorted(written) if path.exists()}
    return problems, files


def follow_commands(compiler: str, folder: pathlib.Path, here: pathlib.Path, block: str, order: str) -> pathlib.Path:
    typed = [each.strip() for each in order.removeprefix("typed: ").split(" | ")] if order.startswith("typed: ") else []
    for part in re.split(r"^\$ ", block, flags=re.MULTILINE)[1:]:
        command, _, wanted = part.partition("\n")
        here, printed = run(compiler, folder, here, command, typed)
        if printed is None:
            continue
        place = 0
        for each in typed:  # A console shows what somebody types, but a program does not print it.
            found = wanted.find(each + "\n", place)
            if found < 0:
                raise Problem(f"'{each}' is not in the block")
            wanted = wanted[:found] + wanted[found + len(each) + 1:]
            place = found
        lines = [line.rstrip() for line in wanted.strip().split("\n")]
        pattern = "".join("(?:.*\n)*" if line == "…" else ".*".join(map(re.escape, line.split("…"))) + "\n" for line in lines)
        if "--show" in sys.argv:
            print(f"$ {command}\n{printed}")
        if not re.fullmatch(pattern, "".join(line.rstrip() + "\n" for line in printed.strip().split("\n"))):
            raise Problem(f"'{command}' prints\n{printed}")
    return here


def main() -> int:
    compiler = str(pathlib.Path(sys.argv[1]).resolve())
    words = [word for word in sys.argv[2:] if not word.startswith("--")]
    pages = [page for page in sorted(TUTORIALS.glob("[0-9]*.md")) if not words or any(word in page.name for word in words)]
    problems = []
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for page, (found, files) in zip(pages, pool.map(lambda page: follow(compiler, page), pages)):
            problems += found
            target = FINISHED / page.stem
            old = {path.relative_to(target).as_posix(): path.read_text(encoding="utf-8")
                   for path in target.rglob("*") if path.is_file()}
            if files == old or found or "--large" in sys.argv:
                continue
            if "--write" not in sys.argv:
                problems.append(f"{target.relative_to(ROOT)} is not what {page.name} ends with: run tests/tutorials.py <compiler> --write")
                continue
            shutil.rmtree(target, ignore_errors=True)
            for name, text in files.items():
                (target / name).parent.mkdir(parents=True, exist_ok=True)
                (target / name).write_text(text, encoding="utf-8", newline="\n")
    print("\n".join(problems + [f"tutorials: {len(pages)} followed, {len(problems)} problems"]))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
