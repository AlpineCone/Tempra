# std.paths

Parts of paths.

```tempra
import std.console;
import std.paths;

void main()
{
    val path = paths.join("photos/2026", "sea.jpg");
    console.printLine("{path}: {paths.fileName(path)} in {paths.folder(path)}, a {paths.extension(path)}");
}
```
```text
photos/2026/sea.jpg: sea.jpg in photos/2026, a jpg
```

Paths are UTF-8, and `/` separates their parts on every system. Windows takes `\` as well.
Nothing here asks the system whether a path exists. [`std.files`](std.files.md) does.

| Name | What it is |
|---|---|
| [`isSeparator`](#isseparator) | Whether this separates two parts of a path. |
| [`join`](#join) | Puts two paths together, with a separator between them if one is missing. |
| [`fileName`](#filename) | The last part of a path, such as "c.txt" of "a/b/c.txt". |
| [`folder`](#folder) | Everything in front of the last part, such as "a/b" of "a/b/c.txt". |
| [`extension`](#extension) | What follows the last point in the name, such as "txt". |
| [`withoutExtension`](#withoutextension) | The path without the last point in the name and what follows it. |
| [`simplify`](#simplify) | The path without `.` and `..`, as far as it can go without them. |
| [`isAbsolute`](#isabsolute) | Whether the path does not depend on the current folder. |

### isSeparator

```tempra declaration
bool isSeparator(char8 letter)
```

Whether this separates two parts of a path.

### join

```tempra declaration
string join(str folder, str path)
```

Puts two paths together, with a separator between them if one is missing. A second path
that is absolute stands alone.

    paths.join("photos", "sea.jpg") == "photos/sea.jpg"

### fileName

```tempra declaration
str fileName(str path)
```

The last part of a path, such as "c.txt" of "a/b/c.txt".

### folder

```tempra declaration
str folder(str path)
```

Everything in front of the last part, such as "a/b" of "a/b/c.txt". It is empty if there
is only one part, and "/" for a path right below that.

### extension

```tempra declaration
str extension(str path)
```

What follows the last point in the name, such as "txt". It is empty if there is none, and
for names such as ".settings".

### withoutExtension

```tempra declaration
str withoutExtension(str path)
```

The path without the last point in the name and what follows it.

### simplify

```tempra declaration
string simplify(str path)
```

The path without `.` and `..`, as far as it can go without them.

    paths.simplify("photos/../texts/./a.txt") == "texts/a.txt"

### isAbsolute

```tempra declaration
bool isAbsolute(str path)
```

Whether the path does not depend on the current folder.
