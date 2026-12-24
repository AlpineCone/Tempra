#!/usr/bin/env python3
"""Puts a messy file into the usual style, and makes sure that the library and the tests have it."""

import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).parent


def main() -> int:
    compiler = sys.argv[1]
    problems = []

    def format(text: str) -> str:
        done = subprocess.run([compiler, "format", "-"], input=text.encode(), capture_output=True)
        if done.returncode != 0:
            problems.append(done.stderr.decode())
        return done.stdout.decode().replace("\r\n", "\n")

    wanted = (ROOT / "format" / "neat.txt").read_text(encoding="utf-8")
    for name in ("messy.txt", "neat.txt"):
        found = format((ROOT / "format" / name).read_text(encoding="utf-8"))
        if found != wanted:
            problems.append(f"{name} becomes\n{found}")
    folders = [ROOT.parent / "library", ROOT / "run", ROOT / "check", ROOT / "projects"]
    done = subprocess.run([compiler, "format", "--check", *folders], capture_output=True, text=True, encoding="utf-8")
    if done.returncode != 0:
        problems.append(f"these files are not in the usual style:\n{done.stdout}{done.stderr}")
    print("\n".join(problems + [f"format: {len(problems)} problems"]))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
