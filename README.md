# Tempra

Tempra is a programming language with the look of C++ and C#, and the memory safety of Rust without lifetime names. Its compiler is one program that needs nothing else: it brings along LLVM, Clang for C and C++ code, and the linker.

> Tempra is at its beginning. The syntax of the whole language is designed and the parser reads it, but the compiler cannot build programs yet.

```tempra
public struct Inventory
{
    Map<string, int32> counts;

    public LoadError!this(str path)
    {
        val text = files.readText(path) catch (_) fail .NotFound;
        var counts = Map<string, int32>();
        for (i, line in text.lines())
        {
            val cut = line.find(':') ?? fail .BadLine(i);
            val amount = line[cut + 1..].parse<int32>() catch (_) fail .BadLine(i);
            counts.set(string(line[..cut]), amount);
        }
        this.counts = counts;
    }

    public ?int32 find(str name) { return counts.get(name); }
    public void add(own string name, int32 amount) var { *counts.getOrAdd(name, 0) += amount; }
}

!void main()
{
    var inventory = try Inventory("stock.txt");
    inventory.add("apples", 3);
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

## Building the compiler

It needs CMake 3.25 and a compiler for C++23.

```
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

[tests/grammar/tempra.lark](tests/grammar/tempra.lark) is the formal grammar. [tests/grammar/check.py](tests/grammar/check.py) shows that no sample and none of about 9,000 combinations of types and operators has two readings, and that the parser agrees with it on all of them.

## License

Apache License 2.0 with LLVM exceptions, see [LICENSE](LICENSE). Parts of the compiler come from Crucio by the same author.
