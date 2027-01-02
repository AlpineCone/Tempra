# 8. Make a library

[The expenses](03-expenses.md), [the spreadsheet](06-spreadsheet.md) and nearly every other tool for the terminal print a table, and each time somebody counts spaces until the columns are straight. In this tutorial you solve that once and for all, with a library that prints a list of *anything*:

```text
Name     People  Area
-------  ------  -----
Ulm      128928  118.7
Bremen   569396  325.6
```

**You learn:** generic code, code that runs while compiling and looks at your types, good errors for others, documentation, and packages.

**You need:** [the third tutorial](03-expenses.md). This one goes deeper into the language than those before it.

## Start a library

A library is a project without a `main`:

```console
$ tempra new --library tables
Made 'tables'. Go there and use 'tempra test'.
$ cd tables
$ tempra test
1 test, 0 failed
```

Since there is no program to run, the tests are the way to try it. We work with them from the start.

## One function for all types

What should the call look like? Always begin with that, because you will write the function once and call it a hundred times. Here, it could hardly be shorter:

```text
tables.write(cities, &var text);
```

It gets a list, and something that takes text. But a list of what? Of cities now, and of something else tomorrow. A function can leave a type open, and give it a name in `<` and `>`. Replace everything in `source/tables.tempra`:

<!-- file tables/source/tables.tempra -->
```tempra
/// Writes a table with a row for each item and a column for each field.
public void write<T>([]T items, *var TextWriter writer)
{
    for (item in items)
    {
        comptime for (field in typeInfo<T>().fields)
        {
            writer.write("{*field.of(&item)}  ");
        }
        writer.write("\n");
    }
}

struct City
{
    string name;
    int32 people;
    float64 area;
}

/// The table as a text, for tests.
string tableOf<T>([]T items)
{
    var text = string("");
    write(items, &var text);
    return text;
}

test "cities"
{
    val cities =
        [
            City { name = "Ulm", people = 128_928, area = 118.7 },
            City { name = "Bremen", people = 569_396, area = 325.6 },
        ];
    expect(tableOf(cities) == "Ulm  128928  118.7  \nBremen  569396  325.6  \n");
}
```
```console
$ tempra test
1 test, 0 failed
```

`write<T>` is a *generic* function. When you call it with a list of cities, the compiler sees that `T` is `City`, and makes a function just for that. If you also call it with expenses, it makes another one. Nothing has to be found out while the program runs, so this is as fast as if you had written each of them by hand.

The interesting line is this one:

```text
comptime for (field in typeInfo<T>().fields)
```

`typeInfo<T>()` describes a type: its name, its size, its fields. `comptime for` is a loop that runs *while the program is compiled*. For a `City`, the compiler repeats the body three times, once for each field, and what is left in the program is as if you had written this:

```text
writer.write("{item.name}  ");
writer.write("{item.people}  ");
writer.write("{item.area}  ");
```

`field.of(&item)` is a pointer to that field of the item. In each round it can have another type, and that is what an ordinary loop could not do. The JSON of the standard library is made in the same way.

## Straight columns

To know how wide a column is, we have to see all of its cells first. So we first write all cells into a list, one row after the other, and then print it. Numbers stand on the right in a table, and texts on the left. The type of a field tells which it is, and it is known while compiling, too:

<!-- replace tables/source/tables.tempra: public void write<T> -->
```tempra
/// How one column looks.
struct Column
{
    string title;
    bool isNumber;
    usize width;
}

/// Writes a table with a row for each item and a column for each field.
public void write<T>([]T items, *var TextWriter writer)
{
    var columns = columnsOf<T>();
    var cells = List<string>(); // Of all rows, one after the other.
    for (item in items)
    {
        comptime for (field in typeInfo<T>().fields)
        {
            cells.add("{*field.of(&item)}");
        }
    }
    for (i, cell in cells)
    {
        val column = &var columns[i % columns.length];
        column.width = max(column.width, widthOf(cell));
    }

    for (i, column in columns)
    {
        writeCell(column.title, column, i + 1 == columns.length, writer);
    }
    for (i, column in columns)
    {
        writeCell("-".repeat(column.width), column, i + 1 == columns.length, writer);
    }
    for (i, cell in cells)
    {
        val place = i % columns.length;
        writeCell(cell, columns[place], place + 1 == columns.length, writer);
    }
}

/// A column for each field of a type, as wide as its title.
List<Column> columnsOf<T>()
{
    var columns = List<Column>();
    comptime for (field in typeInfo<T>().fields)
    {
        val kind = typeInfo<field.Type>().kind;
        val title = titleOf(field.name);
        val width = widthOf(title);
        columns.add(Column { title = title, isNumber = kind == .Integer || kind == .Float, width = width });
    }
    return columns;
}

/// How many letters a text has. That is less than its `length` if there are letters such as "ü".
usize widthOf(str text)
{
    var usize width = 0;
    for (_ in text.characters())
    {
        width += 1;
    }
    return width;
}

void writeCell(str text, Column column, bool isLast, *var TextWriter writer)
{
    val space = " ".repeat(column.width - widthOf(text));
    if (column.isNumber)
    {
        writer.writeText(space);
    }
    writer.writeText(text);
    if (isLast)
    {
        writer.writeText("\n");
        return;
    }
    if (!column.isNumber)
    {
        writer.writeText(space);
    }
    writer.writeText("  ");
}

/// Makes a title from the name of a field: "firstName" becomes "First name".
string titleOf(str name)
{
    var title = string("");
    for (i, letter in name)
    {
        if (i == 0)
        {
            title.write("{letter.toUpper()}");
        }
        else if (letter.isUpper())
        {
            title.write(" {letter.toLower()}");
        }
        else
        {
            title.write("{letter}");
        }
    }
    return title;
}
```

