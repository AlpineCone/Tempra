#!/usr/bin/env python3
"""Builds, runs and tests projects with the compiler."""

import json
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tarfile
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
        assert old in text, (path, old, problems)
        path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")

    with tempfile.TemporaryDirectory() as temporary:
        shop = pathlib.Path(temporary) / "shop"
        shutil.copytree(ROOT / "shop", shop, ignore=shutil.ignore_patterns("build"))
        expect(shop, ["check"], "")
        expect(shop, ["build"], "built build/O0/shop")
        expect(shop / "source", ["build", "--target", "arm64-linux", "-O2", "shop"], "built ../build/arm64-linux/O2/shop")
        change(shop / "source" / "main.tempra", "{\n", "{\n    val unused = 1;\n")
        expect(shop, ["check"], "'unused' is not used")
        expect(shop, ["check", "--warnings-as-errors"], "--warnings-as-errors", 1)
        expect(shop, ["build", "nothing"], "The project has no output 'nothing'", 1)
        expect(shop, ["run", "shop", "a", "b"], "Hello, Shop 7 2\n")
        expect(shop, ["run", "stockTool"], "1 7 7\n")
        expect(shop, ["run"], "Write the name of one after the command: shop, stockTool", 1)
        expect(shop, ["outputs"], "shop\tprogram\tsource/main.tempra\nstockTool\tprogram\tsource/tool.tempra\nshopParts\tlibrary\tsource/parts/prices.tempra\n")
        expect(shop, ["test"], "3 tests, 0 failed")
        expect(shop, ["test", "tool"], "1 test, 0 failed")

        # Names that are imported alone, also through another module.
        names = shop / "source" / "names.tempra"
        names.write_text("public import parts.prices { total };\nimport blocks2 { Size, makeSize };\nimport std.console { printLine };\n\n"
                         "Size both(Size a, Size b) => Size { width = a.width + b.width, ..a };\n"
                         "void main() { printLine(\"{total([1, 2])} {both(makeSize(), .{ width = 3 }).width} {makeSize().height}\"); }\n", encoding="utf-8", newline="\n")
        (shop / "source" / "blocks2.tempra").write_text("import names { total };\npublic struct Size { public int32 width; public int32 height = 2; }\n"
                                                        "public Size makeSize() => Size { width = total([4]) };\nint32 hidden() => 1;\n", encoding="utf-8", newline="\n")
        expect(shop, ["run", "source/names.tempra"], "3 7 2\n")
        code = names.read_text(encoding="utf-8")
        for old, new, text in [("{ Size, makeSize }", "{ Size, makeSize, hidden }", "'hidden' of the module 'blocks2' can be used only in its file"), ("makeSize().height", "blocks2.makeSize().height", "nothing named 'blocks2'"),
                               ("{ total }", "{ totall }", "totall")]:
            names.write_text(code.replace(old, new), encoding="utf-8", newline="\n")
            expect(shop, ["check", "source/names.tempra"], text, 1)

        # What is in a block can be used where the word in front of it allows it.
        blocks = shop / "source" / "blocks.tempra"
        blocks.write_text(
            "public\n{\n    struct Size\n    {\n        public { int32 width; int32 height; }\n        int32 hidden = 1;\n    }\n    int32 one() { return 1; }\n    Size makeSize() { return Size { width = 0, height = 0 }; }\n}\n"
            "internal { int32 two() { return 2; } }\nint32 three() { return 3; }\n", encoding="utf-8", newline="\n")
        use = shop / "source" / "useBlocks.tempra"
        code = "import blocks;\nimport std.console;\n\nvoid main()\n{\n    var size = blocks.makeSize();\n    size.width = blocks.one() + blocks.two();\n    console.printLine(\"{size.width}\");\n}\n"
        use.write_text(code, encoding="utf-8", newline="\n")
        expect(shop, ["run", "source/useBlocks.tempra"], "3\n")
        for old, new, text in [("blocks.two()", "blocks.three()", "'three' of the module 'blocks' can be used only in its file"), ("size.width = ", "size.hidden = ", "can be used only in its file")]:
            use.write_text(code.replace(old, new), encoding="utf-8", newline="\n")
            expect(shop, ["check", "source/useBlocks.tempra"], text, 1)

        project = shop / "project.tempra"
        original = project.read_text(encoding="utf-8")
        for old, new, text in [
            ('path = "libraries/letters"', 'path = "libraries/letters", hash = "00"', "were changed, and no longer fit the 'hash' of the package"),
            ("libraries/letters", "libraries/nothing", "The package 'letters' has no file"),
            ('"c/*.c"', '"c/*.cpp"', "There are no files 'c/*.cpp'"),
            ('name = "stockTool"', 'name = "shop"', "Two outputs have the name 'shop'"),
            ("Project project", "Project another", "A project file must say what the project is"),
        ]:
            change(project, old, new)
            expect(shop, ["check"], text, 1)
            project.write_text(original, encoding="utf-8", newline="\n")

        # An output can be C alone.
        (shop / "c" / "count.c").write_text('#include <stdio.h>\nint main(int count, char** texts) { printf("%d %s\\n", count, texts[1]); return 0; }\n', encoding="utf-8")
        (shop / "c" / "two.cpp").write_text('extern "C" int two() { return 2; }\n', encoding="utf-8")
        change(project, "outputs = [", 'outputs = [Output { name = "count", source = "c/count.c" }, ')
        expect(shop, ["run", "count", "a"], "2 a\n")
        project.write_text(original, encoding="utf-8", newline="\n")
        expect(shop, ["run", "c/count.c", "b"], "2 b\n")
        for kind in ["object", "static-library", "shared-library"]:
            expect(shop, ["build", "c/two.cpp", "--emit", kind, "-o", f"two-{kind}"], "")
        expect(shop, ["biuld"], "Did you mean 'tempra build'?", 2)
        expect(shop, ["build", "--no-progres"], "Did you mean '--no-progress'?", 2)
        (shop / "wrong.tempra").write_text(
            "import std.console;\n\nvoid main()\n{\n    val numbers = [1, 2, 3];\n    var place = 5;\n    console.printLine(\"{numbers[place]}\");\n}\n",
            encoding="utf-8", newline="\n")
        written = subprocess.run([compiler, "run", "wrong.tempra"], cwd=shop, capture_output=True, text=True, encoding="utf-8").stderr
        if "The program stopped: The index is out of range (index 5, length 3)." not in written:
            problems.append(f"an index that is out of range writes\n{written}")
        expect(shop, ["explain"], "moved-value")
        expect(shop, ["explain", "moved-value"], "This is right:")
        expect(shop, ["explain", "moved"], "moved-value", 1)
        expect(shop, ["build", "c/count.c", "--cpu", "abacus"], "LLVM knows no processor 'abacus'", 1)
        expect(shop, ["build", "c/count.c", "--cpu", "native", "-o", "native.exe"], "")
        (shop / "c" / "count.c").unlink()

        # A package brings along what it needs, but the names in there are not those of the project.
        change(project, ', Package { name = "letters", path = "libraries/letters" }', "")
        expect(shop, ["run", "shop", "a", "b"], "Hello, Shop 7 2\n")
        project.write_text(original, encoding="utf-8", newline="\n")
        moved = shop / "letters"
        (shop / "libraries" / "letters").rename(moved)
        change(project, "libraries/letters", "letters")
        expect(shop, ["run", "shop", "a", "b"], "Hello, Shop 7 2\n")
        change(project, ', Package { name = "letters", path = "letters" }', "")
        expect(shop, ["check"], "Add 'letters' to this project, or tell the authors of 'words'", 1)

        test_changes(pathlib.Path(temporary), expect, change, problems)
        test_libraries(pathlib.Path(temporary), expect, change, problems)

        # A new library, copied into a new program.
        folder = pathlib.Path(temporary)
        expect(folder, ["new", "--library", "adding"], "Made 'adding'")
        expect(folder / "adding", ["test"], "1 test, 0 failed")
        expect(folder, ["new", "app"], "Made 'app'")
        expect(folder / "app", ["run"], "Hello, world\n")
        test_parts(folder, expect, change, problems)
        test_packages(folder, expect, change, problems)
        test_clangd(folder, expect, change, problems)
        test_prebuilt(folder / "ready", expect, change, problems)
        test_projects_in_c(folder, expect, change, problems)
        test_without_system(folder, expect, problems)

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


