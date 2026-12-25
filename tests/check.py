#!/usr/bin/env python3
"""Checks programs with the compiler, and compares the errors with those that the
programs expect. A line that ends with `//! text` must have an error that
contains the text, and no other line may have one. A last line
`// options: ...` gives the compiler more."""

import concurrent.futures
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).parent / "check"
MARK = re.compile(r"//! (.*)$")
ERROR = re.compile(r"^(?P<file>[^\n]*?):(?P<line>\d+):\d+: (?:error|warning): (?P<text>.*)$", re.M)


def run(compiler: str, path: pathlib.Path) -> list[str]:
    lines = path.read_text(encoding="utf-8").splitlines()
    options = lines[-1].removeprefix("// options: ").split() if lines[-1].startswith("// options: ") else []
    try:
        done = subprocess.run([compiler, "check", path, *options], capture_output=True, text=True, encoding="utf-8", timeout=60)
    except subprocess.TimeoutExpired:
        return [f"{path.name}: no answer after 60 seconds"]
    problems = []
    if done.returncode not in (0, 1):
        problems.append(f"{path.name}: the compiler ended with {done.returncode}")
    expected = {}
    for number, line in enumerate(lines, 1):
        if mark := MARK.search(line):
            expected[number] = mark[1]
    found = {}
    for error in ERROR.finditer(done.stderr):
        found.setdefault(int(error["line"]) if pathlib.Path(error["file"]).name == path.name else 0, []).append(error[0])
    for number, text in expected.items():
        if not any(text in error for error in found.get(number, [])):
            problems.append(f"{path.name}:{number}: expected an error with '{text}'")
    for number, errors in found.items():
        if number not in expected:
            problems += [f"{path.name}: not expected: {error}" for error in errors]
    return problems


def main() -> int:
    paths = [path for path in sorted(ROOT.glob("*.tempra")) if len(sys.argv) < 3 or path.stem in sys.argv[2:]]
    with concurrent.futures.ThreadPoolExecutor() as pool:
        problems = [problem for result in pool.map(lambda path: run(sys.argv[1], path), paths) for problem in result]
    print("\n".join(problems + [f"{len(paths)} programs, {len(problems)} problems"]))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
