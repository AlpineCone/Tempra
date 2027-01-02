# 6. Calculate a spreadsheet

A spreadsheet is a table where a cell can say `=B2*C2`, and then shows the result. Under the surface it is a small programming language: it reads a formula, understands its structure, and calculates. In this tutorial you build one that reads a file like this:

```text
Item, Price, Count, Total
Apples, 0.40, 6, =B2*C2
Bread, 3.20, 1, =B3*C3
Total, , , =SUM(D2:D3)
```

What you learn here is behind every calculator, search filter, template and programming language. The compiler of Tempra works in the same way, only with more kinds of nodes.

**You learn:** trees, `own` pointers and `new`, parsers, methods that share a state, remembering results, and finding circles.

**You need:** [the fifth tutorial](05-make-a-website.md), or some practice with enums that carry data.

## A formula is a tree

What does `1 + B2 * 3` mean? First `B2` times 3, and then 1 more. So it is a sum. Its left side is 1, and its right side is a product, which has two sides itself:

```text
    +
   / \
  1   *
     / \
   B2   3
```

Such a thing is called a *tree*, although it grows downwards. Make the project, and write the tree as a type in `source/formulas.tempra`:

```console
$ tempra new sheet
Made 'sheet'. Go there and use 'tempra run'.
$ cd sheet
```

<!-- file sheet/source/formulas.tempra -->
```tempra
/// Where a cell is. The first one, A1, has the column 0 and the row 0.
public struct Place
{
    public usize column;
    public usize row;
}

public enum Operator
{
    Add,
    Subtract,
    Multiply,
    Divide,
}

/// A formula, taken apart.
public enum Expression
{
    Number(float64 value),
    Cell(Place place),
    Calculation(own *Calculation calculation),
    Call(string name, Place first, Place last), // Such as SUM(D2:D3).
}

/// Two parts, and what to do with them. Each part can be a calculation again.
public struct Calculation
{
    public Operator operation;
    public Expression left;
    public Expression right;
}
```

An `Expression` can have a `Calculation`, which has two expressions. If these were simply inside of each other, how large would an expression be? As large as a calculation, which is larger than two expressions, and so on without an end. So there is a pointer in between. A pointer has the same size, no matter what it leads to.

It is an `own *`: the expression owns the calculation that it leads to. When the formula ends, the whole tree ends with it, down to the last leaf. You have to do nothing for that.

## Look at a tree

Before you write the part that reads formulas, think about how you will see whether it works. A tree is hard to compare by hand. It is easier if it can be written as text with all parentheses, such as `(1 + (B2 * 3))`. Let `Expression` be `Formattable`:

<!-- replace sheet/source/formulas.tempra: public enum Expression -->
```tempra
/// A formula, taken apart. As a text, it has parentheses around each calculation.
public enum Expression : Formattable
{
    Number(float64 value),
    Cell(Place place),
    Calculation(own *Calculation calculation),
    Call(string name, Place first, Place last), // Such as SUM(D2:D3).

    public void format(*var TextWriter writer, FormatOptions options)
    {
        switch (this)
        {
            .Number(value) => writer.write("{value}"),
            .Cell(place) => writer.write("{place}"),
            .Calculation(calculation) =>
            {
                val sign = switch (calculation.operation)
                {
                    .Add => "+",
                    .Subtract => "-",
                    .Multiply => "*",
                    .Divide => "/",
                };
                writer.write("({calculation.left} {sign} {calculation.right})");
            }
            .Call(name, first, last) => writer.write("{name}({first}:{last})"),
        }
    }
}
```

<!-- replace sheet/source/formulas.tempra: public struct Place -->
```tempra
/// Where a cell is. The first one, A1, has the column 0 and the row 0.
public struct Place : Formattable
{
    public usize column;
    public usize row;

    public void format(*var TextWriter writer, FormatOptions options)
    {
        writer.write("{cast<char8>(cast<usize>('A') + column)}{row + 1}");
    }
}
```

`{calculation.left}` writes an expression, so `format` calls itself there. That is recursion again: the function has the same shape as the data.

People count rows from 1, and programs from 0. It is best to have only one place where the two meet, and that is here and, in the other direction, where we read a place.

