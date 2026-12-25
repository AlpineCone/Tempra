# The standard library

The library is a part of the compiler, so there is nothing to install. The [guide](https://github.com/AlpineCone/Tempra/blob/main/docs/guide.md) shows how to use the most important parts of it, and the [reference](https://github.com/AlpineCone/Tempra/blob/main/docs/reference.md) explains the words in the declarations.

Names in the modules that begin with `core` are always there: text, lists, maps, sets, and functions for numbers and slices. The others need an import, and then stand behind the last part of its name:

```tempra
import std.console;
import std.files;

void main()
{
    val isThere = files.exists("notes.txt");
    console.printLine("{isThere}");
}
```
```text
false
```

In the lists of a type, `var` behind the parentheses means that a function changes the value, and `own` that it uses it up. A function whose first parameter has `this` in front is called on that value: `"a b".split(" ")`.

| Module | What it is for |
|---|---|
| [`core.basics`](core.basics.md) | Interfaces, comparisons, text, and what can be asked about types. |
| [`core.collections`](core.collections.md) | Lists, maps and sets. |
| [`core.numbers`](core.numbers.md) | Functions for numbers that need no import. |
| [`core.slices`](core.slices.md) | Functions for slices. |
| [`core.texts`](core.texts.md) | Functions for text. |
| [`std.atomics`](std.atomics.md) | Single values that several threads can use and change at the same time. |
| [`std.checksums`](std.checksums.md) | Short numbers that tell whether data is still the same. |
| [`std.console`](std.console.md) | Text for the user of the program, and from the user. |
| [`std.encoding`](std.encoding.md) | Bytes as text that survives everywhere, and back. |
| [`std.files`](std.files.md) | Files and folders. |
| [`std.json`](std.json.md) | Reads and writes JSON. |
| [`std.math`](std.math.md) | Calculations with numbers, beyond the operators. |
| [`std.paths`](std.paths.md) | Parts of paths. |
| [`std.processes`](std.processes.md) | This program, and others that it starts. |
| [`std.projects`](std.projects.md) | What can stand in `project.tempra`. |
| [`std.random`](std.random.md) | Numbers that nobody can guess easily. |
| [`std.system`](std.system.md) | What the systems do in different ways. |
| [`std.testing`](std.testing.md) | What `tempra test` and `expect` use. |
| [`std.threads`](std.threads.md) | Doing several things at the same time. |
| [`std.time`](std.time.md) | The clock, waiting, and dates. |