def test_without_system(folder: pathlib.Path, expect, problems) -> None:
    """Numbers of all sizes without an operating system. The kernel of Linux runs these programs as well."""
    source = str(ROOT / "withoutSystem.tempra")
    for target in ["x64-none", "x86-none", "arm64-none", "arm32-none", "armv6m-none"]:
        for level in ["-O0", "-O2"]:
            expect(folder, ["build", source, level, "--target", target, "-o", target], f"built {target}")
            if sys.platform == "linux" and platform.machine() == "x86_64" and target.startswith("x"):
                found = subprocess.run([folder / target], capture_output=True, text=True, timeout=60).stdout
                if found != "int64 int128 uint100 int256 float16 bfloat16 float32 float64 float128 ":
                    problems.append(f"{target} {level} writes '{found}'")


def write_project(folder: pathlib.Path, text: str, **files: str) -> pathlib.Path:
    """Makes a project. The names of files have '__' for '/' and '_' for '.'."""
    for name, content in {"project_tempra": text, **files}.items():
        path = folder / name.replace("__", "/").replace("_", ".")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8", newline="\n")
    return folder


def test_libraries(folder, expect, change, problems) -> None:
    """Libraries that use others, down to one in C."""
    counter = 'Project project = Project\n{\n    name = "counter",\n    version = "1",\n    files = ["counter.c"],\n    includeFolders = ["."],\n};\n'
    code = {"counter_h": "int countUp(void);\n", "counter_c": '#include "counter.h"\nint countUp(void) { static int count = 40; return ++count; }\n'}
    user = ('Project project = Project\n{\n    name = "%s",\n    outputs = [Output { name = "%s", kind = .StaticLibrary, files = ["%s.c"] }],\n'
        '    libraries = ["m"],\n    packages = [Package { name = "counter", path = "libraries/counter" }],\n};\n')
    source = ('unsafe import c "counter.h" as counter;\n\nextern "C"\n{\n    int32 %sInC();\n}\n\n'
        'public extern "C" int32 %sCount()\n{\n    return counter.countUp() + unsafe %sInC();\n}\n')
    for name in ["left", "right"]:
        library = write_project(folder / "many" / name, user % (name, name, name),
            **{f"source__{name}_tempra": source % (name, name, name), f"{name}_c": f"int {name}InC(void) {{ return 0; }}\n"})
        write_project(library / "libraries" / "counter", counter, **code)
    app = write_project(folder / "many" / "app",
        'Project project = Project\n{\n    name = "app",\n    packages = [Package { name = "left", path = "../left" }, Package { name = "right", path = "../right" }],\n};\n',
        source__main_tempra='import left;\nimport right;\nimport std.console;\n\nvoid main()\n{\n    console.print("{left.leftCount()} {right.rightCount()}");\n}\n')
    # Both bring the same package, which is there once.
    expect(app, ["run"], "41 42")
    names = [line.split("\t")[:2] for line in expect(app, ["packages"], "").splitlines()]
    if names != [["left", "0.1.0"], ["right", "0.1.0"], ["left.counter", "1"]]:
        problems.append(f"'packages' lists {names}")
    change(folder / "many" / "right" / "libraries" / "counter" / "project.tempra", '"1"', '"2"')
    expect(app, ["check"], "'left' and 'right' use versions 1 and 2 of the package 'counter'.\n  help: Add it to this project", 1)
    change(app / "project.tempra", "packages = [", 'packages = [Package { name = "counter", path = "../right/libraries/counter" }, ')
    expect(app, ["run"], "41 42")
    expect(app, ["remove", "counter"], "The project 'app' does not use 'counter' anymore")
    expect(app, ["remove", "right"], "does not use 'right'")
    expect(app, ["add", "../right"], "The project 'app' uses 'right' now")
    expect(app, ["add", "../right"], "The project already uses 'right'", 1)
    expect(app, ["add", "."], "cannot use itself", 1)

    # The library has all of it, for programs that do not know about the project.
    expect(folder / "many" / "left", ["build"], "built build/O0/")
    library = next((folder / "many" / "left" / "build" / "O0").iterdir())
    (folder / "many" / "alone.tempra").write_text('import std.console;\n\nextern "C"\n{\n    int32 leftCount();\n}\n\n'
        'void main()\n{\n    console.print("{unsafe leftCount()}");\n}\n', encoding="utf-8")
    expect(folder / "many", ["run", "alone.tempra", "--", "x"], "leftCount", 1)
    expect(folder / "many", ["build", "alone.tempra", str(library), "-o", "alone.exe"], "")
    program = folder / "many" / "alone.exe"
    if program.exists():
        done = subprocess.run([str(program)], stdout=subprocess.PIPE, text=True, timeout=60)
        if done.stdout != "41":
            problems.append(f"a program with a static library wrote {done.stdout!r}")
    # Another library can take it in, and names what Windows has.
    change(folder / "many" / "left" / "project.tempra", '"m"', '"winmm"')
    change(folder / "many" / "left" / "left.c", "{ return 0; }", ";\nunsigned timeGetTime(void);\nint leftInC(void) { return timeGetTime() == 0; }")
    expect(folder / "many" / "left", ["build", "--target", "windows-x64"], "built build/windows-x64/O0/left.lib")
    (folder / "many" / "outer.tempra").write_text("public int32 one()\n{\n    return 1;\n}\n", encoding="utf-8")
    windows = "left/build/windows-x64/O0/left.lib"
    expect(folder / "many", ["build", "outer.tempra", windows, "--emit", "static-library", "--target", "windows-x64", "-o", "outer.lib"], "")
    expect(folder / "many", ["build", "alone.tempra", "outer.lib", "--target", "windows-x64", "-o", "alone.exe"], "")


