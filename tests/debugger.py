"""Stops programs in GDB and LLDB, and checks what they show.

Usage: debugger.py <path to tempra>
"""

import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

SOURCE = pathlib.Path(__file__).parent / "debugger" / "values.tempra"

# Which debugger shows what: each text has to be in what it prints.
GDB = [
    # At the first line of a function, its parameters have their values.
    "Breakpoint 1, total (person=..., extra=4)",
    'person = {name = "Ada", age = 36, marks = List<int32>, length 3 = {1, 2, 3}}',
    "extra = 4",
    "Breakpoint 2, main ()",
    "sum = 10",
    'ages = Map<string, int32>, length 1 = {["Ada"] = 36}',
    "part = []int32, length 2 = {2, 3}",
    'text = "hello"',
    "color = Green",
    'shape = .Named = {value0 = "box", value1 = 7}',
    "nobody = null",
    'number = fail = {error = Red}',
    'words = Set<string>, length 2 = {"a", "b"}',
    "std/console.tempra",
]
LLDB = [
    'name = "Ada"',
    "age = 36",
    "marks = length 3",
    "[2] = 3",
    'shape = .Named',
    'value0 = "box"',
    "color = Green",
    "nobody = null",
    'number = fail',
    "error = Red",
    'text = "hello"',
    "part = length 2",
    'key 0 = "Ada"',
    "value 0 = 36",
    "sum = 10",
]


def lineOf(text):
    return next(i for i, line in enumerate(SOURCE.read_text().splitlines(), 1) if text in line)


def run(command, folder):
    done = subprocess.run(
        command, cwd=folder, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100
    )
    return done.stdout.decode("utf-8", "replace")


def stopsAt(compiler, program, line):
    """Asks for the program before the breakpoints, as Visual Studio Code does."""
    requests = [
        ("initialize", {"adapterID": "tempra"}),
        ("launch", {"program": program}),
        ("setBreakpoints", {"source": {"path": str(SOURCE)}, "breakpoints": [{"line": line}]}),
        ("configurationDone", {}),
    ]
    adapter = subprocess.Popen([compiler, "debug-adapter"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    for number, (command, arguments) in enumerate(requests, 1):
        text = json.dumps({"seq": number, "type": "request", "command": command, "arguments": arguments}).encode()
        adapter.stdin.write(b"Content-Length: %d\r\n\r\n%s" % (len(text), text))
    adapter.stdin.flush()
    events = []
    while events[-1:] not in (["stopped"], ["terminated"]):
        header = adapter.stdout.readline()
        if not header:
            break
        adapter.stdout.readline()
        events.append(json.loads(adapter.stdout.read(int(header.split(b":")[1]))).get("event"))
    adapter.kill()
    return "stopped" in events


def main():
    compiler = pathlib.Path(sys.argv[1]).resolve()
    if sys.platform != "linux":
        print("debugger: only tested on Linux")
        return 0
    problems = 0
    with tempfile.TemporaryDirectory() as folder:
        subprocess.run([compiler, "build", "-g", SOURCE, "-o", f"{folder}/values"], check=True)
        script = run([compiler, "debug-adapter", "--describe"], folder).splitlines()[1]
        stop = lineOf("console.printLine")
        gdb = ["gdb", "-q", "-batch", "-x", script, "-ex", "break total", "-ex", f"break values.tempra:{stop}"]
        gdb += ["-ex", "run", "-ex", "info args", "-ex", "continue", "-ex", "info locals"]
        gdb += ["-ex", "break printLine", "-ex", "continue", "./values"]
        lldb = ["lldb", "-b", "-o", f"command script import {script}", "-o", f"breakpoint set -f values.tempra -l {stop}"]
        lldb += ["-o", "run", "-o", "frame variable", "./values"]
        for command, expected in ((gdb, GDB), (lldb, LLDB)):
            if shutil.which(command[0]) is None:
                print(f"debugger: there is no {command[0]} here")
                continue
            output = run(command, folder)
            missing = [text for text in expected if text not in output]
            if missing:
                problems += 1
                print(f"{command[0]} does not show {missing}:\n{output}")
        if shutil.which("gdb") and not stopsAt(compiler, f"{folder}/values", stop):
            problems += 1
            print("a breakpoint of an editor is not hit")
        # The function 'main' of the program keeps its lines in fast programs, too.
        subprocess.run([compiler, "build", "-O2", "-g", SOURCE, "-o", f"{folder}/fast"], check=True)
        if shutil.which("gdb") and not stopsAt(compiler, f"{folder}/fast", stop):
            problems += 1
            print("a breakpoint in a fast program is not hit")
    print(f"debugger: {problems} problems")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