## Read a formula

How do you find out that `*` comes before `+`? There is a beautiful trick. Look at a formula in three levels:

- A **sum** is a row of products with `+` and `-` between them.
- A **product** is a row of values with `*` and `/` between them.
- A **value** is a number, a cell, a function, or a whole sum in parentheses.

Each level becomes a method, and calls the next one. While `sum` reads `1 + B2 * 3`, it asks `product` for its parts. The first one is `1`. The second one takes all of `B2 * 3`, because the `*` belongs to its level. So the multiplication is done first, without a rule that says so.

First, some small helpers. They all work on the same text and the same position, so they are methods of one struct:

<!-- add sheet/source/formulas.tempra -->
```tempra
public enum FormulaError
{
    Unexpected(usize position),
}

/// Reads a formula such as "B2 * (1 + 0.19)".
public FormulaError!Expression parse(str text)
{
    var reader = Reader { text = text };
    val result = try reader.sum();
    if (reader.next() != null)
    {
        fail .Unexpected(reader.position);
    }
    return result;
}

ref struct Reader
{
    str text;
    usize position = 0;

    /// The next letter that is no space, or null at the end. It is not taken.
    ?char8 next() var
    {
        while (position < text.length && text[position].isSpace())
        {
            position += 1;
        }
        return if (position < text.length) text[position] else null;
    }

    /// Takes the next letter, if it is this one.
    bool take(char8 letter) var
    {
        if (next() != letter)
        {
            return false;
        }
        position += 1;
        return true;
    }

    /// Takes this letter, or fails.
    FormulaError!void need(char8 letter) var
    {
        if (!take(letter))
        {
            fail .Unexpected(position);
        }
    }

    /// Takes all letters for which the function gives true.
    str takeWhile(bool(char8) test) var
    {
        val start = position;
        while (position < text.length && test(text[position]))
        {
            position += 1;
        }
        return text[start..position];
    }
}
```

`takeWhile` takes a *function* as its parameter. `bool(char8)` is the type of functions that get a letter and answer yes or no. The caller says which letters it wants, with a short function such as `(letter) => letter.isDigit()`.

With these, the three levels read almost like the list above. Put them into `Reader`, behind `takeWhile`:

