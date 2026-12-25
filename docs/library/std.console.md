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
| [`Color`](#color) | The colors that every console has. |
| [`ColoredText`](#coloredtext) | A text with a color, for `print` and `printLine`. |
| [`colored`](#colored) | Gives a text a color. |
| [`isShown`](#isshown) | Whether a person sees the output, and not a file or another program. |
| [`hasColors`](#hascolors) | Whether the output shows colors. |
| [`setColor`](#setcolor) | Everything that follows gets this color, until `resetColors`. |
| [`setBackground`](#setbackground) | Everything that follows gets this color behind it, until `resetColors`. |
| [`resetColors`](#resetcolors) | Goes back to the usual colors. |
| [`moveCursor`](#movecursor) | Moves the cursor, where the next text goes. |
| [`moveCursorUp`](#movecursorup) | Moves the cursor to the start of a line that is so many lines above. |
| [`showCursor`](#showcursor) | Hides the cursor or shows it again. |
| [`clear`](#clear) | Removes everything, and moves the cursor to the top left. |
| [`clearLine`](#clearline) | Empties the line with the cursor and moves the cursor to its start, so that the next text replaces it. |
| [`ConsoleSize`](#consolesize) | How many letters have place in the console. |
| [`size`](#size) | The size of the console now, or null if nobody sees the output. |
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

## Colors and the cursor

### Color

```tempra declaration
enum Color
{
    Black,
    Red,
    Green,
    Yellow,
    Blue,
    Magenta,
    Cyan,
    White,
    Gray,
    BrightRed,
    BrightGreen,
    BrightYellow,
    BrightBlue,
    BrightMagenta,
    BrightCyan,
    BrightWhite,
}
```

The colors that every console has. What they look like is up to the settings of the user.

### ColoredText

```tempra declaration
ref struct ColoredText : Formattable
```

A text with a color, for [`print`](#print) and [`printLine`](#printline). [`colored`](#colored) makes it.

- `void format(*var TextWriter writer, FormatOptions options)`

  Writes the text, and the color only if the console shows colors.

### colored

```tempra declaration
ColoredText colored(str text, Color color) from text
```

Gives a text a color. If the output goes into a file or another program, it stays without.

    console.printLine("{console.colored("Error:", .Red)} there is no such file");

### isShown

```tempra declaration
bool isShown()
```

Whether a person sees the output, and not a file or another program.

### hasColors

```tempra declaration
bool hasColors()
```

Whether the output shows colors. People turn them off with the variable `NO_COLOR` of the
environment.

### setColor

```tempra declaration
void setColor(Color color)
```

Everything that follows gets this color, until [`resetColors`](#resetcolors).

### setBackground

```tempra declaration
void setBackground(Color color)
```

Everything that follows gets this color behind it, until [`resetColors`](#resetcolors).

### resetColors

```tempra declaration
void resetColors()
```

Goes back to the usual colors.

### moveCursor

```tempra declaration
void moveCursor(int32 column, int32 row)
```

Moves the cursor, where the next text goes. The place at the top left is 0 and 0. This and
the others here do nothing if nobody sees the output.

### moveCursorUp

```tempra declaration
void moveCursorUp(int32 lineCount)
```

Moves the cursor to the start of a line that is so many lines above.

### showCursor

```tempra declaration
void showCursor(bool isVisible)
```

Hides the cursor or shows it again. A program should show it before it ends.

### clear

```tempra declaration
void clear()
```

Removes everything, and moves the cursor to the top left.

### clearLine

```tempra declaration
void clearLine()
```

Empties the line with the cursor and moves the cursor to its start, so that the next text
replaces it.

    for (i in 0..=100)
    {
        console.clearLine();
        console.print("{i} %");
    }

### ConsoleSize

```tempra declaration
struct ConsoleSize
```

How many letters have place in the console.

- `int32 width`

  The letters next to each other.

- `int32 height`

  The lines.

### size

```tempra declaration
?ConsoleSize size()
```

The size of the console now, or null if nobody sees the output.

## Input

### readLine

```tempra declaration
?string readLine()
```

Reads the next line of the input, without its end. Null if there is no more. Only one
thread may do this at a time.
