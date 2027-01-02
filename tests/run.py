#!/usr/bin/env python3
"""Builds and runs programs, without optimization and with it. The comment at the
end of each program says what it prints, after `// prints:`. A program that has to
stop says so with `// stops: line: text`. `// with: file` names C code that belongs to it. `// tests: 5 tests, 3
failed` says how its tests end, and the lines after `// reports:` what they write to the error
output. Programs in C have the same comments.

With `--web`, the programs run as WebAssembly in Node, except those with a line
`// not on the web: reason`. Those with `// only on the web` run only then.

With `--target arm32-linux`, they run as programs for that target, and with `--runner qemu-arm` with the
help of that program. Those with a line `// only with 64 bits: reason` run only where addresses have 64."""

import concurrent.futures
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).parent / "run"
LEVELS = ["-O0", "-O2"]
isWeb = "--web" in sys.argv


def option(name: str) -> str | None:
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else None


target = "web" if isWeb else option("--target")
RUNNER = ["node"] if isWeb else [option("--runner")] if "--runner" in sys.argv else []
TARGET = ["--target", target] if target else []
isShort = target is not None and target.startswith(("x86-", "arm32-", "web", "armv"))


def expectations(text: str) -> tuple[str, str | None]:
    output = []
    stop = None
    isOutput = False
    for line in text.splitlines():
        if line.startswith("// stops: "):
            stop = line.removeprefix("// stops: ")
            isOutput = False
        elif line == "// prints:":
            isOutput = True
        elif isOutput:
            output.append(line.removeprefix("//").removeprefix(" ").rstrip())
    return "".join(line + "\n" for line in output), stop


def additions(path: pathlib.Path) -> list[pathlib.Path]:
    lines = path.read_text(encoding="utf-8").splitlines()
    return [path.parent / line.removeprefix("// with: ") for line in lines if line.startswith("// with: ")]


def runTests(compiler: str, path: pathlib.Path, level: str, text: str) -> list[str]:
    wanted, reports = text.split("// tests: ", 1)[1].split("\n// reports:\n")
    done = subprocess.run([compiler, "test", "--no-progress", level, *TARGET, *(["--runner", *RUNNER] if RUNNER else []), path.name], cwd=path.parent, capture_output=True, text=True, encoding="utf-8", timeout=300)
    problems = []
    if done.stdout.strip() != wanted:
        problems.append(f"{path.name} {level}: '{done.stdout.strip()}' and not '{wanted}'\n{done.stderr}")
    elif [line.rstrip() for line in done.stderr.splitlines() if not line.startswith("qemu: ")] != [line.removeprefix("//").strip(" ") if line == "//" else line.removeprefix("// ") for line in reports.splitlines()]:
        problems.append(f"{path.name} {level}: reports something else\n{done.stderr}")
    return problems


def run(compiler: str, path: pathlib.Path, level: str) -> list[str]:
    name = f"{path.name} {level}"
    text = path.read_text(encoding="utf-8")
    if "\n// tests: " in text:
        return runTests(compiler, path, level, text)
    output, stop = expectations(text)
    with tempfile.TemporaryDirectory() as folder:
        program = pathlib.Path(folder) / ("program.js" if isWeb else "program.exe")
        try:
            built = subprocess.run([compiler, "build", level, *TARGET, "-o", program, path, *additions(path)], capture_output=True, text=True, encoding="utf-8", timeout=300)
            if built.returncode != 0:
                return [f"{name}: does not build ({built.returncode})\n{built.stdout}{built.stderr}"]
            done = subprocess.run(RUNNER + [program], cwd=folder, capture_output=True, encoding="utf-8", timeout=60)
        except subprocess.TimeoutExpired as slow:
            return [f"{name}: '{slow.cmd[0]}' takes too long"]
    problems = [f"{name}: {built.stderr}"] if "warning:" in built.stderr else []
    # Spaces at the end of a line do not count, because the formatter takes them away.
    wanted = output.splitlines()
    found = [line.rstrip() for line in done.stdout.splitlines()]
    if found != wanted:
        first = next((i for i in range(min(len(wanted), len(found))) if wanted[i] != found[i]), min(len(wanted), len(found)))
        pair = [lines[first] if first < len(lines) else "nothing" for lines in (found, wanted)]
        problems.append(f"{name}: line {first + 1} of the output is\n    {pair[0]}\n  and not\n    {pair[1]}")
    if stop is None:
        if done.returncode != 0:
            problems.append(f"{name}: ended with {done.returncode}\n{done.stderr}")
    else:
        line, text = stop.split(": ", 1)
        if done.returncode == 0 or f":{line}:" not in done.stderr or text not in done.stderr:
            problems.append(f"{name}: ended with {done.returncode}, and the message\n{done.stderr}  has no '{stop}'")
    return problems


def main() -> int:
    given = [None, *sys.argv]
    compiler, *names = [each for before, each in zip(given[1:], given[2:]) if each not in ("--web", "--target", "--runner") and before not in ("--target", "--runner")]
    paths = [path for path in sorted([*ROOT.glob("*.tempra"), *ROOT.glob("*.c")]) if not names or path.stem in names]
    left = "\n// not on the web: " if isWeb else "\n// only on the web\n"
    paths = [path for path in paths if left not in path.read_text(encoding="utf-8")]
    paths = [path for path in paths if not isShort or "\n// only with 64 bits: " not in path.read_text(encoding="utf-8")]
    # The first one also compiles the C library, which the others can use then.
    jobs = [(path, level) for path in paths for level in LEVELS]
    problems = run(compiler, *jobs[0]) if jobs else []
    with concurrent.futures.ThreadPoolExecutor() as pool:
        problems += [problem for result in pool.map(lambda job: run(compiler, *job), jobs[1:]) for problem in result]
    print("\n".join(problems + [f"{len(paths)} programs, {len(problems)} problems"]))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