def test_parts(folder, expect, change, problems) -> None:
    """Files in C with settings of their own, in a project and in a package that it uses."""
    part = 'Part { files = ["%s/*.*"], includeFolders = ["%s"], definitions = ["NUMBER=%d"], options = [%s] }'
    package = write_project(folder / "parts" / "second", 'Project project = Project\n{\n    name = "second",\n    parts = ['
        + part % ("two", "two", 2, '"-std=c++17"') + "],\n};\n", two__settings_h="#define LARGE 20\n",
        two__second_cpp="#include <settings.h>\n#include <string>\nstatic_assert(__cplusplus == 201703L);\n"
        'extern "C" int second(void) { return LARGE + NUMBER + (int)std::string("abc").size(); }\n')
    app = write_project(folder / "parts" / "app", 'Project project = Project\n{\n    name = "app",\n    parts = ['
        + part % ("one", "one", 1, "") + '],\n    packages = [Package { name = "second", path = "../second" }],\n};\n',
        one__settings_h="#define LARGE 10\n", one__first_c="#include <settings.h>\nint first(void) { return LARGE + NUMBER; }\n",
        source__main_tempra='import std.console;\n\nextern "C"\n{\n    int32 first();\n    int32 second();\n}\n\n'
        'void main()\n{\n    console.print("{first()} {second()}");\n}\n')
    expect(app, ["run"], "11 25")
    change(package / "project.tempra", "NUMBER=2", "NUMBER=3")
    expect(app, ["run"], "11 26")
    change(package / "project.tempra", "-std=c++17", "-fplugin=other.so")
    expect(app, ["run"], "A part cannot have the option '-fplugin=other.so'", 1)


