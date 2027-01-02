# 3. Keep track of your money

Where does the money go every month? In this tutorial you build a tool for the terminal that answers this. You write down what you spend, and it shows a report:

```text
$ expenses add 12.50 food Lunch with Ada
$ expenses report
Home     650.00  ##############################
Food      79.30  ####
```

It is the first program here that is too large for a single file.

**You learn:** projects, modules, methods, operators for your own types, tests, enums, maps, sorting, and saving data as JSON.

**You need:** what [the first two tutorials](README.md) show: functions, lists, structs, `try` and `catch`.

## Make a project

A project is a folder with everything that belongs to a program. Tempra makes one for you:

```console
$ tempra new expenses
Made 'expenses'. Go there and use 'tempra run'.
$ cd expenses
$ tempra run
Hello, world
```

It has two files. `project.tempra` describes the project, and `source/main.tempra` is where the program starts. In this folder, `tempra run`, `tempra build` and `tempra test` need no file name.

## A type for money

In [the first tutorial](01-split-a-bill.md#count-the-cents), money was an `int64` that counted cents. That works as long as everybody remembers it. Sooner or later somebody adds euros to cents, or an amount to a year. A type of its own prevents that, and has a place for everything that one can do with money.

Each file is a *module*. Make `source/money.tempra`:

<!-- file expenses/source/money.tempra -->
```tempra
/// An amount of money.
public struct Money
{
    public int64 cents = 0;

    /// Reads an amount such as "12", "12.5" or "12.50". Null if the text is none.
    public static ?Money parse(str text)
    {
        val parts = text.cut(".") ?? return Money { cents = (parseDigits(text) ?? return null) * 100 };
        val whole = parseDigits(parts.before) ?? return null;
        val rest = parseDigits(parts.after) ?? return null;
        return switch (parts.after.length)
        {
            1 => Money { cents = whole * 100 + rest * 10 },
            2 => Money { cents = whole * 100 + rest },
            else => null,
        };
    }
}

/// Reads a number that has only digits, and no sign.
?int64 parseDigits(str text)
{
    if (!text.all((letter) => letter.isDigit()))
    {
        return null;
    }
    return text.parse<int64>() catch (_) null;
}
```

A function in a struct is a *method*. This one is `static`: it does not need a `Money`, because it makes one. You call it with the name of the type, `Money.parse("12.50")`.

The `?` in `?Money` means *a `Money`, or `null`*, and `null` is *nothing*. `??` deals with that, as you know from `readLine`.

`public` opens a name for other files. `parseDigits` has no `public`, so nobody outside of this file can use it, and you can change it at any time without breaking something elsewhere. `text.all(...)` asks a question about every letter. `(letter) => letter.isDigit()` is a tiny function without a name, written where it is needed.

Use it in `source/main.tempra`, to see that it works:

<!-- file expenses/source/main.tempra -->
```tempra
import money;
import std.console;

void main()
{
    val amount = money.Money.parse("12.5") ?? return;
    console.printLine("{amount.cents} cents");
}
```
```console
$ tempra run
1250 cents
```

`import money;` loads `money.tempra` from the same folder. Its public names stand behind `money.` from then on, so you always see where something comes from.

### Is it right?

This function has many cases: a point or none, one digit or two, letters, nothing at all. You could try them by hand each time you change something. Or you write them down once, right below the code:

<!-- add expenses/source/money.tempra -->
```tempra
test "reading amounts"
{
    expect(Money.parse("12") == Money { cents = 1200 });
    expect(Money.parse("12.5") == Money { cents = 1250 });
    expect(Money.parse("0.05") == Money { cents = 5 });
    expect(Money.parse("1.234") == null);
    expect(Money.parse("-3") == null);
    expect(Money.parse("") == null);
}
```
```console
$ tempra test
1 test, 0 failed
```

`expect` checks a condition. If one is wrong, `tempra test` shows the line and both sides of the comparison. Tests are not in the finished program, so have as many as you like. They run for `main.tempra` and all modules that it imports, directly or through others.

### Adding and writing

Amounts are added, compared and shown. A type can say what `+` means for it, what comes first, and how it looks in a text:

<!-- replace expenses/source/money.tempra: public struct Money -->
```tempra
/// An amount of money.
public struct Money : Ordered, Formattable
{
    public int64 cents = 0;

    /// Reads an amount such as "12", "12.5" or "12.50". Null if the text is none.
    public static ?Money parse(str text)
    {
        val parts = text.cut(".") ?? return Money { cents = (parseDigits(text) ?? return null) * 100 };
        val whole = parseDigits(parts.before) ?? return null;
        val rest = parseDigits(parts.after) ?? return null;
        return switch (parts.after.length)
        {
            1 => Money { cents = whole * 100 + rest * 10 },
            2 => Money { cents = whole * 100 + rest },
            else => null,
        };
    }

    public Money operator +(Money other)
    {
        return Money { cents = cents + other.cents };
    }

    public Order operator <=>(Money other)
    {
        return compare(cents, other.cents);
    }

    public void format(*var TextWriter writer, FormatOptions options)
    {
        writePadded(writer, "{cents / 100}.{cents % 100:02}", options, .Right);
    }
}
```

<!-- add expenses/source/money.tempra -->
```tempra
test "calculating and writing"
{
    val lunch = Money { cents = 1250 };
    val coffee = Money { cents = 280 };
    expect(lunch + coffee == Money { cents = 1530 });
    expect(coffee < lunch);
    expect("{coffee}" == "2.80");
    expect("[{coffee:8}]" == "[    2.80]");
}
```
```console
$ tempra test
2 tests, 0 failed
```

- `Ordered` and `Formattable` are *interfaces*: promises about what a type can do. `Ordered` promises the operator `<=>`, and then `<`, `>` and sorting work. `Formattable` promises `format`, and then the value can stand in the braces of a text.
- `==` works without writing anything, because `Money` has only fields that can be compared.
- `writePadded` takes care of the width in `{coffee:8}`.

## What an expense is

The second module knows about expenses. It is `source/expenses.tempra`:

<!-- file expenses/source/expenses.tempra -->
```tempra
import money;

public enum Category
{
    Food,
    Home,
    Travel,
    Fun,
    Other,
}

public [5]Category categories = [.Food, .Home, .Travel, .Fun, .Other];

/// The category with this name, in large or small letters. Null if there is none.
public ?Category categoryOf(str name)
{
    for (category in categories)
    {
        if ("{category}".equalsIgnoringCase(name))
        {
            return category;
        }
    }
    return null;
}

public struct Expense
{
    public string day; // Such as "2026-12-24".
    public Category category;
    public money.Money amount;
    public string note = "";
}

/// All expenses.
public struct Book
{
    public List<Expense> expenses = [];

    public void add(own Expense expense) var
    {
        expenses.add(expense);
    }
}

test "categories"
{
    expect(categoryOf("food") == .Food);
    expect(categoryOf("Shoes") == null);
}
```

`note` has a default, so an expense can do without one.

Look at the method `add`. It has two words that you should get used to, because they are everywhere in Tempra:

- `var` behind the parentheses says that this method changes the book. Methods without it can only read.
- `own` in front of the parameter says that the method takes the expense over, to keep it. After `book.add(lunch)`, the variable `lunch` is empty, and the expense is in the book.

## Save it

A program forgets everything when it ends, so the book has to go into a file. JSON is a format that many programs can read, and the library writes it for any struct with a single call. Put these two methods into `Book`, and the imports at the top:

<!-- add expenses/source/expenses.tempra after: public void add( -->
```tempra
import std.files;
import std.json;

    /// Reads the book in a file. It is empty if there is no file yet.
    public static !Book load(str path)
    {
        if (!files.exists(path))
        {
            return Book {};
        }
        val text = try files.readText(path);
        return try json.read<Book>(text);
    }

    public !void save(str path)
    {
        // The old file is only replaced when the new one is complete.
        val newPath = "{path}.new";
        try files.writeText(newPath, json.write(this, 2));
        try files.move(newPath, path);
    }
```

`json.write(this, 2)` turns the whole book into text, with 2 spaces for each level. `json.read<Book>` does the opposite. It looks at the fields of `Book` while the program is compiled, so there is nothing to write by hand, and nothing to forget when you add a field.

`save` writes to another file first, and then gives it the right name. If the power fails in between, you still have the old book. It is a small trick, and worth knowing for everything that matters.

`!Book` has no error type in front of the `!`. It means *any error*, because reading a file and reading JSON fail in different ways.

## Commands

Now `main.tempra` can put it all together:

<!-- file expenses/source/main.tempra -->
```tempra
import expenses;
import money;
import std.console;
import std.time;

val path = "expenses.json";

!void main([]string arguments)
{
    var book = try expenses.Book.load(path);
    val command = if (arguments.length > 0) arguments[0].view() else "list";
    switch (command)
    {
        "add" =>
        {
            val expense = readExpense(arguments[1..]) ?? return;
            console.printLine("Noted: {expense.amount} for {expense.category}");
            book.add(expense);
            try book.save(path);
        }
        "list" =>
        {
            for (expense in book.expenses)
            {
                console.printLine("{expense.day}  {expense.category:<8}{expense.amount:8}  {expense.note}");
            }
        }
        else => console.printErrorLine("Use add or list."),
    }
}

/// Reads "[2026-12-24] 12.50 food Lunch with Ada". Null if something is wrong, after saying what.
?expenses.Expense readExpense([]string arguments)
{
    var words = arguments;
    var today = time.now().toLocal();
    if (words.length > 0)
    {
        // The day is only there if the first word looks like one.
        val day = time.DateTime.parse(words[0]) catch (_) null;
        if (day != null)
        {
            today = day;
            words = words[1..];
        }
    }
    if (words.length < 2)
    {
        console.printErrorLine("Write the amount and the category, such as: add 12.50 food Lunch with Ada");
        return null;
    }
    val amount = money.Money.parse(words[0]);
    if (amount == null)
    {
        console.printErrorLine("'{words[0]}' is no amount of money.");
        return null;
    }
    val category = expenses.categoryOf(words[1]);
    if (category == null)
    {
        console.printErrorLine("There is no category '{words[1]}'.");
        return null;
    }
    return expenses.Expense
    {
        day = today.toText("yyyy-MM-dd"),
        category = category,
        amount = amount,
        note = words[2..].join(" "),
    };
}
```
```console
$ tempra run add 2026-12-01 650 home Rent
Noted: 650.00 for Home
$ tempra run add 2026-12-03 12.5 food Lunch with Ada
Noted: 12.50 for Food
$ tempra run add 2026-12-05 66.80 food
Noted: 66.80 for Food
$ tempra run add 2026-12-05 12,50 food
'12,50' is no amount of money.
$ tempra run list
2026-12-01  Home      650.00  Rent
2026-12-03  Food       12.50  Lunch with Ada
2026-12-05  Food       66.80  
```

What stands behind `tempra run` goes to the program. If you leave the day out, it is today.

A few things are new here:

- `words = words[1..]` leaves out the first word. `[]string` is a *slice*: a view of some texts in a row that belong to somebody else. Making it shorter copies nothing.
- After `if (amount == null) { … return null; }`, the compiler knows that `amount` is there, and lets you use it. Before that check, it does not. Remove the check and see.
- `{expense.category:<8}` puts the text on the left in a space of 8 letters, so the columns are straight.

Have a look into `expenses.json`. You can also change it by hand.

## The report

A report adds up what belongs together. For that, a `Map` is the right thing. It finds a value by a key: here, a sum by its category. Add this struct to `expenses.tempra`, behind `Expense`:

<!-- add expenses/source/expenses.tempra after: public struct Expense -->
```tempra
/// What all expenses of one category cost together.
public struct Total
{
    public Category category;
    public money.Money amount;
}
```

And this method to `Book`:

<!-- add expenses/source/expenses.tempra after: public void add( -->
```tempra
    /// The sums of all categories, the largest one first. The start of a day chooses which
    /// expenses count: "2026-12" takes those of a month, and "" takes all.
    public List<Total> totalsOf(str period)
    {
        var sums = Map<Category, money.Money>();
        for (expense in expenses)
        {
            if (expense.day.startsWith(period))
            {
                *sums.getOrAdd(expense.category, money.Money {}) += expense.amount;
            }
        }
        var totals = List<Total>();
        for (category, amount in sums)
        {
            totals.add(Total { category = category, amount = amount });
        }
        totals.sortBy((a, b) => a.amount > b.amount);
        return totals;
    }
```

`getOrAdd` looks for the sum of a category, and adds a new one of 0.00 if there is none yet. It does not give you the sum itself, but a *pointer*: it says where the sum is, so that you can change it there. The `*` in front means *the value at that place*.

`sortBy` wants to know whether one item comes before another one. You say it with a small function.

It is a good thing to test, because it is easy to see what must come out:

<!-- add expenses/source/expenses.tempra -->
```tempra
test "totals"
{
    var book = Book {};
    book.add(Expense { day = "2026-11-30", category = .Fun, amount = money.Money { cents = 5000 } });
    book.add(Expense { day = "2026-12-01", category = .Food, amount = money.Money { cents = 700 } });
    book.add(Expense { day = "2026-12-02", category = .Home, amount = money.Money { cents = 900 } });
    book.add(Expense { day = "2026-12-03", category = .Food, amount = money.Money { cents = 300 } });

    val totals = book.totalsOf("2026-12");
    expect(totals.length == 2);
    expect(totals[0].category == .Food);
    expect(totals[0].amount == money.Money { cents = 1000 });
    expect(book.totalsOf("").length == 3);
}
```
```console
$ tempra test totals
1 test, 0 failed
```

A word behind `tempra test` runs only the tests that have it in their name.

What is left is to show it. Add the function to `main.tempra`, and a case for it:

<!-- add expenses/source/main.tempra -->
```tempra
void printReport([]expenses.Total totals)
{
    if (totals.length == 0)
    {
        console.printLine("There is nothing in this time.");
        return;
    }
    val largest = max(totals[0].amount.cents, 1);
    for (total in totals)
    {
        val length = cast<usize>(total.amount.cents * 30 / largest);
        console.printLine("{total.category:<8}{total.amount:8}  {"#".repeat(length)}");
    }
}
```

<!-- replace expenses/source/main.tempra: else => console.printErrorLine("Use -->
```tempra
        "report" => printReport(book.totalsOf(if (arguments.length > 1) arguments[1] else "")),
        else => console.printErrorLine("Use add, list or report."),
```
```console
$ tempra run report 2026-12
Home      650.00  ##############################
Food       79.30  ###
$ tempra run report 2025
There is nothing in this time.
```

## When the file is damaged

Somebody will edit the file by hand and forget a comma. What happens then?

<!-- file expenses/expenses.json -->
```json
{
  "expenses": [
    { "day": "2026-12-01" "category": "Home" }
  ]
}
```

```console
$ tempra run list
error: Error.Invalid
```

That is an honest answer, but a poor one. It should say which file, and where in it. For that, the module gets an error type of its own, which can carry the details:

<!-- add expenses/source/expenses.tempra after: public struct Total -->
```tempra
/// Why the book cannot be used.
public enum BookError : Formattable
{
    CannotRead(files.FileError reason),
    CannotWrite(files.FileError reason),
    Damaged(string problem),

    public void format(*var TextWriter writer, FormatOptions options)
    {
        switch (this)
        {
            .CannotRead(reason) => writer.write("the file cannot be read: {reason}"),
            .CannotWrite(reason) => writer.write("the file cannot be written: {reason}"),
            .Damaged(problem) => writer.write("the file is damaged in {problem}"),
        }
    }
}
```

The values of an enum can bring data along, and each one something else. `switch` picks the case, and gives the data a name.

`load` and `save` turn the errors of the library into ours, with `catch` and `fail`. `fail` leaves the function with an error, as `return` does with a result:

<!-- replace expenses/source/expenses.tempra: public static !Book load( -->
```tempra
    /// Reads the book in a file. It is empty if there is no file yet.
    public static BookError!Book load(str path)
    {
        if (!files.exists(path))
        {
            return Book {};
        }
        val text = files.readText(path) catch (error) fail .CannotRead(error);
        return json.read<Book>(text) catch (error) fail .Damaged(error.describe());
    }
```

<!-- replace expenses/source/expenses.tempra: public !void save( -->
```tempra
    public BookError!void save(str path)
    {
        // The old file is only replaced when the new one is complete.
        val newPath = "{path}.new";
        files.writeText(newPath, json.write(this, 2)) catch (error) fail .CannotWrite(error);
        files.move(newPath, path) catch (error) fail .CannotWrite(error);
    }
```

In `main`, both calls can fail, and both times the program should say why and end. So the work moves to a function that passes the errors on with `try`, and `main` has a single place that shows them:

<!-- replace expenses/source/main.tempra: !void main( -->
```tempra
int32 main([]string arguments)
{
    run(arguments) catch (error)
    {
        console.printErrorLine("Something is wrong with {path}: {error}.");
        return 1;
    }
    return 0;
}

expenses.BookError!void run([]string arguments)
{
    var book = try expenses.Book.load(path);
    val command = if (arguments.length > 0) arguments[0].view() else "list";
    switch (command)
    {
        "add" =>
        {
            val expense = readExpense(arguments[1..]) ?? return;
            console.printLine("Noted: {expense.amount} for {expense.category}");
            book.add(expense);
            try book.save(path);
        }
        "list" =>
        {
            for (expense in book.expenses)
            {
                console.printLine("{expense.day}  {expense.category:<8}{expense.amount:8}  {expense.note}");
            }
        }
        "report" => printReport(book.totalsOf(if (arguments.length > 1) arguments[1] else "")),
        else => console.printErrorLine("Use add, list or report."),
    }
}
```
```console
$ tempra run list
Something is wrong with expenses.json: the file is damaged in line 3, column 27: expected ',' or '}'.
```

Now you know where to look. Put the comma back, and the word `amount` with a number, because each expense needs one:

<!-- file expenses/expenses.json -->
```json
{
  "expenses": [
    { "day": "2026-12-01", "category": "Home", "amount": { "cents": 65000 } }
  ]
}
```
```console
$ tempra run list
2026-12-01  Home      650.00
```

The number that `main` returns goes to whoever started the program. 0 means that all went well, and scripts look at that.

## Use it every day

```console
$ tempra build -O2
built build/O2/expenses
```

Copy that file to a folder in your `PATH`, and `expenses add 4.20 food Coffee` works everywhere. It keeps `expenses.json` in the folder where you are. The first exercise changes that.

## What you know now

| Written | Meaning |
|---|---|
| `tempra new`, `import money;`, `public` | A project of several modules |
| `T method() var`, `static` | Methods that change the value, and those that need none |
| `operator +`, `Ordered`, `Formattable` | Types that work like those of the language |
| `test "…" { expect(…); }` | Checks that you can repeat |
| `?T`, `null` | Something that may not be there |
| `Map<K, V>`, `getOrAdd`, `sortBy` | Finding, adding up and sorting |
| `json.read`, `json.write` | Data that stays |
| `enum` with data, `fail` | Errors of your own |

The whole project is in [`finished/03-expenses`](finished/03-expenses/expenses).

## Go on by yourself

1. Keep the file in the home folder of the user. [`processes.environment`](../library/std.processes.md#environment) gives you `HOME`, or `USERPROFILE` on Windows, and [`paths.join`](../library/std.paths.md#join) puts a path together.
2. Add a command `remove 3` that takes out the third expense. Number the lines of `list` for it.
3. Let everybody have a limit for each category and month, and mark it in the report if it is passed. `console.colored` makes a text red.

**Next:** [4. Read a server log](04-read-a-server-log.md), where files get large and copying gets expensive.