<!-- add sheet/source/formulas.tempra after: str takeWhile( -->
```tempra
    /// Products with + and - between them.
    FormulaError!Expression sum() var
    {
        var left = try product();
        while (true)
        {
            val operation = if (take('+')) Operator.Add else if (take('-')) Operator.Subtract else return left;
            left = .Calculation(new Calculation { operation = operation, left = left, right = try product() });
        }
    }

    /// Values with * and / between them.
    FormulaError!Expression product() var
    {
        var left = try value();
        while (true)
        {
            val operation = if (take('*')) Operator.Multiply else if (take('/')) Operator.Divide else return left;
            left = .Calculation(new Calculation { operation = operation, left = left, right = try value() });
        }
    }

    /// A number, a cell, a function, or anything in parentheses.
    FormulaError!Expression value() var
    {
        val first = next() ?? fail .Unexpected(position);
        val start = position;
        if (take('('))
        {
            val inside = try sum();
            try need(')');
            return inside;
        }
        if (take('-'))
        {
            return .Calculation(new Calculation { operation = .Subtract, left = .Number(0), right = try value() });
        }
        if (first.isDigit())
        {
            val digits = takeWhile((letter) => letter.isDigit() || letter == '.');
            return .Number(digits.parse<float64>() catch (_) fail .Unexpected(start));
        }
        val name = takeWhile((letter) => letter.isLetter());
        if (!take('('))
        {
            position = start; // It is no function, so read it again as a cell.
            return .Cell(try place());
        }
        val from = try place();
        try need(':');
        val to = try place();
        try need(')');
        return .Call(name.toUpper(), from, to);
    }

    /// A place such as "B2".
    FormulaError!Place place() var
    {
        val letter = (next() ?? fail .Unexpected(position)).toUpper();
        if (!letter.isUpper())
        {
            fail .Unexpected(position);
        }
        position += 1;
        val start = position;
        val row = takeWhile((digit) => digit.isDigit()).parse<usize>() catch (_) fail .Unexpected(start);
        if (row == 0)
        {
            fail .Unexpected(start);
        }
        return Place { column = cast<usize>(letter) - cast<usize>('A'), row = row - 1 };
    }
```

Look at the loop in `sum`. `left` starts as the first product. When a `+` follows, it moves into a new calculation, as its left side, and that calculation becomes the new `left`. So the tree grows from below, and `10 - 3 - 2` becomes `((10 - 3) - 2)`, as it should.

`else return left` stands in the middle of a line that gives `operation` its value. If there is neither `+` nor `-`, there is no value, and the function is done.

Now the text form pays off, because the tests say exactly what we mean:

<!-- add sheet/source/formulas.tempra -->
```tempra
/// The formula with all parentheses, for tests.
string shown(str text)
{
    val expression = parse(text) catch (error)
    {
        switch (error)
        {
            .Unexpected(position) => return "wrong at {position}",
        }
    };
    return "{expression}";
}

test "formulas"
{
    expect(shown("1 + B2 * 3") == "(1.0 + (B2 * 3.0))");
    expect(shown("(1 + b2) * 3") == "((1.0 + B2) * 3.0)");
    expect(shown("10 - 3 - 2") == "((10.0 - 3.0) - 2.0)");
    expect(shown("sum(D2:D13)/2") == "(SUM(D2:D13) / 2.0)");
}

test "wrong formulas"
{
    expect(shown("") == "wrong at 0");
    expect(shown("1 +") == "wrong at 3");
    expect(shown("(1 + 2") == "wrong at 6");
    expect(shown("1 2") == "wrong at 2");
    expect(shown("B") == "wrong at 1");
}
```

<!-- file sheet/source/main.tempra -->
```tempra
import formulas;
import std.console;

void main()
{
    val expression = formulas.parse("1 + B2 * 3") catch (_) return;
    console.printLine("{expression}");
}
```
```console
$ tempra run
(1.0 + (B2 * 3.0))
$ tempra test
2 tests, 0 failed
```

You have written a parser. The parsers of real languages have more levels, and are made in the same way.

## The sheet

The second module, `source/sheets.tempra`, knows about cells:

<!-- file sheet/source/sheets.tempra -->
```tempra
import formulas;

public enum Cell
{
    Empty,
    Text(string text),
    Number(float64 value),
    Formula(formulas.Expression expression),
    Wrong, // A formula that nobody can read.
}

public struct Sheet
{
    public List<List<Cell>> rows = [];

    /// Reads a sheet with a line for each row, and commas between the cells.
    public static Sheet parse(str text)
    {
        var sheet = Sheet {};
        for (line in text.lines())
        {
            var row = List<Cell>();
            for (part in line.split(","))
            {
                row.add(parseCell(part.trim()));
            }
            sheet.rows.add(row);
        }
        return sheet;
    }

    /// The cell at a place, or null if the sheet is not that large.
    public ?*Cell at(formulas.Place place)
    {
        val row = rows.at(place.row) ?? return null;
        return row.at(place.column);
    }
}

Cell parseCell(str text)
{
    if (text.length == 0)
    {
        return .Empty;
    }
    if (text[0] == '=')
    {
        return .Formula(formulas.parse(text[1..]) catch (_) return .Wrong);
    }
    return .Number(text.parse<float64>() catch (_) return .Text(string(text)));
}
```

`parseCell` tries one thing after the other. The last line says: it is a number, and if it cannot be read as one, it is a text.

## Calculate

To know `D4`, which is `=SUM(D2:D3)`, we need `D2` and `D3` first, and these need others. We could sort all cells by who needs whom. But it is easier to begin where we want to end: ask for `D4`, and let it ask for what it needs.

Two things can go wrong with that. If ten cells need `D4`, it would be worked out ten times, and what it needs a hundred times. So we remember each result. And if `A1` is `=B1` and `B1` is `=A1`, they would ask each other forever. So we also remember which cells we are working on. If we are asked for one of those, we have found a circle.

<!-- add sheet/source/sheets.tempra -->
```tempra
/// Why a cell has no value.
public enum Problem
{
    WrongFormula,
    NoNumber,
    NoSuchFunction,
    DivisionByZero,
    Circle,
}

enum State
{
    Working,
    Done(float64 value),
    Failed(Problem problem),
}

/// Works out the values of a sheet, each one only once.
public ref struct Calculator
{
    *Sheet sheet;
    Map<formulas.Place, State> states = Map<formulas.Place, State>();

    public this(*Sheet sheet)
    {
        this.sheet = sheet;
    }

    public Problem!float64 valueAt(formulas.Place place) var
    {
        val state = states.get(place);
        if (state != null)
        {
            switch (*state)
            {
                .Working => fail .Circle,
                .Done(value) => return value,
                .Failed(problem) => fail problem,
            }
        }
        states.set(place, .Working);
        val value = calculate(place) catch (problem)
        {
            states.set(place, .Failed(problem));
            fail problem;
        };
        states.set(place, .Done(value));
        return value;
    }

    Problem!float64 calculate(formulas.Place place) var
    {
        val cell = sheet.at(place) ?? return 0;
        switch (*cell)
        {
            .Empty => return 0,
            .Number(value) => return value,
            .Text(_) => fail .NoNumber,
            .Formula(expression) => return try resultOf(expression),
            .Wrong => fail .WrongFormula,
        }
    }

    Problem!float64 resultOf(formulas.Expression expression) var
    {
        switch (expression)
        {
            .Number(value) => return value,
            .Cell(place) => return try valueAt(place),
            .Calculation(calculation) =>
            {
                val left = try resultOf(calculation.left);
                val right = try resultOf(calculation.right);
                return switch (calculation.operation)
                {
                    .Add => left + right,
                    .Subtract => left - right,
                    .Multiply => left * right,
                    .Divide => if (right == 0) fail .DivisionByZero else left / right,
                };
            }
            .Call(name, first, last) =>
            {
                var numbers = List<float64>();
                for (row in first.row..=last.row)
                {
                    for (column in first.column..=last.column)
                    {
                        numbers.add(try valueAt(formulas.Place { column = column, row = row }));
                    }
                }
                return switch (name)
                {
                    "SUM" => numbers.sum(),
                    "MIN" => numbers.smallest() ?? 0,
                    "MAX" => numbers.largest() ?? 0,
                    else => fail .NoSuchFunction,
                };
            }
        }
    }
}
```

Three methods call each other: `valueAt` asks `calculate`, that asks `resultOf`, and that asks `valueAt` for other cells.

Why is the `Calculator` a type of its own, and not a part of `Sheet`? While we work out a formula, we look at it, deep in its tree. At the same time, we change what we remember. If both were in the same struct, we would change something that we look at, and the compiler would refuse it. [You know why](04-read-a-server-log.md#count-the-pages). So we separate what is only read, the sheet, from what changes, the states. The calculator borrows the sheet with a `*Sheet`, and owns the states.

You will meet this often: if the compiler refuses to let you change something, ask whether two different things live in one struct. The program is usually better with two.

`Place` is the key of a map here. Structs of numbers can be that without further ado.

<!-- add sheet/source/sheets.tempra -->
```tempra
/// Works out A1 of a sheet, for tests.
Problem!float64 firstOf(str text)
{
    val sheet = Sheet.parse(text);
    var calculator = Calculator(&sheet);
    return try calculator.valueAt(formulas.Place { column = 0, row = 0 });
}

test "values"
{
    expect(try firstOf("=B1*(C1+1), 2, 3") == 8.0);
    expect(try firstOf("=max(B1:C2)-A2, 2, 30\n5, 4, -1") == 25.0);
    expect(try firstOf("=B1, =C1, =D1+D1, 21") == 42.0);
}

test "problems"
{
    expect((firstOf("=A1") catch (problem) return expect(problem == .Circle)) == 0);
}
```

In a test, `try` makes the test fail if the call does. For the problems, we want the opposite, and the line above is hard to read. A small function helps, and then we can check all of them:

<!-- replace sheet/source/sheets.tempra: test "problems" -->
```tempra
/// The problem with A1, or null if there is none.
?Problem problemOf(str text)
{
    _ = firstOf(text) catch (problem) return problem;
    return null;
}

test "problems"
{
    expect(problemOf("=A1") == .Circle);
    expect(problemOf("=B1, =C1, =A1") == .Circle);
    expect(problemOf("=1/B1") == .DivisionByZero);
    expect(problemOf("=B1, tea") == .NoNumber);
    expect(problemOf("=MEDIAN(B1:B2)") == .NoSuchFunction);
    expect(problemOf("=1+") == .WrongFormula);
    expect(problemOf("=1+1") == null);
}
```

## Show it

What is left is a table with straight columns. We first turn each cell into a text, then look for the longest one in each column, and then print:

<!-- file sheet/source/main.tempra -->
```tempra
import formulas;
import sheets;
import std.console;
import std.files;

/// What a cell shows.
string textOf(sheets.Cell cell, formulas.Place place, var sheets.Calculator calculator)
{
    switch (cell)
    {
        .Empty => return "",
        .Text(text) => return text.clone(),
        else =>
        {
            val value = calculator.valueAt(place) catch (problem) return "#{problem}";
            return "{value:.2}";
        }
    }
}

!void main([]string arguments)
{
    if (arguments.length != 1)
    {
        console.printErrorLine("Say which sheet to show, such as: sheet shopping.csv");
        return;
    }
    val sheet = sheets.Sheet.parse(try files.readText(arguments[0]));
    var calculator = sheets.Calculator(&sheet);

    var table = List<List<string>>();
    var widths = List<usize>();
    for (rowIndex, row in sheet.rows)
    {
        var texts = List<string>();
        for (columnIndex, cell in row)
        {
            val text = textOf(cell, formulas.Place { column = columnIndex, row = rowIndex }, var calculator);
            if (columnIndex == widths.length)
            {
                widths.add(0);
            }
            widths[columnIndex] = max(widths[columnIndex], text.length);
            texts.add(text);
        }
        table.add(texts);
    }

    for (texts in table)
    {
        for (i, text in texts)
        {
            val space = " ".repeat(widths[i] - text.length);
            if (i == 0)
            {
                console.print("{text}{space}");
            }
            else
            {
                console.print("  {space}{text}");
            }
        }
        console.printLine("");
    }
}
```

<!-- file sheet/shopping.csv -->
```text
Item, Price, Count, Total
Apples, 0.40, 6, =B2*C2
Bread, 3.20, 1, =B3*C3
Cheese, 7.90, 2, =B4*C4
Total, , =SUM(C2:C4), =SUM(D2:D4)
With tax, , , =D5*(1+7/100)
Each, , , =D5/F1/0
Oops, , , =D8
```

```console
$ tempra test
4 tests, 0 failed
$ tempra run shopping.csv
Item      Price  Count            Total
Apples     0.40   6.00             2.40
Bread      3.20   1.00             3.20
Cheese     7.90   2.00            15.80
Total             9.00            21.40
With tax                          22.90
Each                    #DivisionByZero
Oops                            #Circle
```

Even the mistakes are shown in the right place, and no sheet can crash the program or make it hang.

## What you know now

- **A tree** is an enum whose values lead to others of the same kind through `own` pointers. `new` makes a value that a pointer can own, and nobody has to free it.
- **A parser** has a method for each level, and the tree comes out by itself.
- **Remembering** results makes a program fast, and remembering what is in progress finds circles.
- **Separate what is read from what changes.** The compiler asks you to, and the program gets better.

The whole project is in [`finished/06-spreadsheet`](finished/06-spreadsheet/sheet).

## Go on by yourself

1. Add `AVERAGE` and `COUNT`. What is the average of no numbers? Make sure that somebody finds out.
2. Add a level for powers, so that `2^3^2` works. It binds more than `*`, and is read from the right: `2^(3^2)`. How does its method differ from `product`?
3. Show whole numbers without `.00`, but only if the whole column has none with a fraction.
4. Columns end at `Z` now. Let `AA1` follow after `Z1`.

**Next:** [7. Find files that are there twice](07-find-duplicates.md), which uses all processors at once.