def test_projects_in_c(folder, expect, change, problems):
    """Projects without any Tempra in them, and the versions of C and C++."""
    expect(folder, ["new", "--cpp", "inCpp"], "Made 'inCpp'. Go there and use 'tempra run'")
    app = folder / "inCpp"
    expect(app, ["run"], "Hello, world\n")
    expect(app, ["outputs"], "inCpp\tprogram\tsource/main.cpp\n")
    # A new file belongs to the project by itself, also in a folder.
    (app / "source" / "deep").mkdir()
    (app / "source" / "deep" / "version.cpp").write_text("long version() { return __cplusplus; }\n", encoding="utf-8")
    change(app / "source" / "main.cpp", "int main()", "long version();\n\nint main()")
    change(app / "source" / "main.cpp", '"Hello, world\\n"', "version() << ' ' << __cplusplus << '\\n'")
    expect(app, ["run"], "202302 202302\n")
    change(app / "project.tempra", '"c++23"', '"c++20"')
    expect(app, ["run"], "202002 202002\n")
    expect(app, ["build", "-O2"], "built build/O2/inCpp")
    expect(app, ["compile-commands"], "")
    if "-std=c++20" not in (app / "build" / "compile_commands.json").read_text(encoding="utf-8"):
        problems.append("clangd does not know the version of C++")
    change(app / "project.tempra", '"c++20"', '"c++21"')
    expect(app, ["build"], "There is no version 'c++21' of C++", 1)

    # Libraries keep their own version.
    expect(folder, ["new", "--library", "--c", "inC"], "Made 'inC'. Go there and use 'tempra build'")
    expect(folder / "inC", ["build"], "built build/O0/")
    change(folder / "inC" / "source" / "inC.c", "first + second", "first + second + (int)(__STDC_VERSION__ - 201710L)")
    change(app / "project.tempra", '"c++21"', '"c++20"')
    change(app / "project.tempra", "    includeFolders", '    packages = [Package { name = "inC", path = "../inC" }],\n    cStandard = "c11",\n    includeFolders')
    change(app / "source" / "main.cpp", "#include <iostream>", '#include <iostream>\n#include "inC.h"')
    change(app / "source" / "main.cpp", "version() <<", "addNumbers(2, 3) <<")
    expect(app, ["run"], "5 202002\n")
    # A library in C that is compiled already, whose only file is the one of its output.
    change(folder / "inC" / "project.tempra", 'kind = .StaticLibrary', 'kind = .StaticLibrary, source = "source/inC.c"')
    change(folder / "inC" / "project.tempra", '    files = ["source/**/*.c"],\n', "")
    expect(folder / "inC", ["pack"], "Packed 'inC'")
    change(app / "project.tempra", '"../inC"', '"../inC/build/pack"')
    expect(app, ["run"], "5 202002\n")
    expect(folder, ["new", "--library", "--cpp", "libraryInCpp"], "Made 'libraryInCpp'")
    expect(folder / "libraryInCpp", ["build"], "built build/O0/")
    expect(folder, ["new", "--c", "programInC"], "Made 'programInC'")
    expect(folder / "programInC", ["run"], "Hello, world\n")
    expect(folder, ["new", "--c", "--cpp", "both"], "'tempra new' needs the name of a new folder", 2)
    (folder / "one.cpp").write_text('#include <cstdio>\nint main() { std::printf("%ld\\n", __cplusplus); }\n', encoding="utf-8")
    expect(folder, ["run", "-std=c++17", "one.cpp"], "201703\n")
    expect(folder, ["run", "-std=c++18", "one.cpp"], "There is no version 'c++18' of C or C++", 2)


def test_clangd(folder, expect, change, problems) -> None:
    """What editors learn about C and C++, and that clangd in the compiler can work with it."""
    app = write_project(folder / "clangd", 'Project project = Project\n{\n    name = "sums",\n    outputs = [Output { name = "sums", source = "source/main.cpp", files = ["source/sums.c"] }],\n'
        '    includeFolders = ["include"],\n    definitions = ["START=1"],\n};\n',
        include__sums_h="#ifdef __cplusplus\nextern \"C\"\n#endif\nint sum(int a, int b);\n",
        source__sums_c='#include "sums.h"\n#include <stddef.h>\nint sum(int a, int b) { size_t all = a + b; return (int)all; }\n',
        source__main_cpp='#include "sums.h"\n#include <print>\n#include <vector>\n\nint main()\n{\n'
        '    std::vector<int> numbers = {START, 2};\n    std::println("{}", sum(numbers[0], numbers[1]));\n}\n')
    expect(app, ["run"], "3\n")
    expect(app, ["compile-commands"], "")
    path = app / "build" / "compile_commands.json"
    commands = json.loads(path.read_text(encoding="utf-8"))
    names = sorted(pathlib.Path(command["file"]).name for command in commands)
    if names != ["main.cpp", "sums.c"] or not all("-DSTART=1" in command["arguments"] for command in commands):
        problems.append(f"'tempra compile-commands' wrote {commands}")
    written = path.stat().st_mtime_ns
    expect(app, ["compile-commands"], "")
    if path.stat().st_mtime_ns != written:
        problems.append("'tempra compile-commands' wrote the same file again")
    expect(app, ["compile-commands", "other.cpp"], "-std=c++23")

    for name in ("source/main.cpp", "source/sums.c"):
        expect(app, ["clangd", f"--check={name}", "--compile-commands-dir=build", "--log=error"], "")
    change(app / "source" / "main.cpp", "numbers[1]", "numbers.last()")
    expect(app, ["clangd", "--check=source/main.cpp", "--compile-commands-dir=build", "--log=error"], "no member named 'last'", 3)