Only `write` and `columnsOf` are generic. Everything else works with texts, and is there once, no matter how many types you print. That is a good habit: do in the generic part only what needs the type.

The expected text of the test is longer now, and has several lines. Such a text goes between three quotes, and the spaces in front of the last quotes are taken away from every line:

<!-- replace tables/source/tables.tempra: test "cities" -->
```tempra
test "cities"
{
    val cities =
        [
            City { name = "Ulm", people = 128_928, area = 118.7 },
            City { name = "München", people = 1_512_491, area = 310.7 },
        ];
    val wanted = """
        Name      People   Area
        -------  -------  -----
        Ulm       128928  118.7
        München  1512491  310.7

        """;
    expect(tableOf(cities) == wanted);
}

test "titles"
{
    expect(titleOf("name") == "Name");
    expect(titleOf("firstName") == "First name");
}
```
```console
$ tempra test
2 tests, 0 failed
```

`München` is in the test for a reason. Text is stored in UTF-8, where `ü` takes two bytes, and `length` counts bytes. `characters()` goes over whole letters. Without it, that line would be one space too short, and you would not have noticed before a customer from Munich did.

## Think of the others

You know how to use your library. Somebody else will try this:

<!-- once add tables/source/tables.tempra -->
```tempra
test "numbers"
{
    _ = tableOf([1, 2, 3][..]);
}
```
```console
$ tempra test numbers
1 test, 0 failed
```

It works, and that is the problem. A number has no fields, so the table has no columns and is empty. Whoever does that will search for a long time. A good library says what is wrong in the words of the user. Since the check happens while compiling, the message can be one of the compiler:

<!-- replace tables/source/tables.tempra: List<Column> columnsOf<T> -->
```tempra
/// A column for each field of a type, as wide as its title.
List<Column> columnsOf<T>()
{
    comptime if (typeInfo<T>().kind != .Struct)
    {
        compileError("A table needs a list of structs, because each field is a column.");
    }
    var columns = List<Column>();
    comptime for (field in typeInfo<T>().fields)
    {
        val kind = typeInfo<field.Type>().kind;
        val title = titleOf(field.name);
        val width = widthOf(title);
        columns.add(Column { title = title, isNumber = kind == .Integer || kind == .Float, width = width });
    }
    return columns;
}
```

<!-- once add tables/source/tables.tempra -->
```tempra
test "numbers"
{
    _ = tableOf([1, 2, 3][..]);
}
```
```console
$ tempra test numbers
/home/ada/tables/source/tables.tempra:47:9: error: A table needs a list of structs, because each field is a column.
   47 |         compileError("A table needs a list of structs, because each field is a column.");
      |         ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
  ...
  153 |     _ = tableOf([1, 2, 3][..]);
      |         ---------------------- These type arguments come from here.
      = note: This happens in 'columnsOf<int32>'.
1 error.
```

`comptime if` is an `if` that is decided while compiling. For a `City`, nothing of it is left.

## Tell them how it works

Whoever uses a library sees two things: the names that are `public`, and the comments in front of them. Everything else is yours, and you can change it at any time. So look at what is public, and ask whether each comment answers the questions that people have: What goes in? What comes out? What if there is nothing?

Comments at the start of the file are about the whole module. The best thing that can stand there is an example:

<!-- replace tables/source/tables.tempra: struct Column -->
```tempra
// Prints lists of structs as tables with straight columns.
//
//     struct City
//     {
//         public string name;
//         public int32 people;
//     }
//
//     var text = string("");
//     tables.write(cities, &var text);

/// How one column looks.
struct Column
{
    string title;
    bool isNumber;
    usize width;
}
```

<!-- replace tables/source/tables.tempra: public void write<T> -->
```tempra
/// Writes a table with a row for each item and a column for each field. The names of the fields
/// are the titles: `firstName` becomes "First name". Everything that can stand in the braces of
/// a text can be in a field. Without any items, there are only the titles.
public void write<T>([]T items, *var TextWriter writer)
{
    var columns = columnsOf<T>();
    var cells = List<string>(); // Of all rows, one after the other.
    for (item in items)
    {
        comptime for (field in typeInfo<T>().fields)
        {
            cells.add("{*field.of(&item)}");
        }
    }
    for (i, cell in cells)
    {
        val column = &var columns[i % columns.length];
        column.width = max(column.width, widthOf(cell));
    }

    for (i, column in columns)
    {
        writeCell(column.title, column, i + 1 == columns.length, writer);
    }
    for (i, column in columns)
    {
        writeCell("-".repeat(column.width), column, i + 1 == columns.length, writer);
    }
    for (i, cell in cells)
    {
        val place = i % columns.length;
        writeCell(cell, columns[place], place + 1 == columns.length, writer);
    }
}
```

"Without any items, there are only the titles." Is that true? Write it down as a test, and it stays true:

<!-- add tables/source/tables.tempra -->
```tempra
test "no items"
{
    val cities = List<City>();
    expect(tableOf(cities[..]) == "Name  People  Area\n----  ------  ----\n");
}
```
```console
$ tempra test
3 tests, 0 failed
$ tempra docs
```

`tempra docs` has made `docs/tables.md`, a page that you can put next to your code.

## Use it

Another project can use the library now. Go out of the folder, make one, and add the library to it:

```console
$ cd ..
$ tempra new towns
Made 'towns'. Go there and use 'tempra run'.
$ cd towns
$ tempra add ../tables
The project 'towns' uses 'tables' now.
```

<!-- file towns/source/main.tempra -->
```tempra
import std.console;
import tables;

enum Size
{
    Town,
    City,
}

struct Place
{
    string name;
    Size size;
    int32 peopleThere;
    ?int32 trams = null;
}

void main()
{
    val places =
        [
            Place { name = "Ulm", size = .City, peopleThere = 128_928, trams = 2 },
            Place { name = "Lauf", size = .Town, peopleThere = 26_515 },
        ];
    var text = string("");
    tables.write(places, &var text);
    console.print(text);
}
```
```console
$ tempra run
Name  Size  People there  Trams
----  ----  ------------  -----
Ulm   City        128928  2
Lauf  Town         26515  null
```

A type that the library has never seen, with an enum and an optional, and it just works. The optional number stands on the left, though. That is the first exercise.

`tempra add` with a folder uses the library where it is. If you change it, the next build of `towns` has the change. That is right while you work on both.

To give it to others, put the folder into a Git repository. Then everybody can write

```text
tempra add https://github.com/you/tables
```

This copies the library into the folder `libraries` of their project, and writes down exactly which version it was. When you publish a new one, nothing changes for them until they say `tempra update`. Give your versions tags such as `v1.0.0`. If you change something so that programs of others have to change as well, make it `v2.0.0`, because `tempra update` does not go there by itself.

## What you know now

- **`<T>`** leaves a type open, and the compiler makes a function for each type that is used.
- **`typeInfo` and `comptime for`** let code look at types. That is what you use where other languages have macros, reflection or code generators.
- **`compileError`** in a `comptime if` makes your library speak to its users.
- **Few public names, each with a comment.** Everything else stays free to change.
- **`tempra add`** takes a library from a folder or from Git.

Both projects are in [`finished/08-make-a-library`](finished/08-make-a-library).

## Go on by yourself

1. Put optional numbers on the right, and leave the cell empty for `null`. The kind of the type is `.Optional` there.
2. Add a second function `writeMarkdown`, which writes the table with `|` between the columns, for GitHub.
3. Let [the expenses](03-expenses.md) use your library for `list`. What has to change in `Expense` to get nice titles?
4. Fields that are not `public` are nobody's business. Leave them out with `field.isPublic`.

**Next:** [9. A preview in the browser](09-preview-in-the-browser.md), where your code leaves the terminal.
