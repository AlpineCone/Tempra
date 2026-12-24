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