def test_changes(folder, expect, change, problems) -> None:
    """A build only does what is necessary, and never less."""
    app = write_project(
        folder / "changing",
        """Project project = Project
{
    name = "changing",
    includeFolders = ["c"],
    files = ["c/part.c"],
    outputs = [Output { name = "app", source = "source/main.tempra" }],
};
""",
        source__main_tempra="""import c "part.h" as part;
import numbers;
import std.console;

void main()
{
    val unused = 1;
    console.printLine("{part.fromHeader} {part.fromC()} {numbers.first()} {numbers.second<int32>(2)} {embed("text.txt").length}");
}
""",
        source__numbers_tempra="public int32 first()\n{\n    return 10;\n}\n\npublic T second<T : Integer>(T start)\n{\n    return start;\n}\n",
        source__text_txt="abc",
        c__part_h="enum { fromHeader = 1 };\nint fromC(void);\n",
        c__part_c='#include "part.h"\n#include "value.h"\nint fromC(void) { return VALUE; }\n',
        c__value_h="#define VALUE 5\n",
    )

    def build(level: str) -> bool:
        """Whether the program was written again."""
        program = app / "build" / level / ("app.exe" if os.name == "nt" else "app")
        before = program.stat().st_mtime_ns if program.exists() else 0
        # The same warnings come each time.
        expect(app, ["build", "-" + level], "'unused' is not used")
        return program.stat().st_mtime_ns != before

    for level in ("O0", "O2"):
        expect(app, ["run", "-" + level], "1 5 10 2 3\n")
        if problems:
            return
        for path, old, new, text in [
            ("source/main.tempra", '}")', '}!")', "1 5 10 2 3!\n"),
            ("source/numbers.tempra", "return 10", "return 11", "1 5 11 2 3!\n"),
            ("source/numbers.tempra", "return start", "return start + start", "1 5 11 4 3!\n"),
            ("source/text.txt", "abc", "abcd", "1 5 11 4 4!\n"),
            ("c/part.h", "= 1", "= 2", "2 5 11 4 4!\n"),
            ("c/value.h", "5", "6", "2 6 11 4 4!\n"),
        ]:
            if path.startswith("c/"):
                time.sleep(1.1)  # Clang only compares whole seconds.
            change(app / path, old, new)
            if not build(level):
                problems.append(f"a change in '{path}' did not change the program with -{level}")
            expect(app, ["run", "-" + level], text)
        if build(level):
            problems.append(f"the program was built again with -{level}, although nothing has changed")
        (app / "source" / "main.tempra").touch()
        if build(level):
            problems.append("the program was built again because of a new date")
        for path, old, new in [
            ("source/main.tempra", '}!")', '}")'),
            ("source/numbers.tempra", "return 11", "return 10"),
            ("source/numbers.tempra", "return start + start", "return start"),
            ("source/text.txt", "abcd", "abc"),
            ("c/part.h", "= 2", "= 1"),
            ("c/value.h", "6", "5"),
        ]:
            change(app / path, old, new)
    shutil.rmtree(app / "build")
    expect(app, ["run"], "1 5 10 2 3\n")

    # Files in C are named when they are compiled, but not those that are there already.
    (app / "c" / "more.c").write_text("int more(void) { return 1; }\n", encoding="utf-8", newline="\n")
    change(app / "project.tempra", '"c/part.c"', '"c/part.c", "c/more.c"')
    time.sleep(1.1)
    for step, text in [("c/more.c", "[1/1] c/more.c\n"), ("c/value.h", "[1/1] c/part.c\n"), ("", "")]:
        if step:
            (app / step).write_text((app / step).read_text(encoding="utf-8") + "// Changed\n", encoding="utf-8", newline="\n")
        written = expect(app, ["build"], text)
        if written.count("[1/") != (1 if step else 0):
            problems.append(f"after a change in {step!r}, the build wrote\n{written}")
    change(app / "source" / "numbers.tempra", "return 10;", "return 4711;")
    written = expect(app, ["build"], "] source/numbers.tempra\n")
    if "c/part.c" in written:
        problems.append(f"after a change in Tempra, the build wrote\n{written}")
    change(app / "source" / "numbers.tempra", "return 4711;", "return 10;")
    (app / "c" / "more.c").write_text("int more(void) { return 3; }\n", encoding="utf-8", newline="\n")
    if "[1/" in expect(app, ["build", "--no-progress"], ""):
        problems.append("--no-progress names files")

    # The time decides about the result only where a file asks for it, and not where it only names it.
    more = app / "c" / "more.c"
    for content, isMadeAgain in [("// __TIME__ and __DATE__\nint more(void) { return 2; }\n", False), ("const char *more(void) { return __TIME__; }\n", True)]:
        more.write_text(content, encoding="utf-8", newline="\n")
        time.sleep(1.1)
        expect(app, ["build"], "[1/1] c/more.c\n")
        with open(app / "source" / "main.tempra", "a", encoding="utf-8") as file:
            file.write("// Changed\n")
        if ("] c/more.c" in expect(app, ["build"], "")) != isMadeAgain:
            problems.append(f"a file was {'not ' if isMadeAgain else ''}compiled again with\n{content}")


