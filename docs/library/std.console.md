# std.console

Text for the user of the program, and from the user.

```tempra
import std.console;

void main()
{
    console.print("What is your name? ");
    val name = console.readLine() ?? return;
    console.printLine("Hello, {name}!");
}
```

Braces put any value into a text, and a format can follow after a `:`, as in `{price:.2}`.

| Name | What it is |
|---|---|
| [`printLine`](#printline) | Writes a line to the output of the program, such as `console.printLine("Hello, {name}! 2 + 2 is {2 + 2}.");`. |
| [`print`](#print) | Writes to the output of the program without starting a new line after it. |
| [`printErrorLine`](#printerrorline) | Writes a line where programs report problems. |
| [`printError`](#printerror) | The same without starting a new line after it. |
| [`readLine`](#readline) | Reads the next line of the input, without its end. |

### printLine

```tempra declaration
void printLine(Format text)
```

Writes a line to the output of the program, such as
`console.printLine("Hello, {name}! 2 + 2 is {2 + 2}.");`.

### print

```tempra declaration
void print(Format text)
```

Writes to the output of the program without starting a new line after it.

### printErrorLine

```tempra declaration
void printErrorLine(Format text)
```

Writes a line where programs report problems.

### printError

```tempra declaration
void printError(Format text)
```

The same without starting a new line after it.

## Input

### readLine

```tempra declaration
?string readLine()
```

Reads the next line of the input, without its end. Null if there is no more. Only one
thread may do this at a time.
