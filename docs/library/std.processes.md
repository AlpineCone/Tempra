# std.processes

This program, and others that it starts. What stands behind the name of this program
where it was started comes to `main([]string arguments)`.

```tempra
import std.console;
import std.processes;

!void main([]string arguments)
{
    val result = try processes.runForOutput(["git", "--version"]);
    if (result.exitCode != 0)
    {
        processes.exit(1);
    }
    console.print(result.output);
}
```

| Name | What it is |
|---|---|
| [`ProcessError`](#processerror) | Why a program could not be started. |
| [`arguments`](#arguments) | What was written behind the name of the program, as `main([]string arguments)` gets it. |
| [`exit`](#exit) | Ends the program now. |
| [`programPath`](#programpath) | The path of the file that this program is in, or null if the system does not know it. |
| [`environment`](#environment) | The value of an environment variable, or null if there is none with this name. |
| [`StartOptions`](#startoptions) | How a program is started. |
| [`Process`](#process) | A program that was started and may still run. |
| [`start`](#start) | Starts a program and does not wait for it. |
| [`run`](#run) | Runs a program and waits for its end. |
| [`Outcome`](#outcome) | What a program did. |
| [`runForOutput`](#runforoutput) | Runs a program like `run`, and keeps what it writes to its output. |

### ProcessError

```tempra declaration
type ProcessError = system.SystemError
```

Why a program could not be started. The cases are those of [`system.SystemError`](std.system.md#systemerror).

## This program

### arguments

```tempra declaration
own []string arguments()
```

What was written behind the name of the program, as `main([]string arguments)` gets it.

### exit

```tempra declaration
never exit(int32 code)
```

Ends the program now. Nothing after this runs, not even what `defer` says. The code is
0 if all went well.

### programPath

```tempra declaration
?string programPath()
```

The path of the file that this program is in, or null if the system does not know it.

### environment

```tempra declaration
?string environment(str name)
```

The value of an environment variable, or null if there is none with this name.

## Other programs

### StartOptions

```tempra declaration
struct StartOptions
```

How a program is started.

- `string folder = ""`

  The folder that the program works in. Without it, that of this program.

- `Map<string, string> environment = Map<string, string>()`

  Environment variables that the program gets besides those of this program, or with
  another value than here.

- `bool connectsInput = false`

  Whether this program writes what the other one reads.

- `bool connectsOutput = false`

  Whether this program reads what the other one writes.

- `bool joinsErrors = false`

  Whether errors go to the same place as the output.

- `bool isSeparate = false`

  Whether `stop` also ends what the program has started. Ctrl+C in a console does not
  reach the program then.

### Process

```tempra declaration
struct Process
```

A program that was started and may still run. When this value ends, it waits until the
program has ended.

- `?files.File input`

  What the program reads, with `connectsInput`. It must be closed with `closeInput` if
  the program reads to the end.

- `?files.File output`

  What the program writes, with `connectsOutput`. This should be read to the end before
  `wait`, because a program that can write nothing more may stop early.

- `void closeInput() var`

  Tells the program that nothing more comes.

- `void stop() var`

  Ends the program now, whatever it does.

- `ProcessError!int32 wait() own`

  Waits until the program has ended, and returns its exit code, or 128 and the number
  of the signal that ended it.

- `void detach() own`

  Lets the program go on alone.

### start

```tempra declaration
ProcessError!Process start([]str command, StartOptions options = StartOptions {})
```

Starts a program and does not wait for it. The first text is its name or path, and the
others are its arguments. No shell reads them, so they can have any character but zero.

    var program = try processes.start(["sort"], processes.StartOptions { connectsInput = true });
    if (program.input != null)
    {
        try program.input.writeText("b\na\n");
    }
    program.closeInput();
    val code = try program.wait();

### run

```tempra declaration
ProcessError!int32 run([]str command)
```

Runs a program and waits for its end. The first text is its name or path, and the others
are its arguments. Returns the exit code of the program, which is 128 and the number of
the signal if one ended it.

### Outcome

```tempra declaration
struct Outcome
```

What a program did.

- `int32 exitCode`

  Usually 0 if all went well.

- `string output`

  What the program wrote.

### runForOutput

```tempra declaration
ProcessError!Outcome runForOutput([]str command)
```

Runs a program like [`run`](#run), and keeps what it writes to its output. What it reports as an
error still goes where that of this program goes.