def test_packages(folder, expect, change, problems) -> None:
    """Copies packages from Git repositories, updates them and removes them."""
    git = ["git", "-c", "user.name=Test", "-c", "user.email=test@example.com", "-c", "commit.gpgsign=false"]

    def commit(repository: pathlib.Path, *tags: str) -> None:
        for command in (["add", "."], ["commit", "--quiet", "-m", "More"], *(["tag", tag] for tag in tags)):
            subprocess.run([*git, *command], cwd=repository, check=True)

    app = folder / "app"
    adding = folder / "adding"
    subprocess.run([*git, "init", "--quiet", "--initial-branch=main"], cwd=adding, check=True)
    commit(adding, "v1.0", "v0.9")
    expect(app, ["add", adding.as_uri()], "Added 'adding' 0.1.0 to 'libraries/adding'")
    expect(app, ["add", adding.as_uri()], "The project already uses 'adding'.\n  help: 'tempra update adding'", 1)
    change(app / "source" / "main.tempra", '"Hello, world"', '"{adding.addNumbers(2, 3)}"')
    change(app / "source" / "main.tempra", "import std.console;", "import adding;\nimport std.console;")
    expect(app, ["run"], "5\n")
    expect(app, ["update"], "'adding' 0.1.0 is up to date")
    expect(app, ["format", "--check"], "")

    # Newer versions. One with another first number may need changes in the program.
    code = adding / "source" / "adding.tempra"
    change(code, "first + second", "first + second + 10")
    change(adding / "project.tempra", 'name = "adding",\n', 'name = "adding",\n    version = "1.10",\n')
    commit(adding, "v1.10", "v1.9")
    change(code, "+ 10", "+ 20")
    commit(adding, "v2.0")
    written = expect(app, ["update"], "Updated 'adding' 1.10, which was 0.1.0")
    if "There is also version v2.0 of 'adding'" not in written:
        problems.append(f"nothing about the newest version in\n{written}")
    expect(app, ["run"], "15\n")
    copy = app / "libraries" / "adding" / "source" / "adding.tempra"
    change(copy, "+ 10", "+ 11")
    expect(app, ["run"], "were changed, and no longer fit the 'hash' of the package", 1)
    expect(app, ["update"], "changes would be lost", 1)
    expect(app, ["update", "adding", "v2.0"], "changes would be lost", 1)
    expect(app, ["update", "adding", "v2.0", "--force"], "Updated 'adding'")
    expect(app, ["run"], "25\n")
    shutil.rmtree(app / "libraries")
    expect(app, ["run"], "'tempra update --missing' gets it", 1)
    expect(app, ["update", "--missing"], "Got 'adding' 1.10")
    expect(app, ["update", "--missing"], "Nothing is missing")
    expect(app, ["run"], "25\n")
    shutil.rmtree(app / "libraries")
    expect(app, ["update"], "Got 'adding' 1.10")
    expect(app, ["run"], "25\n")
    expect(app, ["update", "nothing"], "does not use a package 'nothing'", 1)
    expect(app, ["add", adding.as_uri() + "x"], "Cannot reach", 1)

    # A branch goes on, but the project stays at its commit. A commit as the version never changes.
    def newest(repository: pathlib.Path) -> str:
        return subprocess.run([*git, "rev-parse", "HEAD"], cwd=repository, check=True, capture_output=True, text=True).stdout.strip()

    listing = app / "project.tempra"
    first = newest(adding)
    expect(app, ["update", "adding", "main"], "Updated 'adding'")
    change(code, "+ 20", "+ 21")
    commit(adding)
    shutil.rmtree(app / "libraries")
    expect(app, ["update", "--missing"], "Got 'adding'")
    expect(app, ["run"], "25\n")
    if f'commit = "{first}"' not in listing.read_text(encoding="utf-8"):
        problems.append("the project does not list its commit")
    expect(app, ["update"], "Updated 'adding'")
    expect(app, ["run"], "26\n")
    expect(app, ["update", "adding", first], "Updated 'adding'")
    expect(app, ["update"], "'adding' 1.10 is up to date")
    expect(app, ["run"], "25\n")
    expect(app, ["update", "adding", "0" * 40], "Cannot get the commit", 1)
    change(code, "+ 21", "+ 20")
    commit(adding)

    # A repository with many packages, some of which need others.
    many = folder / "repository"
    shutil.copytree(adding, many / "numbers" / "summing", ignore=shutil.ignore_patterns(".git", "build"))
    change(many / "numbers" / "summing" / "project.tempra", 'version = "1.10",', 'packages = [Package { name = "basis", path = "../../basis" }],')
    change(many / "numbers" / "summing" / "source" / "adding.tempra", "+ 20", "+ basis.start()")
    change(many / "numbers" / "summing" / "source" / "adding.tempra", "/// Adds", "import basis;\n\n/// Adds")
    write_project(many / "basis", 'Project project = Project\n{\n    name = "basis",\n};\n', source__basis_tempra="public int32 start()\n{\n    return 30;\n}\n")
    (many / "other").mkdir()
    (many / "other" / "text.txt").write_text("nothing", encoding="utf-8")
    subprocess.run([*git, "init", "--quiet", "--initial-branch=main"], cwd=many, check=True)
    subprocess.run([*git, "config", "uploadpack.allowFilter", "true"], cwd=many, check=True)
    commit(many, "1.0")
    expect(app, ["vendor", many.as_uri(), "1.0", "numbers/summing"], "Added 'summing' 0.1.0 to 'libraries/summing', and what it needs: 'basis' 0.1.0")
    change(app / "source" / "main.tempra", "adding.addNumbers(2, 3)", "summing.addNumbers(2, 3)")
    change(app / "source" / "main.tempra", "import adding;", "import summing;")
    expect(app, ["run"], "35\n")
    if sorted(path.name for path in (app / "libraries").iterdir()) != ["adding", "basis", "summing"]:
        problems.append("'add' left something in 'libraries'")
    expect(app, ["add", many.as_uri(), "numbers/nothing"], "has no folder 'numbers/nothing'. It has basis, numbers, other", 1)
    expect(app, ["add", many.as_uri(), "../other"], "is not a folder in the repository", 2)
    shutil.rmtree(app / "libraries" / "summing")
    expect(app, ["update", "--missing"], "Got 'summing' 0.1.0")
    expect(app, ["run"], "35\n")
    expect(app, ["remove", "basis"], "'basis' cannot be removed, because 'summing' needs it", 1)
    expect(app, ["remove", "summing"], "does not use 'summing' anymore")
    expect(app, ["remove", "basis"], "does not use 'basis' anymore")
    expect(app, ["remove", "adding"], "does not use 'adding' anymore")
    if (app / "libraries").exists() or "packages = []" not in (app / "project.tempra").read_text(encoding="utf-8"):
        problems.append("'remove' left something behind")

    # A list that is made by a function is not changed.
    change(app / "project.tempra", "packages = []", "packages = more()")
    with open(app / "project.tempra", "a", encoding="utf-8") as file:
        file.write("\nList<Package> more()\n{\n    return [];\n}\n")
    expect(app, ["add", adding.as_uri(), "--version", "v1.0"], "so add this to 'packages' yourself:\nPackage\n{\n    name = \"adding\"")


