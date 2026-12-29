<h1><picture><source media="(prefers-color-scheme: dark)" srcset="docs/logo/logo-dark.svg"><img src="docs/logo/logo.svg" alt="Tempra" height="80"></picture></h1>

Tempra is a programming language with the look of C++ and C#, and the memory safety of Rust without lifetime names. Its compiler is one program that needs nothing else: it brings along LLVM, Clang for C and C++ code, and the linker.

Claude did a majority of the work on this while I fixed many bugs, and did some internal modifications.

> Tempra is still in the beginning stages, so expect things to change and to find bugs. If you happen upon a bug or a problem of some kind please do report it so that it can be fixed. The compiler builds programs for Linux, Windows, macOS and Android on x64 and ARM64, and for the web. Headers of C and C++ can be imported directly, and a language server is built in. An editor written in Tempra is in [ide](ide), and an extension for Visual Studio Code in [extensions/vscode](extensions/vscode).

```tempra
import std.console;
import std.files;

public enum LoadError
{
    NotFound,
    BadLine(usize index),
}

public struct Inventory
{
    Map<string, int32> counts;

    public LoadError!this(str path)
    {
        val text = files.readText(path) catch (_) fail .NotFound;
        counts = Map<string, int32>();
        for (i, line in text.lines())
        {
            val cut = line.find(':') ?? fail .BadLine(i);
            val amount = line[cut + 1..].trim().parse<int32>() catch (_) fail .BadLine(i);
            counts.set(string(line[..cut]), amount);
        }
    }

    public int32 countOf(str name)
    {
        return *(counts.get(name) ?? return 0);
    }

    public void add(own string name, int32 amount) var
    {
        *counts.getOrAdd(name, 0) += amount;
    }
}

!void main()
{
    var inventory = try Inventory("stock.txt");
    inventory.add("apples", 3);
    console.printLine("There are {inventory.countOf("apples")} apples.");
}
```

## Documentation

- The [tutorials](docs/tutorials/README.md) take beginners from the first program to a game, by building ten real ones.
- [Learn Tempra](docs/guide.md) teaches the language from the start, and shows what is different from C++.
- The [reference](docs/reference.md) has every rule of the language, with examples and what the messages of the compiler mean.
- [Errors explained](docs/errors.md) has each kind of error with an example and how to do it right, as `tempra explain` shows it too.
- [What is new](docs/changes.md) lists the changes of each version.
- The [standard library](docs/library/README.md) lists every type and function.

All examples in there are compiled and run with each change.

## A few more examples

Loops go over lists, ranges and maps, and a `switch` knows every case of an enum:

