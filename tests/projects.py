#!/usr/bin/env python3
"""Builds, runs and tests projects with the compiler."""

import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).parent / "projects"


def main() -> int:
    compiler = str(pathlib.Path(sys.argv[1]).resolve())
    problems = []

    def expect(folder: pathlib.Path, arguments: list[str], text: str, code: int = 0) -> str:
        done = subprocess.run([compiler, *arguments], cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", timeout=300)
        if done.returncode != code or text not in done.stdout:
            problems.append(f"'tempra {' '.join(arguments)}' ended with {done.returncode} and wrote\n{done.stdout}  instead of {code} and\n{text}")
        return done.stdout

    def change(path: pathlib.Path, old: str, new: str) -> None:
        text = path.read_text(encoding="utf-8")
        assert old in text, (path, old)
        path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")

    with tempfile.TemporaryDirectory() as temporary:
        shop = pathlib.Path(temporary) / "shop"
        shutil.copytree(ROOT / "shop", shop, ignore=shutil.ignore_patterns("build"))
        expect(shop, ["check"], "")
        expect(shop, ["build"], "built build/O0/shop")
        expect(shop / "source", ["build", "--target", "arm64-linux", "-O2", "shop"], "built ../build/arm64-linux/O2/shop")
        expect(shop, ["build", "nothing"], "the project has no output 'nothing'", 1)
        expect(shop, ["run", "shop", "a", "b"], "Hello, Shop 7 2\n")
        expect(shop, ["run", "stockTool"], "1 7 7\n")
        expect(shop, ["run"], "give the name of one", 1)
        expect(shop, ["test"], "3 tests, 0 failed")
        expect(shop, ["test", "tool"], "1 test, 0 failed")

        project = shop / "project.tempra"
        original = project.read_text(encoding="utf-8")
        for old, new, text in [
            (', Package { name = "letters", path = "libraries/letters" }', "", "the package 'words' uses 'letters', which this project does not list"),
            ('path = "libraries/letters"', 'path = "libraries/letters", hash = "00"', "are not those that 'project.tempra' names"),
            ("libraries/letters", "libraries/nothing", "the package 'letters' has no file"),
            ('"c/*.c"', '"c/*.cpp"', "there are no files 'c/*.cpp'"),
            ('name = "stockTool"', 'name = "shop"', "two outputs have the name 'shop'"),
            ("Project project", "Project another", "this file has to say what the project is"),
        ]:
            change(project, old, new)
            expect(shop, ["check"], text, 1)
            project.write_text(original, encoding="utf-8", newline="\n")

        # A new library, copied into a new program.
        folder = pathlib.Path(temporary)
        expect(folder, ["new", "--library", "adding"], "made 'adding'")
        expect(folder / "adding", ["test"], "1 test, 0 failed")
        expect(folder, ["new", "app"], "made 'app'")
        expect(folder / "app", ["run"], "Hello, world\n")
        git = ["git", "-c", "user.name=Test", "-c", "user.email=test@example.com", "-c", "commit.gpgsign=false"]
        for command in (["init", "--quiet"], ["add", "."], ["commit", "--quiet", "-m", "First"], ["tag", "1.0"]):
            subprocess.run([*git, *command], cwd=folder / "adding", check=True)
        copied = expect(folder / "app", ["vendor", (folder / "adding").as_uri(), "1.0"], "copied it to 'libraries/adding'")
        package = copied.splitlines()[-1].strip()
        change(folder / "app" / "project.tempra", "};", f"    packages = [{package}],\n}};")
        change(folder / "app" / "source" / "main.tempra", '"Hello, world"', '"{adding.addNumbers(2, 3)}"')
        change(folder / "app" / "source" / "main.tempra", "import std.console;", "import adding;\nimport std.console;")
        expect(folder / "app", ["run"], "5\n")
        change(folder / "app" / "libraries" / "adding" / "source" / "adding.tempra", "first + second", "first - second")
        expect(folder / "app", ["run"], "are not those that 'project.tempra' names", 1)

        # A library from a repository that has many of them.
        many = folder / "many"
        shutil.copytree(folder / "adding", many / "numbers" / "summing", ignore=shutil.ignore_patterns(".git", "build"))
        (many / "other").mkdir()
        (many / "other" / "text.txt").write_text("nothing", encoding="utf-8")
        for command in (["init", "--quiet"], ["config", "uploadpack.allowFilter", "true"], ["add", "."], ["commit", "--quiet", "-m", "First"], ["tag", "1.0"]):
            subprocess.run([*git, *command], cwd=many, check=True)
        expect(folder / "app", ["vendor", many.as_uri(), "1.0", "numbers/summing"], "copied it to 'libraries/summing'")
        if sorted(path.name for path in (folder / "app" / "libraries").iterdir()) != ["adding", "summing"]:
            problems.append("'vendor' left something in 'libraries'")
        expect(folder / "app", ["vendor", many.as_uri(), "1.0", "numbers/nothing"], "has no folder 'numbers/nothing'", 1)
        expect(folder / "app", ["vendor", many.as_uri(), "1.0", "../other"], "is not the name of a folder", 2)

        # What is kept of C++ headers must follow them when they change.
        headers = folder / "headers"
        headers.mkdir()
        (headers / "outer.hpp").write_text('#include "inner.hpp"\n', encoding="utf-8")
        (headers / "main.tempra").write_text('import cpp "outer.hpp" as outer;\nimport std.console;\n\n'
            'void main()\n{\n    console.print("{outer.amount()} {outer.Limit}");\n}\n', encoding="utf-8")
        for value, age in [(1, 100), (2, 50), (3, 0), (4, 0)]:
            inner = headers / "inner.hpp"
            inner.write_text(f"#define Limit {value}\ninline int amount() {{ return {value}; }}\n", encoding="utf-8")
            os.utime(inner, (time.time() - age, time.time() - age))
            for _ in range(2):
                written = expect(headers, ["run", "main.tempra"], f"{value} {value}")
                assert "error" not in written, written
        change(headers / "inner.hpp", "amount", "count")
        expect(headers, ["check", "main.tempra"], "amount", 1)

    print("\n".join(problems + [f"projects: {len(problems)} problems"]))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