def test_prebuilt(folder, expect, change, problems) -> None:
    """Packages that come with libraries in place of their files in C."""
    git = ["git", "-c", "user.name=Test", "-c", "user.email=test@example.com", "-c", "commit.gpgsign=false"]
    packages = folder / "packages"
    header = "#ifdef TINY_NO_TEN\nenum { ten = 0 };\n#else\nenum { ten = 10 };\n#endif\nint tiny(void);\n"
    write_project(packages / "tiny", 'Project project = Project\n{\n    name = "tiny",\n    includeFolders = ["include"],\n'
        '    parts = [Part { files = ["c/*.c"], includeFolders = ["c"] }],\n};\n',
        include__tiny_h=header, c__secret_h="#define SECRET 1\n", c__start_c='#include <stdio.h>\n__attribute__((constructor)) static void start(void) { puts("started"); }\n',
        c__tiny_c='#include <tiny.h>\n#include "secret.h"\nint tiny(void) { return ten + SECRET; }\n',
        LICENSE_txt="Free\n", tests__notes_txt="Not for programs\n")
    # This one has C++ and Tempra in it too.
    write_project(packages / "large", 'Project project = Project\n{\n    name = "large",\n    includeFolders = ["."],\n    files = ["large.cpp"],\n'
        '    packages = [Package { name = "tiny", path = "../tiny" }],\n};\n',
        large_h="int large(void);\n", large_cpp='#include <string>\nextern "C"\n{\n#include <tiny.h>\nint large(void) { return tiny() + (int)std::to_string(tiny()).size(); }\n}\n',
        source__large_tempra='unsafe import c "large.h" as inC;\n\npublic int32 count()\n{\n    return inC.large();\n}\n')
    subprocess.run([*git, "init", "--quiet", "--initial-branch=main"], cwd=packages, check=True)
    subprocess.run([*git, "config", "uploadpack.allowFilter", "true"], cwd=packages, check=True)

    def commit() -> None:
        subprocess.run([*git, "add", "."], cwd=packages, check=True)
        subprocess.run([*git, "commit", "--quiet", "-m", "More"], cwd=packages, check=True)

    releases = folder / "releases"

    def release(name: str) -> None:
        """What the workflow of TempraPackages does."""
        packed = folder / "packed" / name
        shutil.rmtree(packed, ignore_errors=True)
        for target in ([], ["--target", "web"]):
            expect(packages / name, ["pack", "-o", str(packed), "--setting", "TINY_NO_*", *target], f"Packed '{name}' for ")
        number = subprocess.run([*git, "rev-parse", f"HEAD:{name}"], cwd=packages, check=True, capture_output=True, text=True).stdout.strip()
        goal = releases / f"prebuilt-{name}-{number[:12]}"
        goal.mkdir(parents=True)
        for target in (packed / "prebuilt").iterdir():
            with tarfile.open(goal / f"{target.name}.tar.gz", "w:gz") as archive:
                archive.add(target, f"prebuilt/{target.name}")
        shutil.rmtree(packed / "prebuilt")
        with tarfile.open(goal / "package.tar.gz", "w:gz") as archive:
            archive.add(packed, ".")

    commit()
    os.environ["TEMPRA_PREBUILT"] = releases.as_uri()
    release("tiny")
    release("large")
    address = packages.as_uri()
    app = write_project(folder / "app", 'Project project = Project\n{\n    name = "app",\n};\n',
        source__main_tempra='import large;\nimport std.console;\n\nvoid main()\n{\n    console.print("{large.count()}");\n}\n')
    written = expect(app, ["add", address, "large"], "Added 'large' 0.1.0 to 'libraries/large', and what it needs: 'tiny' 0.1.0")
    if written.count("Getting the library of") != 2:
        problems.append(f"'add' did not get two libraries:\n{written}")
    there = {path.relative_to(app / "libraries").as_posix() for path in (app / "libraries").rglob("*.*") if path.is_file() and path.parent.parent.name != "prebuilt"}
    wanted = {f"{name}/{file}" for name in ("large", "tiny") for file in ("project.tempra", "prebuilt.txt", ".gitignore")}
    wanted |= {"large/large.h", "large/source/large.tempra", "tiny/include/tiny.h", "tiny/LICENSE.txt"}
    if there != wanted:
        problems.append(f"packages with libraries have {sorted(there)}")
    for level in ("-O0", "-O2"):
        written = expect(app, ["run", level], "13")
        if "started" not in written:
            problems.append("a file that nobody asks for is missing in the program")
        if ".c" in written:
            problems.append(f"a package with a library was compiled:\n{written}")
    expect(app, ["check"], "")
    expect(app, ["update"], "'large' 0.1.0 is up to date")

    # Libraries for other targets come when they are wanted.
    expect(app, ["build", "--target", "web"], "'tempra update --missing --target web' gets it", 1)
    expect(app, ["update", "--missing", "--target", "web"], "Got what was missing of 'tiny'")
    expect(app, ["build", "--target", "web"], "built build/web/O0/app.js")
    expect(app, ["update", "--missing", "--target", "web"], "Nothing is missing")
    expect(app, ["build", "--target", "x64-android"], "The package 'large' has no library for x64-android.\n  help: 'tempra update large --sources'", 1)
    for library in (app / "libraries" / "tiny" / "prebuilt").rglob("library.*"):
        library.write_bytes(b"wrong")
    expect(app, ["run"], "is not the library of the package 'tiny' anymore", 1)
    expect(app, ["update", "--missing"], "Got what was missing of 'tiny'")
    shutil.rmtree(app / "libraries" / "large")
    shutil.rmtree(app / "libraries" / "tiny" / "prebuilt")
    expect(app, ["run"], "'tempra update --missing' gets it", 1)
    expect(app, ["update", "--missing"], "Got 'large' 0.1.0")
    expect(app, ["run"], "13")

    # Source files, for one of them and back.
    listing = app / "project.tempra"
    original = listing.read_text(encoding="utf-8")
    change(listing, '    name = "app",', '    name = "app",\n    definitions = ["TINY_NO_TEN"],')
    expect(app, ["run"], "'TINY_NO_TEN' changes the package 'large', but its library was compiled without that", 1)
    expect(app, ["update", "--sources"], "Updated 'tiny' 0.1.0")
    expect(app, ["run"], "2")
    if "prebuilt" in listing.read_text(encoding="utf-8") or not (app / "libraries" / "tiny" / "c" / "secret.h").exists():
        problems.append("'update --sources' did not get the source files")
    expect(app, ["update"], "'tiny' 0.1.0 is up to date")
    listing.write_text(listing.read_text(encoding="utf-8").replace('    definitions = ["TINY_NO_TEN"],\n', ""), encoding="utf-8", newline="\n")
    expect(app, ["update", "--prebuilt"], "Updated 'tiny' 0.1.0")
    if listing.read_text(encoding="utf-8") != original:
        problems.append(f"after '--sources' and '--prebuilt', the project is\n{listing.read_text(encoding='utf-8')}")
    expect(app, ["run"], "13")

    # A version without libraries.
    change(packages / "tiny" / "c" / "secret.h", "1", "2")
    commit()
    expect(app, ["update", "tiny"], "nobody has made its libraries yet, so this one stays")
    expect(app, ["run"], "13")
    release("tiny")
    expect(app, ["update", "tiny"], "Updated 'tiny' 0.1.0")
    expect(app, ["run"], "14")
    expect(app, ["remove", "large"], "does not use 'large' anymore")
    expect(app, ["remove", "tiny"], "does not use 'tiny' anymore")
    if (app / "libraries").exists():
        problems.append("'remove' left libraries behind")
    expect(app, ["add", address, "large", "--sources"], "Added 'large' 0.1.0")
    expect(app, ["run"], "14")
    if "prebuilt" in listing.read_text(encoding="utf-8"):
        problems.append("'add --sources' got libraries")
    shutil.rmtree(app / "libraries")
    listing.write_text('Project project = Project\n{\n    name = "app",\n    definitions = ["TINY_NO_TEN"],\n};\n', encoding="utf-8", newline="\n")
    expect(app, ["add", address, "large"], "The project defines 'TINY_NO_TEN', which changes the package, so this gets source files")
    expect(app, ["run"], "3")
    del os.environ["TEMPRA_PREBUILT"]
    expect(packages / "tiny", ["pack", "--nothing"], "'tempra pack' does not take these arguments", 2)


if __name__ == "__main__":
    sys.exit(main())
