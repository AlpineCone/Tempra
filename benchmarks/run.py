#!/usr/bin/env python3
"""<compiler> [-O2] [names...]: measures the programs of this folder against the same ones in C or C++.

Tempra compiles both, so the same LLVM makes the code of both. Clang and GCC are measured as well
if they are installed, and a line stands for what they cannot compile. No program multiplies and adds in one step, which C allows on some processors
and which gives other results. Each number is the shortest of several runs, in milliseconds."""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

folder = pathlib.Path(__file__).resolve().parent
rounds = 5


def memory_of(process):
    """The most memory that a program had on Windows, in KB."""
    import ctypes
    from ctypes import wintypes

    class Counters(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD), *((name, ctypes.c_size_t) for name in ("peak", "now", "a", "b", "c", "d", "e", "f"))]

    counters = Counters(size=ctypes.sizeof(Counters))
    ctypes.windll.psapi.GetProcessMemoryInfo(wintypes.HANDLE(int(process._handle)), ctypes.byref(counters), counters.size)
    return counters.peak // 1024


def measure(program):
    started = time.perf_counter()
    process = subprocess.Popen([program], stdout=subprocess.PIPE)
    text = process.stdout.read()
    if os.name == "nt":
        process.wait()
        taken = time.perf_counter() - started
        memory = memory_of(process)
    else:
        _, status, usage = os.wait4(process.pid, 0)
        taken = time.perf_counter() - started
        process.returncode = os.waitstatus_to_exitcode(status)
        memory = usage.ru_maxrss // (1024 if sys.platform == "darwin" else 1)
    if process.returncode != 0:
        raise SystemExit(f"{program} ended with {process.returncode}")
    return taken * 1000, memory // 1024, text.replace(b"\r\n", b"\n")


def main():
    compiler, *others = sys.argv[1:]
    compiler = str(pathlib.Path(compiler).resolve())
    level = next((each for each in others if each.startswith("-O")), "-O2")
    names = [each for each in others if not each.startswith("-O")] or sorted(each.stem for each in folder.glob("*.tempra"))
    kinds = ["Tempra", "C/C++", *(each for each in ("clang", "gcc") if shutil.which(each))]
    print(f"{level:<12}" + "".join(f"{each:>10}" for each in kinds) + "   Tempra : C/C++   memory in MB")
    shares = []
    with tempfile.TemporaryDirectory() as place:
        for name in names:
            other = next(each for each in (folder / f"{name}.c", folder / f"{name}.cpp") if each.exists())
            isC = other.suffix == ".c"
            programs = []
            for kind in kinds:
                program = f"{place}/{name}-{kind.replace('/', '')}{'.exe' if os.name == 'nt' else ''}"
                if kind == "Tempra":
                    command = [compiler, "build", level, str(folder / f"{name}.tempra"), "-o", program]
                elif kind == "C/C++":
                    command = [compiler, "build", level, str(other), "-o", program]
                else:
                    command = [kind if isC else {"clang": "clang++", "gcc": "g++"}[kind], level, *([] if isC else ["-std=c++20"]), "-ffp-contract=off", str(other), *([] if os.name == "nt" else ["-lm"]), "-o", program]
                # The C++ library of some systems lacks a function, or wants a newer compiler.
                built = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")
                if built.returncode != 0 and kind == "Tempra":
                    raise SystemExit(built.stdout + built.stderr)
                programs.append(program if built.returncode == 0 else None)
            best = [(float("inf"), 0)] * len(programs)
            texts = [b""] * len(programs)
            for _ in range(rounds):
                for i, program in enumerate(programs):
                    if program is None:
                        continue
                    taken, memory, texts[i] = measure(program)
                    best[i] = min(best[i], (taken, memory))
            if any(each != texts[0] for each, program in zip(texts, programs) if program is not None):
                raise SystemExit(f"{name}: the programs do not agree: {texts}")
            row = f"{name:<12}" + "".join(f"{'-':>10}" if program is None else f"{taken:>10.0f}" for (taken, _), program in zip(best, programs))
            if programs[1] is not None:
                shares.append(best[0][0] / best[1][0])
                row += f"{shares[-1]:>12.2f}      {best[0][1]:>5} : {best[1][1]}"
            print(row, flush=True)
    average = 1.0
    for each in shares:
        average *= each ** (1 / len(shares))
    print(f"\nTempra takes {average:.2f} times as long as C/C++ on average.")


main()