<!-- with
struct Point
{
    int32 x;
    int32 y;
}
enum Event
{
    Typed(string letters),
    Moved(int32 x, int32 y),
    Closed,
}
void handle(Event event, var Map<string, int32> counts, var string text, var Point place)
{
-->
```tempra
for (name, var count in counts)
{
    count += 1;
}
switch (event)
{
    .Typed(letters) => text.append(letters),
    .Moved(x, y) => place = Point { x = x, y = y },
    .Closed => return,
}
```

Three words carry most of the language, and mean the same on variables, parameters, pointers and methods. Nothing means read, `var` means change, and `own` means take over.

| Written | Meaning |
|---|---|
| `int32 count = 5;` | A variable that cannot change |
| `var int32 total = 0;` | A variable that can change |
| `void draw(Mesh mesh)` | The function reads `mesh`. Nothing is copied |
| `void rename(var Person person)` | The function may change it, and the call shows that: `rename(var ada)` |
| `void add(own Mesh mesh)` | The function takes it over, so using it after the call is an error |
| `*T`, `*var T`, `own *T` | A borrowed pointer to read, a borrowed pointer to write, and one that owns a value on the heap |
| `E!T` | A value or an error. There are no exceptions |

Programs run about as fast as those in C and C++, and often faster where they use memory, maps, texts or sorting. [`benchmarks`](benchmarks) has the programs and the numbers.

The standard library has files, processes, threads, time, math, random numbers and JSON. Structs need nothing extra for that, because code can look at the fields of a type while compiling:

```tempra
import std.console;
import std.json;

struct Settings
{
    public string title;
    public int32 width = 800;
    public List<string> recentFiles = [];
}

!void main()
{
    val settings = try json.read<Settings>("{{\"title\": \"Stock\", \"recentFiles\": [\"a.txt\"]}}");
    console.printLine(json.write(settings));
}
```

## Using it

```
tempra run stock.tempra                             Build and run
tempra test stock.tempra                            Run its `test "..." { }` blocks
tempra build -O2 stock.tempra -o stock              Build an executable
tempra build -O2 --target arm64-windows stock.tempra    The same for another system
tempra build main.tempra shapes.c -lm               Together with C and C++ files
tempra build -O2 main.c shapes.cpp -o shapes        Only C and C++, without any Tempra
```

Larger programs have a project file. `tempra new stock` makes a folder with one, and then `tempra build`, `tempra run` and `tempra test` need no file. The project file is Tempra as well, and runs while compiling:

<!-- not checked -->
```tempra
Project project = Project
{
    name = "stock",
    outputs = [Output { name = "stock" }, Output { name = "stockTool", source = "source/tool.tempra", files = ["c/*.c"] }],
    packages = [Package { name = "json", path = "libraries/json" }],
};
```

[TempraPackages](https://github.com/AlpineCone/TempraPackages) has libraries by others that are ready to use. SDL is there, for windows, input and drawing:

```
tempra add sdl                                      Copy it into the project and list it
tempra add https://github.com/somebody/lines        The same from any Git repository
tempra add sdl --sources                            Compile it with the program
tempra update                                       Fetch newer versions
```

These libraries are compiled already, for every system. A package brings along the packages that it needs, and a static library contains them. Nothing is ever downloaded during a build.

`tempra debug` builds a program and runs it in GDB or LLDB, whichever the system has, and shows them how to print lists, maps, texts and enums. `tempra debug-adapter` does the same for editors that know the Debug Adapter Protocol.

`tempra explain moved-value` explains an error, with an example and how to do it right. `tempra help` lists the rest. `tempra docs` makes pages like those about the [standard library](docs/library/README.md) from the comments in your own code.

A header of C needs no bindings:

<!-- not checked -->
```tempra
import c "sqlite3.h" as sqlite;
import std.console;

void main()
{
    val version = unsafe sqlite.sqlite3_libversion_number();
    console.printLine("SQLite {version}");
}
```

Neither does one of C++, with its classes, overloads, operators, namespaces and templates:

```tempra
import cpp "map" as maps;
import cpp "string" as strings;
import std.console;

void main()
{
    var ages = new maps.std.map<strings.std.string, int32>();
    unsafe { ages["Ada"] = 36; }
    for (entry in ages)
    {
        console.printLine("{entry.first} is {entry.second}");
    }
}
```

Objects of C++ are owned, borrowed and destroyed like all others, so a pointer into a `std::vector` that grows is an error here. Only calls where C++ could keep or give an address that nobody can check need `unsafe`, once at the call or once at the import. An exception ends the program, or becomes an error after `throws` at the end of the import. Not there yet are classes that derive from one of C++, and templates of functions without their arguments. The library of C++ comes along with the compiler.

## Editors

[ide](ide) is an editor for Tempra that is written in Tempra, with SDL as its only library.

`tempra language-server` speaks the Language Server Protocol, so every editor that knows it can complete code, explain names and keywords, find and rename everything in all files of a project, fix common mistakes, and show errors while you write. Names from C and C++ headers work like all others, with the comments of the header. What the compiler learned about C++ headers is kept for the next time, so they cost time only once, or again after they change.

`tempra clangd` does the same for C and C++. It is clangd, linked into the compiler, so an editor needs nothing else for them. `tempra compile-commands` tells it, and every other tool that reads `compile_commands.json`, how the files of a project are compiled.

## Getting it

The [newest release](https://github.com/AlpineCone/Tempra/releases/latest) has the compiler and the editor for Linux, Windows and macOS, on x64 and ARM64. Unpack the file for your system, and put its folder into `PATH`. Nothing else has to be installed. `tempra upgrade` gets later versions.

The programs are not signed. On macOS, `xattr -dr com.apple.quarantine <folder>` allows them to run, and on Windows, choose *More info* and *Run anyway*.

## Building the compiler

It needs CMake 3.25, a compiler for C++23, and LLVM with Clang and LLD as static libraries from [LlvmClangLldPackage](https://github.com/AlpineCone/LlvmClangLldPackage/releases). Unpack one of those and name its folder in `CMAKE_PREFIX_PATH`. On Windows with ARM64, use clang-cl.

```
cmake -S . -B build -DCMAKE_PREFIX_PATH=<folder of the package>
cmake --build build
ctest --test-dir build
```

[tests/grammar/tempra.lark](tests/grammar/tempra.lark) is the formal grammar. [tests/grammar/check.py](tests/grammar/check.py) shows that no sample and none of about 9,000 combinations of types and operators has two readings, and that the parser agrees with it on all of them.

## License

Apache License 2.0 with LLVM exceptions, see [LICENSE](LICENSE). Parts of the compiler come from Crucio by the same author.
